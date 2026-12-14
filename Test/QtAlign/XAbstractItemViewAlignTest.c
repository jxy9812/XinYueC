/**
 * @file       XAbstractItemViewAlignTest.c
 * @brief      XAbstractItemView × Qt 6.8 QAbstractItemView 对齐契约测试。
 * @details    对齐依据：
 *             - 头文件 /opt/Qt/6.8.3/gcc_64/include/QtWidgets/qabstractitemview.h
 *               （selectionMode/selectionBehavior/editTriggers/rootIndex/
 *               currentIndex/scrollMode/dragDrop/autoScroll/iconSize 等属性
 *               与 setModel 的换模型语义）；
 *             - 本机 Qt 6.8.0 实测：① QListView/QTreeView 上先
 *               setCurrentIndex 再 setModel，currentIndex().row() 变 -1、
 *               selectedIndexes() 清空，且选择模型对象同一（换挂新模型）；
 *               ② 只读模型（flags 无 ItemIsEditable）上 edit(index) 不开
 *               编辑器；③ setSelectionMode(NoSelection) **不清**已有选择。
 *
 *             覆盖：缺省值矩阵、setModel 换模型（当前索引失效 + 选择清空）
 *             与同模型早退、编辑门禁（模型 flags 只读 → 不开；视图总闸
 *             开启 → 开）、选择联动、iconSizeChanged 信号、父子所有权；
 *             **2026-11-11 补齐**：输入法查询虚槽（P3-15）——编辑中转发
 *             编辑器、未编辑按 visualRect 给光标矩形、其余链回基类缺省；
 *             **2026-11-20 补齐（B21 tab-nav）**：Tab/Backtab 项导航
 *             （tabKeyNavigation）——缺省 false 零行为变化、开启后逐格
 *             前进/后退（行主序 + 末格/首格回绕）、当前索引变化的信号、
 *             焦点链（焦点留在视图内 / 关闭时回落默认链）、四种选择模式
 *             下的选择集合语义（Qt 6.8.0 offscreen 探针真值）；
 *             **2026-11-20 补齐（B22 tab-reachable）**：**派生视图**的
 *             Tab/Backtab 可达性——XTreeView / XTreeWidget / XTableWidget
 *             三派生视图覆写 keyPressEvent，改前回落链止于 XWidget ⇒
 *             到不了基类的 tabKeyNavigation 分支；本批把回落目标接到
 *             XAbstractItemView 层，断言「置真后逐格前进/后退、缺省态
 *             与改前逐事件相同（事件接受态）、三视图自有键路径（树收拢/
 *             表格激活/方向键）零回归、XTableView 继承路径仍可达」；
 *             **2026-11-20 补齐（B23 base-keys）**：基类键盘语义对齐 Qt
 *             非 macOS 分支——Return/Enter **只激活不开编辑器**且事件
 *             ignore（qabstractitemview.cpp:2544-2554，EditKeyPressed 的
 *             键盘入口只有 F2）、函数尾对未消费键 `XEvent_ignore` 收口
 *             （Escape/Delete/Backspace/纯修饰键/F2 失败沿父链上抛），
 *             端到端 Tab 焦点链（nav=false ⇒ 焦点交下一控件）——
 *             真值全部取自本机 Qt 6.8.0 offscreen 探针（RET/ENT/EDITING-RET/
 *             ESC/DEL/probe2 六组）+ Qt 6.8.3 源码行号，见
 *             returnActivatesNotEditsAndUnhandledKeysPropagate 用例头注；
 *             **2026-11-20 补齐（B24 ctrl-a）**：基类 Ctrl+A 全选
 *             （QKeySequence::SelectAll 标准键分支，qabstractitemview.cpp
 *             :2555-2561）——五种选择模式选区真值、匹配口径（精确比较
 *             + Keypad 剥除，全平台唯一绑定 Ctrl+A 无 mac 差异）、
 *             NoSelection 门与尾部 ignore 未命中路径，见
 *             ctrlASelectAllPerQtProbe 用例头注；
 *             **2026-11-20 补齐（B24 multi-nav）**：MultiSelection 键盘
 *             语义——方向键（含 Shift/Ctrl 修饰组合）**移动当前项、选择
 *             集合不动、事件接受**（订正 B21 登记的「偏离 Qt 整键忽略」
 *             旧说——那是漏看 SH_ItemView_MovementWithoutUpdatingSelection
 *             缺省 true 放行门的半截结论）、边界无位移整键 ignore 上抛、
 *             Space 切换当前项选中（multiSelectionCommand Toggle 分支，
 *             编辑门先行）——真值取自本机 Qt 6.8.0 offscreen 探针
 *             （probe1/probe2/probe3，2026-11-20 实跑），见
 *             multiSelectionNavMovesCurrentAndSpaceToggles 用例头注；
 *             **2026-11-21 补齐（A2 虚函数面）**：五个新开放虚槽
 *             （doItemsLayout / keyboardSearch / scrollTo /
 *             setRootIndex / setSelectionModel，对标 qabstractitemview.h
 *             :207/170/173/206/100）——此前五者都是普通函数 ⇒ 派生视图
 *             无法覆写（矩阵 §2「虚函数面」能力面缺口）。本批用**派生
 *             视图**断言三件事：覆写真的生效（基类入口调用后派生实现被
 *             调到、副作用可观测）、**未覆写**的槽仍走基类缺省（回归）、
 *             `XClass_Parent` 父类回落可用，见
 *             derivedOverridesVirtualSlots 用例头注；
 *             **2026-11-22 补齐（sizeHint 三入口）**：
 *             `sizeHintForIndex/Row/Column` 改按 Qt
 *             （qabstractitemview.cpp:3150-3158 / 3177-3198 / 3208-3228）
 *             逐格问生效委托 sizeHint 取最大（此前取 visualRect 宽/高）——
 *             锁「委托覆写值优先于 visualRect」「行级→列级→视图级解析
 *             优先级」「无委托回落内建默认委托」「无模型/越界/0 行 0 列
 *             的 -1 与 0」以及编辑器 `editor->height()` /
 *             `editor->sizeHint().width()` 两条分支，见
 *             sizeHintUsesDelegateNotVisualRect / sizeHintBoundariesFollowQt /
 *             sizeHintIncludesOpenEditor 用例头注。
 *             **2026-11-26 补齐（indexWidget）**：基类
 *             `setIndexWidget(index, widget)` 从「借用指针 + 不摆位」升级为
 *             Qt 6.8 语义（qabstractitemview.cpp:3309-3334）——接管所有权
 *             （reparent 到视口）、按 visualRect 摆位、替换/NULL 时旧件
 *             `deleteLater()`、无效索引整调用空操作，且与持久编辑器**同表**
 *             （同一 editorIndexHash；`updateEditorGeometries` 一个循环三分支
 *             重摆：有效 ⇒ 摆位+show、visualRect 无效 ⇒ hide、索引失效 ⇒
 *             收回）。见 indexWidgetOwnershipGeometry 用例头注。
 *             **2026-11-27 补齐（view-base 两条）**：
 *             ① `setSelectionModel` 权属对齐 Qt（qabstractitemview.cpp:
 *                790-828）——外部入参**只借用**（视图析构不删）、自建缺省模型
 *                仍随视图删、NULL 为无效入参保持原模型、模型不符拒收。见
 *                setSelectionModelOwnership 用例头注；
 *             ② `indexWidget` 覆盖**活动瞬时编辑器**（Qt `editorForIndex`
 *                含瞬时编辑器，:4491/:3341-3349）、`setIndexWidget` 命中活动
 *                编辑器时同指针空操作 / 换件时收回会话（:3314-3321）。见
 *                indexWidgetSeesActiveEditor 用例头注。
 * @note       C99；视图与模型全部释放（编辑器随视图/延迟删除回收），漏删
 *             即运行器判 `[LEAK]`。
 * @author     XinYueC 团队
 */
#include "xq_align.h"
#include "XMemory.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON

#include "XAbstractItemView.h"
#include "XAbstractItemModel.h"
#include "XAbstractScrollArea.h" /* 垂直滚动条（V2 滚动到底取数断言）。 */
#include "XScrollBar.h"          /* XScrollBar_setRange/setValue/value/maximum。 */
#include "XItemDelegate.h" /* 委托 SizeHint 覆写探针（尺寸提示三入口回归）。 */
#include "XLineEdit.h"     /* V5 持久编辑器本体：findChild 类型判据。 */
#include "XItemSelectionModel.h"
#include "XObject.h"
#include "XCoreApplication.h" /* XCoreApplication_sendEvent（端到端 Tab 断言）。 */
#include "XEventLoop.h"       /* processEvents：排空编辑器延迟删除（V5）。 */
#include "XWidget.h"
#include "XWidget_Protected.h" /* XWidget_focusNextPrevChild_base（焦点链断言）。 */
/* iconSize→decorationSize 回归：样式选项构造/像素度量/对齐常量。 */
#include "XStyleOption.h"
#include "XStyle.h"
#include "XPainter.h"
/* resetScrollModeFollowsStyleHint：探针样式基类 + 堆标志置位。 */
#include "XCommonStyle.h"
#include "XObject_Protected.h"
/* B22 派生视图 Tab 可达：三派生视图 + 继承基类的 XTableView。 */
#include "XTableView.h"
#include "XTableWidget.h"
#include "XTreeView.h"
#include "XListView.h"   /* reset 虚槽覆写断言（行隐藏表清理）。 */
#include "XTreeWidget.h"
#if XINPUTMETHOD_ON
#include "XInputMethod.h"
#include "XVariant.h"
#endif
#include "XDateTime.h"   /* [2026-12-11 VIEW] keyboardSearch 400ms 窗口注入。 */
#include "XWindowEvent.h" /* [2026-12-11 VIEW] XEnterEvent_init（viewportEntered）。 */

/* ==================== 信号探针 ==================== */

static int g_aivIconSizeHits;   /**< iconSizeChanged 命中次数。 */
static int g_aivIconW;          /**< 最近一次 iconSizeChanged 宽。 */
static int g_aivIconH;          /**< 最近一次 iconSizeChanged 高。 */

/** @brief iconSizeChanged(w,h) 槽。 */
static void xqAiv_iconSizeSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    ++g_aivIconSizeHits;
    if (!args) return;
    XVarList_args_2(args, int, w, int, h);
    g_aivIconW = w;
    g_aivIconH = h;
}

/* 持久编辑器销毁探针：Qt updateEditorGeometries 的 editorsToRelease 走
 * releaseEditor（hide + deleteLater，qabstractitemview.cpp:2858-2866）⇒
 * 断言"索引失效后编辑器**已销毁**"必须看 destroyed 信号（deleteLater
 * 期间指针仍可能被 findChild 命中）。 */
static int g_aivEditorDestroyed;   /**< 持久编辑器 destroyed 命中次数。 */

/** @brief destroyed 槽（值语义计数；地址可能复用故不比较指针）。 */
static void xqAiv_editorDestroyedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_aivEditorDestroyed;
}

/* setIndexWidget 条目控件的销毁探针（2026-11-26）：Qt 替换 / NULL 清空 /
 * 索引失效收回一律走 `deleteLater()`（qabstractitemview.cpp:3320；
 * releaseEditor 的 `editor->deleteLater()`，qabstractitemview_p.h:196）⇒
 * 断言"旧件已销毁"必须看 destroyed 信号 + 显式冲刷 DeferredDelete（延迟期
 * 内指针仍有效）。 */
static int g_aivIndexWidgetDestroyed; /**< 条目控件 destroyed 命中次数。 */

/** @brief destroyed 槽（条目控件；值语义计数）。 */
static void xqAiv_indexWidgetDestroyedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_aivIndexWidgetDestroyed;
}

/* 选择模型 destroyed 探针（2026-11-27 view-base 权属）：断言「谁该在何时
 * 删掉它」——外部借用的模型**不**随视图析构（计数不增），自建缺省模型在
 * 换挂/视图析构时释放（计数增 1）。 */
static int g_aivSelModelDestroyed; /**< 选择模型 destroyed 命中次数。 */

/** @brief destroyed 槽（选择模型；值语义计数）。 */
static void xqAiv_selModelDestroyedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_aivSelModelDestroyed;
}

/* 〔UAF 根修 2026-12-02〕connect/disconnect 的令牌实参若经**双用途**信号
 * 函数以真实对象调用（`(size_t)XAbstractItemModel_rowsMoved_signal(model,
 * ...)`），取「令牌」的同时会**真发射**信号；断链时模型可能已析构 ⇒ ASan
 * heap-use-after-free。正确写法一律 `XSignal(...)`（宏以 NULL 调用只取
 * 令牌）。本计数槽挂在模型 move 族四信号上：setModel（建链/断链）与析构
 * 前后计数必须恒 0。 */
static int g_aivMoveEmitHits; /**< move 族信号误发射计数。 */

/** @brief move 族信号计数槽（载荷不读；只计误发射）。 */
static void xqAiv_moveEmitSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_aivMoveEmitHits;
}

/* ============ 派生模型（flags 可控：模拟「不可用条目」） ============ */

/* 依据：Qt 6.8.3 `QAbstractItemViewPrivate::shouldEdit`
 * （qabstractitemview.cpp:4381-4387）：
 *   `if (((flags & Qt::ItemIsEditable) == 0) ||
 *       ((flags & Qt::ItemIsEnabled) == 0)) return false;`
 * ⇒ **ItemIsEnabled 缺一不可**，且该判定在 `AllEditTriggers` 的
 * 「force editing」分支之前 ⇒ 程序化 edit(index) 也不放行不可用条目。 */

XCLASS_DEFINE_BEGING(XQFlagsModel)
XCLASS_DEFINE_EXTEND_END(XQFlagsModel, XAbstractItemModel)

/** @brief 可控 flags 的最小派生模型：给 ItemIsEditable，可选去掉
 *  ItemIsEnabled（= Qt 的「禁用条目」）。 */
typedef struct XQFlagsModel
{
    XAbstractItemModel m_base;
    int m_dropEnabled;   /**< 1=flags 去掉 ItemIsEnabled（不可用条目）。 */
} XQFlagsModel;

/** @brief flags 虚槽覆写：基类缺省（Selectable|Enabled）＋ ItemIsEditable，
 *         m_dropEnabled 为真时**再去掉 ItemIsEnabled**。 */
static int xqFlagsModel_flags(const XAbstractItemModel* self, int row, int col)
{
    const XQFlagsModel* m = (const XQFlagsModel*)self;
    int base = XClass_Parent(XAbstractItemModel, EXAbstractItemModel_Flags,
                             int (*)(const XAbstractItemModel*, int, int))
                   (self, row, col);
    if (base == XItemFlag_NoItemFlags) return base;
    base |= XItemFlag_ItemIsEditable;
    if (m && m->m_dropEnabled) base &= ~XItemFlag_ItemIsEnabled;
    return base;
}

static void xqFlagsModel_deinit(XQFlagsModel* self)
{
    if (!self) return;
    XClass_Parent(XAbstractItemModel, EXClass_Deinit,
                  void (*)(XAbstractItemModel*))(&self->m_base);
}

/* 命名必须与 XClassSetVtable(XQFlagsModel) 展开的符号逐字一致。 */
static XVtable* XQFlagsModel_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQFlagsModel)
    XVTABLE_INHERIT_XCLASS(XAbstractItemModel);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, xqFlagsModel_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_Flags, xqFlagsModel_flags);
    return XVTABLE_DEFAULT;
}

/** @brief 初始化派生模型（栈对象；析构用 XClassDeinit）。 */
static void xqFlagsModel_init(XQFlagsModel* self, int dropEnabled)
{
    if (!self) return;
    XAbstractItemModel_init(&self->m_base);
    XClassSetVtable(self, XQFlagsModel);
    self->m_dropEnabled = dropEnabled;
    XAbstractItemModel_setDimension(&self->m_base, 2, 2);
}

/* ============ 派生模型（revert 计数：closePersistentEditor 当前索引锁） ============ */

/* 依据：Qt 6.8.3 closePersistentEditor（qabstractitemview.cpp:3257-3267）：
 *   `if (index == selectionModel()->currentIndex())
 *        closeEditor(editor, QAbstractItemDelegate::RevertModelCache);`
 * closeEditor 的 EndEditHint 处理在 isPersistent 判定之外（:2990-3023）⇒
 * 持久编辑器同样落 `d->model->revert()`（:3018-3019）。基类 revert 是
 * 空操作（qabstractitemmodel.cpp 无编辑暂存区）⇒ 平模型零副作用；本派生
 * 模型只计数、不动数据，让「revert 链生效」与「close 不写回」两个断言
 * 同场成立。 */
XCLASS_DEFINE_BEGING(XQRevertCountModel)
XCLASS_DEFINE_EXTEND_END(XQRevertCountModel, XAbstractItemModel)

/** @brief revert 计数派生模型：revert 虚槽只计数（Qt 基类空操作口径）。 */
typedef struct XQRevertCountModel
{
    XAbstractItemModel m_base;
    int m_revertCalls;   /**< revert 虚槽被调次数。 */
} XQRevertCountModel;

/** @brief revert 虚槽覆写：只计数（数据不动——close 不写回断言要同场）。 */
static void xqRevertCountModel_revert(XAbstractItemModel* self)
{
    if (self) ++((XQRevertCountModel*)self)->m_revertCalls;
}

/* 命名必须与 XClassSetVtable(XQRevertCountModel) 展开的符号逐字一致。 */
static XVtable* XQRevertCountModel_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQRevertCountModel)
    XVTABLE_INHERIT_XCLASS(XAbstractItemModel);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_Revert,
                             xqRevertCountModel_revert);
    return XVTABLE_DEFAULT;
}

/** @brief 初始化 revert 计数派生模型（栈对象）。 */
static void xqRevertCountModel_init(XQRevertCountModel* self)
{
    if (!self) return;
    XAbstractItemModel_init(&self->m_base);
    XClassSetVtable(self, XQRevertCountModel);
    self->m_revertCalls = 0;
    XAbstractItemModel_setDimension(&self->m_base, 3, 2);
}

/* ============ 探针样式（SH_ItemView_ScrollMode=ScrollPerPixel） ============ */

/* 依据：Qt 6.8.3 构造缺省即经样式取该提示（qabstractitemview.cpp:119-120），
 * reset 竖向 :1319-1324（:1321 style()->styleHint(SH_ItemView_ScrollMode)）、
 * 横向 :1356-1361（:1358 同源同一提示）；QCommonStyle 缺省
 * ScrollPerItem（qcommonstyle.cpp:5414-5416）。缺省 XCommonStyle 链对未
 * 实现 hint 回 0 == ScrollPerItem ⇒ 对照组零回归；本探针样式把提示钉成
 * ScrollPerPixel(1)，专证「reset 必须问样式而不是写死缺省」（手法同
 * XScrollBarHoverAlignTest 的 RollStyle：只覆写 styleHint 一个槽，
 * polish/unpolish 沿 XCommonStyle → XStyle 真回落链转调）。 */
static int xqScrollHintCount; /**< ScrollMode 提示被查询次数（接线取证）。 */

XCLASS_DEFINE_BEGING(XQScrollHintStyle)
XCLASS_DEFINE_EXTEND_END(XQScrollHintStyle, XCommonStyle)

/** @brief 探针样式：SH_ItemView_ScrollMode 恒回 ScrollPerPixel。 */
typedef struct XQScrollHintStyle
{
    XCommonStyle m_base; /**< 基类；必须是第一个成员。 */
} XQScrollHintStyle;

/** @brief polish 槽：沿真回落链转调父类（XStyle 基类缺省空实现已落地）。 */
static void xqScrollHint_polish(XStyle* self, XWidget* widget)
{
    XClass_Parent(XCommonStyle, EXStyle_Polish, void (*)(XStyle*, XWidget*))
        ((XStyle*)self, widget);
}

/** @brief unpolish 槽：沿真回落链转调父类。 */
static void xqScrollHint_unpolish(XStyle* self, XWidget* widget)
{
    XClass_Parent(XCommonStyle, EXStyle_Unpolish, void (*)(XStyle*, XWidget*))
        ((XStyle*)self, widget);
}

/** @brief styleHint 槽：仅 ScrollMode 覆写为 ScrollPerPixel 并计数；
 *         其余提示全部回落 XCommonStyle（保持对照组同源）。 */
static int xqScrollHint_styleHint(XStyle* self, int sh,
                                  const XStyleOption* opt,
                                  const XWidget* widget)
{
    if (sh == XStyleSH_ItemView_ScrollMode) {
        ++xqScrollHintCount;
        return XAbstractItemViewScrollMode_ScrollPerPixel;
    }
    return XClass_Parent(XCommonStyle, EXStyle_StyleHint,
                         int (*)(XStyle*, int, const XStyleOption*,
                                 const XWidget*))(self, sh, opt, widget);
}

static XVtable* XQScrollHintStyle_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQScrollHintStyle)
    XVTABLE_INHERIT_XCLASS(XCommonStyle);
    XVTABLE_OVERLOAD_DEFAULT(EXStyle_StyleHint, xqScrollHint_styleHint);
    XVTABLE_OVERLOAD_DEFAULT(EXStyle_Polish, xqScrollHint_polish);
    XVTABLE_OVERLOAD_DEFAULT(EXStyle_Unpolish, xqScrollHint_unpolish);
    return XVTABLE_DEFAULT;
}

/** @brief 创建探针样式（堆对象；用例收尾 XClassDelete）。 */
static XQScrollHintStyle* xqScrollHint_create(void)
{
    XQScrollHintStyle* style = (XQScrollHintStyle*)XMemory_malloc(
        sizeof(XQScrollHintStyle), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!style) return NULL;
    XMemset(style, 0, sizeof(*style));
    XCommonStyle_init(&style->m_base);
    XClassSetVtable(style, XQScrollHintStyle);
    Set_Class_Memory(style, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(style, true);
    return style;
}

/* ==================== 用例 ==================== */

/** @brief 缺省值矩阵（对标 QAbstractItemView/QListView 构造缺省）。 */
XQ_TEST(XAbstractItemView, defaults)
{
    XAbstractItemView* v = XAbstractItemView_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    int row = -9;
    int col = -9;
    XQ_REQUIRE(v != NULL);

    /* 选择：基类 ExtendedSelection + SelectItems（qabstractitemview.h 枚举缺省）。 */
    XQ_EQ_I64(XAbstractItemView_selectionMode(v),
              XAbstractItemViewSelectionMode_ExtendedSelection);
    XQ_EQ_I64(XAbstractItemView_selectionBehavior(v),
              XAbstractItemViewSelectionBehavior_SelectItems);
    /* 编辑触发缺省 DoubleClicked|EditKeyPressed（Qt 除 QTableView/QTreeView
       外全部视图的缺省；Qt 6.8 文档口径）。 */
    XQ_EQ_I64(XAbstractItemView_editTriggers(v),
              XAbstractItemViewEditTrigger_DoubleClicked |
                  XAbstractItemViewEditTrigger_EditKeyPressed);
    XQ_CHECK(!XAbstractItemView_itemsEditable(v));

    /* 外观/滚动/拖放缺省。 */
    XQ_CHECK(!XAbstractItemView_alternatingRowColors(v));
    XQ_CHECK(XAbstractItemView_hasAutoScroll(v));
    XQ_EQ_I64(XAbstractItemView_autoScrollMargin(v), 16);
    XQ_EQ_I64(XAbstractItemView_textElideMode(v),
              XAbstractItemViewTextElideMode_ElideRight);
    XQ_EQ_I64(XAbstractItemView_verticalScrollMode(v),
              XAbstractItemViewScrollMode_ScrollPerItem);
    XQ_EQ_I64(XAbstractItemView_horizontalScrollMode(v),
              XAbstractItemViewScrollMode_ScrollPerItem);
    XQ_CHECK(!XAbstractItemView_dragEnabled(v));
    XQ_EQ_I64(XAbstractItemView_dragDropMode(v),
              XAbstractItemViewDragDropMode_NoDragDrop);
    XQ_CHECK(XAbstractItemView_showDropIndicator(v));
    XQ_EQ_I64(XAbstractItemView_defaultDropAction(v), 0); /* IgnoreAction。 */
    XQ_CHECK(!XAbstractItemView_tabKeyNavigation(v));
    XQ_CHECK(!XAbstractItemView_dragDropOverwriteMode(v));

    /* [2026-11-23 对齐] Qt 缺省 QSize() = (-1,-1)：无效哨兵，绘制期回落
     * 样式 PM_SmallIconSize（qabstractitemview.cpp:3914-3918）。旧断言写
     * 16x16 是本库自定缺省，已按 Qt 订正。
     * [按值返回 2026-11-25] iconSize() 改按值返回 XSize（Qt 同形）。 */
    {
        XSize icon = XAbstractItemView_iconSize(v);
        XQ_CHECK(icon.width == -1 && icon.height == -1);
    }

    /* 当前索引与根索引：无当前项、根为无效（平面模型记 (-1,-1)）。 */
    XQ_CHECK(!XAbstractItemView_currentIndex(v, &row, &col));
    XQ_CHECK(row == -1 && col == -1);
    XQ_CHECK(XAbstractItemView_rootIndex(v, &row, &col));
    XQ_CHECK(row == -1 && col == -1);

    /* 选择模型恒存在（Qt 视图构造即建 QItemSelectionModel）。 */
    XQ_CHECK_PTR(XAbstractItemView_selectionModel(v));
    XQ_CHECK(XAbstractItemView_model(v) == NULL);

    XClassDelete((XClass*)v);
}

/** @brief setModel：换模型使当前索引失效、选择清空；同模型早退（Qt 实测）。
 *  @details 〔2026-12-03 Qt 6.8 对齐修订〕Qt 6.8 `QAbstractItemView::setModel`
 *           会 `new QItemSelectionModel(d->model, this)` 并 `setSelectionModel`
 *           （qabstractitemview.cpp:759-768）⇒ 换模型后 selectionModel()
 *           指向**新**对象；旧对象不删（:700-712 文档）且保留旧模型上的
 *           选区。旧注释「selectionModel() 仍是同一对象」与 6.8.3 源码不符，
 *           已订正。 */
XQ_TEST(XAbstractItemView, setModelResetsCurrentAndSelection)
{
    XAbstractItemView* v = XAbstractItemView_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m1 = XAbstractItemModel_create();
    XAbstractItemModel* m2 = XAbstractItemModel_create();
    XItemSelectionModel* sm;
    XItemSelectionModel* sm2;
    int row = -9;
    int col = -9;
    XQ_REQUIRE(v != NULL && m1 != NULL && m2 != NULL);

    XAbstractItemModel_setDimension(m1, 4, 2);
    XAbstractItemModel_setDimension(m2, 2, 1);
    XAbstractItemView_setSelectionMode(
        v, XAbstractItemViewSelectionMode_SingleSelection);
    XAbstractItemView_setModel_base(v, m1);
    sm = XAbstractItemView_selectionModel(v);
    XQ_REQUIRE(sm != NULL);

    /* 建立当前索引 + 选择。 */
    XAbstractItemView_setCurrentIndex(v, 2, 0);
    XQ_CHECK(XAbstractItemView_currentIndex(v, &row, &col));
    XQ_CHECK(row == 2 && col == 0);
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 2, 0));

    /* 同模型重复设置：Qt 首行 `if (model == d->model) return;` ⇒ 状态保持
     * （选择模型对象与选区都不变）。 */
    XAbstractItemView_setModel_base(v, m1);
    XQ_CHECK(XAbstractItemView_selectionModel(v) == sm);
    XQ_CHECK(XAbstractItemView_currentIndex(v, &row, &col));
    XQ_CHECK(row == 2 && col == 0);
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 2, 0));

    /* 换模型：当前索引失效（-1）、选择清空；选择模型**换新对象**并绑新
     * 模型（Qt 6.8.3 qabstractitemview.cpp:759-768）；旧对象不删、保留在
     * 旧模型上的选区（:700-712 文档）。 */
    XAbstractItemView_setModel_base(v, m2);
    XQ_CHECK(XAbstractItemView_model(v) == m2);
    XQ_CHECK(!XAbstractItemView_currentIndex(v, &row, &col));
    XQ_CHECK(row == -1 && col == -1);
    sm2 = XAbstractItemView_selectionModel(v);
    XQ_REQUIRE(sm2 != NULL);
    XQ_CHECK_MSG(sm2 != sm, "换模型即换选择模型（Qt setModel 新建，:759-768）");
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm2), 0);
    XQ_CHECK(XItemSelectionModel_model(sm2) == m2);
    XQ_CHECK_MSG(XItemSelectionModel_model(sm) == m1,
                 "旧选择模型不删且仍绑旧模型（:700-712）");
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 1);

    XClassDelete((XClass*)v);
    XClassDelete((XClass*)m1);
    XClassDelete((XClass*)m2);
}

/**
 * @brief      〔2026-12-03 Qt 6.8 对齐〕setModel **替换**选择模型：
 *             新对象绑定新模型且以视图为 QObject 父；旧对象仍存活、仍绑定
 *             旧模型、旧选区可读写；模型 destroyed ⇒ 视图自建选择模型
 *             deleteLater 并在投递执行后把视图指针清空。
 * @details    对齐依据 qabstractitemview.cpp:759-768：
 *             ```
 *             QItemSelectionModel *selection_model = new QItemSelectionModel(d->model, this);
 *             connect(d->model, &QAbstractItemModel::destroyed,
 *                     selection_model, &QItemSelectionModel::deleteLater);
 *             setSelectionModel(selection_model);
 *             ```
 *             + 文档 :700-712（旧选择模型不删，可能被多个视图共享）。
 *             A/B：把 setModel 改回「重绑同一个选择模型」⇒ 本用例
 *             `sm2 != sm` 与旧对象独立性断言即红。
 */
XQ_TEST(XAbstractItemView, setModelReplacesSelectionModel)
{
    XAbstractItemView* v;
    XAbstractItemModel* m1;
    XAbstractItemModel* m2;
    XAbstractItemModel* m3;
    XItemSelectionModel* sm1;
    XItemSelectionModel* sm2;
    XItemSelectionModel* sm3;
    XObject* probe;
    int row = -9;
    int col = -9;
    v = XAbstractItemView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    m1 = XAbstractItemModel_create();
    m2 = XAbstractItemModel_create();
    XQ_REQUIRE(v != NULL && m1 != NULL && m2 != NULL);
    XAbstractItemModel_setDimension(m1, 3, 2);
    XAbstractItemModel_setDimension(m2, 2, 2);
    probe = XObject_create();
    XQ_REQUIRE(probe != NULL);
    g_aivSelModelDestroyed = 0;

    /* ① 首次 setModel ⇒ 新建选择模型（视图子对象、绑 m1）。 */
    XAbstractItemView_setModel_base(v, m1);
    sm1 = XAbstractItemView_selectionModel(v);
    XQ_REQUIRE(sm1 != NULL);
    XQ_CHECK_MSG(XObject_parent((XObject*)sm1) == (XObject*)v,
                 "setModel 新建的选择模型以视图为 QObject 父（qt :759-762）");
    XQ_CHECK_MSG(XItemSelectionModel_model(sm1) == m1,
                 "新选择模型绑定新模型");
    XQ_REQUIRE(XItemSelectionModel_select(
        sm1, 1, 0, XItemSelectionModelSelectionFlag_ClearAndSelect));
    XAbstractItemView_setCurrentIndex(v, 1, 0);

    /* ② 再换模型 ⇒ **另建**选择模型；旧对象不删（仍绑 m1、选区仍可读），
     *    视图指针指向新对象（Qt :759-768 + 文档 :700-712）。 */
    XAbstractItemView_setModel_base(v, m2);
    sm2 = XAbstractItemView_selectionModel(v);
    XQ_REQUIRE(sm2 != NULL);
    XQ_CHECK_MSG(sm2 != sm1, "换模型即换选择模型（不是重绑同一对象）");
    XQ_CHECK_MSG(XObject_parent((XObject*)sm2) == (XObject*)v,
                 "新选择模型同样以视图为父");
    XQ_CHECK_MSG(XItemSelectionModel_model(sm2) == m2,
                 "新选择模型绑定第二张模型");
    XQ_CHECK_MSG(XItemSelectionModel_model(sm1) == m1,
                 "旧选择模型仍绑第一张模型（视图不删/不重绑）");
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm1), 1);
    XQ_CHECK(XItemSelectionModel_isSelected(sm1, 1, 0));
    XQ_CHECK_MSG(XItemSelectionModel_select(
                     sm1, 2, 1, XItemSelectionModelSelectionFlag_ClearAndSelect),
                 "旧选择模型仍可正常读写（存活，非悬垂）");
    /* 视图当前项已复位（新模型天然空）；旧对象操作不影响视图。 */
    XQ_CHECK(!XAbstractItemView_currentIndex(v, &row, &col));

    /* ③ 模型 destroyed ⇒ 该模型对应的视图自建选择模型 deleteLater
     *    （Qt :766-767）；投递执行后视图指针清空、对象析构恰一次。 */
    m3 = XAbstractItemModel_create();
    XQ_REQUIRE(m3 != NULL);
    XAbstractItemModel_setDimension(m3, 2, 2);
    XAbstractItemView_setModel_base(v, m3);
    sm3 = XAbstractItemView_selectionModel(v);
    XQ_REQUIRE(sm3 != NULL);
    XObject_connect((XObject*)sm3, XSignal(XObject_destroyed_signal), probe,
                    xqAiv_selModelDestroyedSlot, XConnectionType_Direct);
    XClassDelete((XClass*)m3);            /* 外部模型析构。 */
    m3 = NULL;
    XQ_EQ_I64(g_aivSelModelDestroyed, 0); /* deleteLater 尚未执行。 */
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
    XQ_EQ_I64(g_aivSelModelDestroyed, 1); /* 自建选择模型随模型销毁回收。 */
    XQ_CHECK_MSG(XAbstractItemView_selectionModel(v) == NULL,
                 "模型销毁后视图选择模型指针清空（deleteLater 收口）");

    XClassDelete((XClass*)v);
    XClassDelete((XClass*)probe);
    XClassDelete((XClass*)m1);
    XClassDelete((XClass*)m2);
}

/** @brief 编辑门禁：模型 flags 只读 ⇒ 不开；视图总闸开启 ⇒ 开（Qt 实测②）。 */
XQ_TEST(XAbstractItemView, editGateFollowsModelFlags)
{
    XAbstractItemView* v = XAbstractItemView_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XQ_REQUIRE(v != NULL && m != NULL);

    XAbstractItemModel_setDimension(m, 2, 2);
    XAbstractItemView_setModel_base(v, m);
    /* 基类模型 flags 只给 Selectable|Enabled（无 ItemIsEditable）——与
       Qt 实测的只读模型同口径。 */
    XQ_EQ_I64(XAbstractItemModel_flags_base(m, 0, 0) &
                  XItemFlag_ItemIsEditable, 0);
    XQ_CHECK(!XAbstractItemView_edit(v, 0, 0));
    XQ_CHECK(!XAbstractItemView_isEditing(v));

    /* 视图总闸开启：本库在模型 flags 之上并上 m_itemsEditable（兼容既有
       接入），触发位取缺省的 DoubleClicked|EditKeyPressed ⇒ 可编辑。 */
    XAbstractItemView_setItemsEditable(v, true);
    XQ_CHECK(XAbstractItemView_edit(v, 0, 0));
    XQ_CHECK(XAbstractItemView_isEditing(v));
    /* 同格重复 edit 幂等成功（同 Qt）。 */
    XQ_CHECK(XAbstractItemView_edit(v, 0, 0));

    /* 越界索引：不开编辑器（Qt 对无效索引无条目矩形）。 */
    XQ_CHECK(!XAbstractItemView_edit(v, 5, 5));

    /* 复位收敛活动编辑器（放弃分支，不写模型）。 */
    XAbstractItemView_reset(v);
    XQ_CHECK(!XAbstractItemView_isEditing(v));

    /* K-51 定案（2026-11-15，救旧锁附 Qt 原文）：**程序化 edit 不受
       editTriggers 拦截**——Qt 6.8.0 edit(index) 公共槽显式以
       AllEditTriggers 调三参版（qabstractitemview.cpp:1231-1238），
       shouldEdit 对 AllEditTriggers 直接 force editing（:4390-4391
       `if (trigger == AllEditTriggers) return true;`）。旧断言
       「NoEditTriggers 时 edit 判定失败」与 Qt 相反，改判：NoEditTriggers
       只关交互触发，itemsEditable+模型 flags 具备 ⇒ 仍真开编辑器。 */
    XAbstractItemView_setItemsEditable(v, true);
    XAbstractItemView_setEditTriggers(
        v, XAbstractItemViewEditTrigger_NoEditTriggers);
    XQ_CHECK(XAbstractItemView_edit(v, 0, 0));
    XQ_CHECK(XAbstractItemView_isEditing(v));
    XAbstractItemView_reset(v);
    XQ_CHECK(!XAbstractItemView_isEditing(v));

    XClassDelete((XClass*)v);
    XClassDelete((XClass*)m);
}

/** @brief 编辑门禁：**条目不可用（flags 无 ItemIsEnabled）⇒ 连程序化
 *  edit 也不开编辑器**（Qt 6.8.3 `QAbstractItemViewPrivate::shouldEdit`
 *  qabstractitemview.cpp:4381-4387）。
 *  @details 该判定在 `trigger == AllEditTriggers` 的「force editing」
 *           分支**之前** ⇒ Qt 的 `edit(index)` 公共槽
 *           （qabstractitemview.cpp:1231-1238）对不可用条目同样拒绝。
 *           本库的视图总闸 `m_itemsEditable`（历史约定，Qt 无）**不能**
 *           覆盖该判定——不可用条目一律不可编辑。 */
XQ_TEST(XAbstractItemView, editGateRequiresItemIsEnabled)
{
    XAbstractItemView* v = XAbstractItemView_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XQFlagsModel m;
    XQ_REQUIRE(v != NULL);

    /* 模型：flags = Selectable|Editable|Enabled（条目可用）。 */
    xqFlagsModel_init(&m, 0);
    XAbstractItemView_setModel_base(v, &m.m_base);
    XQ_EQ_I64(XAbstractItemModel_flags_base(&m.m_base, 0, 0) &
                  XItemFlag_ItemIsEnabled,
              XItemFlag_ItemIsEnabled);
    /* 对照组：视图总闸开启 ⇒ 可编辑。 */
    XAbstractItemView_setItemsEditable(v, true);
    XQ_CHECK(XAbstractItemView_edit(v, 0, 0));
    XQ_CHECK(XAbstractItemView_isEditing(v));
    XAbstractItemView_reset(v);
    XQ_CHECK(!XAbstractItemView_isEditing(v));

    /* 模型：flags 去掉 ItemIsEnabled（不可用条目）⇒ **不开编辑器**，
       视图总闸也不能放行（Qt 同口径）。 */
    m.m_dropEnabled = 1;
    XQ_EQ_I64(XAbstractItemModel_flags_base(&m.m_base, 0, 0) &
                  XItemFlag_ItemIsEnabled,
              0);
    XQ_CHECK(!XAbstractItemView_edit(v, 0, 0));
    XQ_CHECK(!XAbstractItemView_isEditing(v));

    /* 视图借用的模型指针 ⇒ 先销视图再销模型。 */
    XClassDelete((XClass*)v);
    XClassDeinit((XClass*)&m);
}

/** @brief 属性 setter/getter 往返、iconSizeChanged 信号与父子所有权。 */
XQ_TEST(XAbstractItemView, settersSignalsAndOwnership)
{
    XWidget* host = XWidget_create(NULL, 0);
    XAbstractItemView* v;
    XAbstractItemModel* rm = NULL; /* 〔view-root〕根真消费锁的借用模型。 */
    int w = -9;
    int h = -9;
    XQ_REQUIRE(host != NULL);

    v = XAbstractItemView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, host, 0);
    XQ_REQUIRE(v != NULL);
    /* 父子所有权：视图随宿主析构（qabstractitemview.h:16 `class
       QAbstractItemView : public QAbstractScrollArea` ⇒ QWidget 派生）。 */
    XQ_CHECK(XWidget_parentWidget((XWidget*)v) == host);
    XQ_CHECK(XWidget_isAncestorOf(host, (XWidget*)v));

    g_aivIconSizeHits = 0;
    XObject_connect((XObject*)v,
                      XSignal(XAbstractItemView_iconSizeChanged_signal),
                      (XObject*)v, xqAiv_iconSizeSlot,
                      XConnectionType_Direct);
    XAbstractItemView_setIconSize(v, 24, 28);
    XQ_EQ_I64(g_aivIconSizeHits, 1);
    XQ_CHECK(g_aivIconW == 24 && g_aivIconH == 28);
    {
        XSize icon = XAbstractItemView_iconSize(v);
        w = icon.width;
        h = icon.height;
    }
    XQ_CHECK(w == 24 && h == 28);
    /* [2026-11-23 对齐] Qt 接受任意 QSize：0 是**合法尺寸**（QSize::isValid
     * 要求两轴 >=0），只有负轴才触发绘制期 PM_SmallIconSize 回落
     * （qabstractitemview.cpp:1622-1629 / :3914-3918）。旧断言「0 拒绝」
     * 与本库旧实现一致、与 Qt 不符，已按 Qt 订正：0 接受并计一次发射。 */
    XAbstractItemView_setIconSize(v, 0, 0);
    XQ_EQ_I64(g_aivIconSizeHits, 2);
    XAbstractItemView_setIconSize(v, 24, 28);
    XQ_EQ_I64(g_aivIconSizeHits, 3);
    XAbstractItemView_setIconSize(v, 24, 28);
    XQ_EQ_I64(g_aivIconSizeHits, 3); /* 同值早退。 */

    /* 选择模式/行为/触发/外观往返。 */
    XAbstractItemView_setSelectionMode(
        v, XAbstractItemViewSelectionMode_MultiSelection);
    XQ_EQ_I64(XAbstractItemView_selectionMode(v),
              XAbstractItemViewSelectionMode_MultiSelection);
    XAbstractItemView_setSelectionBehavior(
        v, XAbstractItemViewSelectionBehavior_SelectRows);
    XQ_EQ_I64(XAbstractItemView_selectionBehavior(v),
              XAbstractItemViewSelectionBehavior_SelectRows);
    XAbstractItemView_setTextElideMode(
        v, XAbstractItemViewTextElideMode_ElideMiddle);
    XQ_EQ_I64(XAbstractItemView_textElideMode(v),
              XAbstractItemViewTextElideMode_ElideMiddle);
    XAbstractItemView_setAlternatingRowColors(v, true);
    XQ_CHECK(XAbstractItemView_alternatingRowColors(v));
    XAbstractItemView_setAutoScroll(v, false);
    XQ_CHECK(!XAbstractItemView_hasAutoScroll(v));
    XAbstractItemView_setAutoScrollMargin(v, 32);
    XQ_EQ_I64(XAbstractItemView_autoScrollMargin(v), 32);
    XAbstractItemView_setTabKeyNavigation(v, true);
    XQ_CHECK(XAbstractItemView_tabKeyNavigation(v));
    XAbstractItemView_setDragEnabled(v, true);
    XQ_CHECK(XAbstractItemView_dragEnabled(v));
    XAbstractItemView_setDragDropMode(v,
                                      XAbstractItemViewDragDropMode_DragOnly);
    XQ_EQ_I64(XAbstractItemView_dragDropMode(v),
              XAbstractItemViewDragDropMode_DragOnly);
    XAbstractItemView_setDropIndicatorShown(v, false);
    XQ_CHECK(!XAbstractItemView_showDropIndicator(v));
    XAbstractItemView_setDefaultDropAction(v, 2); /* MoveAction。 */
    XQ_EQ_I64(XAbstractItemView_defaultDropAction(v), 2);
    XAbstractItemView_setVerticalScrollMode(
        v, XAbstractItemViewScrollMode_ScrollPerPixel);
    XQ_EQ_I64(XAbstractItemView_verticalScrollMode(v),
              XAbstractItemViewScrollMode_ScrollPerPixel);
    XAbstractItemView_resetVerticalScrollMode(v);
    XQ_EQ_I64(XAbstractItemView_verticalScrollMode(v),
              XAbstractItemViewScrollMode_ScrollPerItem);

    /* 〔2026-11-28 view-root〕根真消费锁（取代旧「只存」锁）。Qt
       setRootIndex（qabstractitemview.cpp:1163-1183）＝ ①有效索引必须
       属当前模型（:1166-1169 否则 qWarning+return）②存根 ③
       doDelayedItemsLayout+updateGeometry。本库同源三段：
       拒收 / 存根 / 全量重绑定（枚举·命中·键盘·尺寸按根下维度收口）。 */
    /* ① 无模型：任何非负坐标都是「非当前模型的索引」⇒ 拒收，根保持无效
       （Qt：index.model() != d->model==NULL）。旧「只存」行为已作废。 */
    XAbstractItemView_setRootIndex(v, 1, 2);
    XQ_CHECK(XAbstractItemView_rootIndex(v, &w, &h));
    XQ_CHECK(w == -1 && h == -1);
    {
        /* ②③ 挂 4×3 平铺模型：网格外 (9,9) = 非本模型索引 ⇒ 拒收。 */
        int hr = -9;
        int hc = -9;
        rm = XAbstractItemModel_create();
        XQ_REQUIRE(rm != NULL);
        XAbstractItemModel_setDimension(rm, 4, 3);
        XAbstractItemView_setModel_base(v, rm);
        XAbstractItemView_setRootIndex(v, 9, 9);
        XQ_CHECK(XAbstractItemView_rootIndex(v, &w, &h));
        XQ_CHECK(w == -1 && h == -1);
        /* 网格内 (1,2) = 本模型根级索引 ⇒ 收下并**真消费**：平铺模型根
           = 叶（rowCount(root)=0）⇒ 枚举/命中/键盘/尺寸按 0 行收口。 */
        XAbstractItemView_setRootIndex(v, 1, 2);
        XQ_CHECK(XAbstractItemView_rootIndex(v, &w, &h));
        XQ_CHECK(w == 1 && h == 2);
        XQ_EQ_I64(XAbstractItemView_rootRowCount(v), 0);
        XQ_EQ_I64(XAbstractItemView_rootColumnCount(v), 0);
        XQ_CHECK(!XAbstractItemView_indexAt_base(v, 0, 0, &hr, &hc));
        XQ_EQ_I64(hr, -1);
        XQ_CHECK(!XAbstractItemView_keyboardSearch(v, "a"));
        XQ_EQ_I64(XAbstractItemView_sizeHintForRow(v, 0), -1);
        /* ④ reset() 复位根（Qt reset 经 setRootIndex(QModelIndex())）⇒
           全量枚举恢复（根无效 = 模型顶层 4×3）。 */
        XAbstractItemView_reset(v);
        XQ_CHECK(XAbstractItemView_rootIndex(v, &w, &h));
        XQ_CHECK(w == -1 && h == -1);
        XQ_EQ_I64(XAbstractItemView_rootRowCount(v), 4);
        XQ_EQ_I64(XAbstractItemView_rootColumnCount(v), 3);
        XQ_CHECK(XAbstractItemView_indexAt_base(v, 0, 0, &hr, &hc));
        XQ_CHECK(hr == 0 && hc == 0);
    }

    /* 子控件不手动删除：随 host 析构，漏删即判 [LEAK]。 */
    XClassDelete((XClass*)host);
    /* 视图借用的模型指针：host（含 v）先析构，模型随后。 */
    XClassDelete((XClass*)rm);
}

/**
 * @brief reset{Vertical,Horizontal}ScrollMode 必须经样式取缺省
 *        （〔2026-12-01 L4596〕：此前两处 reset 写死 ScrollPerItem +
 *         早退守卫也比写死值，自定样式的 ScrollPerPixel 缺省被吞）。
 * @details Qt 6.8.3 真值链：构造缺省 = 样式 hint（qabstractitemview.cpp
 *          :119-120）；reset 竖向 = `setVerticalScrollMode(style()->
 *          styleHint(SH_ItemView_ScrollMode))`（:1319-1324，:1321 取提示）
 *          ——setVerticalScrollMode 同值早退（:1307-1308）+ 换值重算步进
 *          （ScrollPerItem ⇒ itemviewChangeSingleStep(1) :1306；
 *          ScrollPerPixel ⇒ setSingleStep(-1) :1310，本库 pixel 分支
 *          取 1px）；横向同源（reset :1356-1361、set :1336-1348、步进
 *          :1344）。QCommonStyle 缺省回 ScrollPerItem（qcommonstyle.cpp
 *          :5414-5416）。
 *          锁四件事：
 *          ① 探针样式（hint=ScrollPerPixel）下 reset **回到样式值**且
 *            滚动条步进随新模式重算（==1）；提示查询计数 ≥1（接线取证：
 *            改前 reset 根本不问样式）；
 *          ② **早退守卫必须比 hint 值**（复核强制口径）：当前值已等于
 *            样式 hint（Pixel）时 reset 保持不动——守卫若比写死的
 *            ScrollPerItem，会把自定样式的 Pixel 吞回 PerItem；
 *          ③ 横向同 hint 同源（Qt :1358 与竖向 :1321 是同一提示）；
 *          ④ 对照组：缺省样式链未实现该 hint 回 0 == ScrollPerItem
 *            （XStyle.c base 回 0 / XCommonStyle default 回 0；施工后
 *            显式 case 也是 0）⇒ reset 行为与改前逐位相同（零回归垫）。
 */
XQ_TEST(XAbstractItemView, resetScrollModeFollowsStyleHint)
{
    XAbstractItemView* v;
    XScrollBar* vbar;
    XScrollBar* hbar;
    XQScrollHintStyle* style;

    v = XAbstractItemView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XQ_REQUIRE(v != NULL);
    style = xqScrollHint_create();
    XQ_REQUIRE(style != NULL);
    XWidget_setStyle((XWidget*)v, (XStyle*)style);
    vbar = XAbstractScrollArea_verticalScrollBar((XAbstractScrollArea*)v);
    hbar = XAbstractScrollArea_horizontalScrollBar((XAbstractScrollArea*)v);
    XQ_REQUIRE(vbar != NULL);
    XQ_REQUIRE(hbar != NULL);

    /* ---- ① 竖向：reset 回样式值（Pixel）+ 步进随新模式重算。 ---- */
    XQ_EQ_I64(XAbstractItemView_verticalScrollMode(v),
              XAbstractItemViewScrollMode_ScrollPerItem);
    /* 播种差异步进：改后 Pixel 分支必须落 1（qabstractitemview.cpp:1310
     * 的本库同款）；改前 PerItem 分支无模型 ⇒ 步进原样保留（≠1）。 */
    XAbstractSlider_setSingleStep((XAbstractSlider*)vbar, 23);
    xqScrollHintCount = 0;
    XAbstractItemView_resetVerticalScrollMode(v);
    XQ_CHECK_MSG(xqScrollHintCount > 0,
                 "reset 必须经样式取缺省（SH_ItemView_ScrollMode），实查 %d 次",
                 xqScrollHintCount);
    XQ_EQ_I64(XAbstractItemView_verticalScrollMode(v),
              XAbstractItemViewScrollMode_ScrollPerPixel);
    XQ_EQ_I64(XAbstractSlider_singleStep((const XAbstractSlider*)vbar), 1);

    /* ---- ② 守卫比 hint 值：当前值 == 样式 hint 时 reset 保持不动 ----
     *（Qt reset 转调 setVerticalScrollMode 的同值早退，:1307-1308；
     * 守卫硬编码 ScrollPerItem 时此处会被吞回 PerItem——复核第 1 条）。 */
    XAbstractItemView_resetVerticalScrollMode(v);
    XQ_EQ_I64(XAbstractItemView_verticalScrollMode(v),
              XAbstractItemViewScrollMode_ScrollPerPixel);
    XQ_EQ_I64(XAbstractSlider_singleStep((const XAbstractSlider*)vbar), 1);

    /* 从显式 PerItem 出发同证（setter 不问样式；reset 问）。 */
    XAbstractItemView_setVerticalScrollMode(
        v, XAbstractItemViewScrollMode_ScrollPerItem);
    XQ_EQ_I64(XAbstractItemView_verticalScrollMode(v),
              XAbstractItemViewScrollMode_ScrollPerItem);
    xqScrollHintCount = 0;
    XAbstractItemView_resetVerticalScrollMode(v);
    XQ_CHECK_MSG(xqScrollHintCount > 0,
                 "reset（显式 PerItem 出发）仍须问样式，实查 %d 次",
                 xqScrollHintCount);
    XQ_EQ_I64(XAbstractItemView_verticalScrollMode(v),
              XAbstractItemViewScrollMode_ScrollPerPixel);
    XQ_EQ_I64(XAbstractSlider_singleStep((const XAbstractSlider*)vbar), 1);

    /* ---- ③ 横向：同一提示同一源（Qt :1358）+ 步进重算（:1344）。 ---- */
    XQ_EQ_I64(XAbstractItemView_horizontalScrollMode(v),
              XAbstractItemViewScrollMode_ScrollPerItem);
    XAbstractSlider_setSingleStep((XAbstractSlider*)hbar, 37);
    xqScrollHintCount = 0;
    XAbstractItemView_resetHorizontalScrollMode(v);
    XQ_CHECK_MSG(xqScrollHintCount > 0,
                 "横向 reset 亦须问样式（同一 SH_ItemView_ScrollMode），实查 %d 次",
                 xqScrollHintCount);
    XQ_EQ_I64(XAbstractItemView_horizontalScrollMode(v),
              XAbstractItemViewScrollMode_ScrollPerPixel);
    XQ_EQ_I64(XAbstractSlider_singleStep((const XAbstractSlider*)hbar), 1);
    XAbstractItemView_resetHorizontalScrollMode(v);
    XQ_EQ_I64(XAbstractItemView_horizontalScrollMode(v),
              XAbstractItemViewScrollMode_ScrollPerPixel);

    /* NULL 入参安全。 */
    XAbstractItemView_resetVerticalScrollMode(NULL);
    XAbstractItemView_resetHorizontalScrollMode(NULL);

    /* ---- ④ 对照组：缺省样式链（hint 回 0 == ScrollPerItem）零回归 ----
     *（施工前后本段逐位相同：改前 reset 写死同值；改后样式 case/base
     * 也回 0——数值同路，见 qcommonstyle.cpp:5414-5416）。 */
    XWidget_setStyle((XWidget*)v, NULL);
    XAbstractItemView_setVerticalScrollMode(
        v, XAbstractItemViewScrollMode_ScrollPerPixel);
    XAbstractItemView_resetVerticalScrollMode(v);
    XQ_EQ_I64(XAbstractItemView_verticalScrollMode(v),
              XAbstractItemViewScrollMode_ScrollPerItem);
    XAbstractItemView_setHorizontalScrollMode(
        v, XAbstractItemViewScrollMode_ScrollPerPixel);
    XAbstractItemView_resetHorizontalScrollMode(v);
    XQ_EQ_I64(XAbstractItemView_horizontalScrollMode(v),
              XAbstractItemViewScrollMode_ScrollPerItem);
    /* 当前值已等于缺省 hint ⇒ 早退保持（值不变，步进同步幂等）。 */
    XAbstractItemView_resetVerticalScrollMode(v);
    XQ_EQ_I64(XAbstractItemView_verticalScrollMode(v),
              XAbstractItemViewScrollMode_ScrollPerItem);

    /* 解挂先于析构（借用指针），随后释放探针样式。 */
    XWidget_setStyle((XWidget*)v, NULL);
    XClassDelete((XClass*)v);
    XClassDelete((XClass*)style);
}

/**
 * @brief resetVerticalScrollMode 模式实际变化分支把视口钉回左上条目
 *        （2026-12-10 L4603 对齐）。
 * @details Qt 6.8.3 事实链：resetVerticalScrollMode
 *          （qabstractitemview.cpp:1319-1324）经 setVerticalScrollMode
 *          转调；其 :1303 `QModelIndex topLeft = indexAt(QPoint(0, 0));`
 *          （换档**前**取视口左上条目）→ 换模式 → 步进 → updateGeometries
 *          → :1310 `scrollTo(topLeft, PositionAtTop)`。同值早退在
 *          :1301-1302（早退**不滚**）。此前 X 换档只改模式位+步进+重绘，
 *          滚动位置原地。基类固定网格 indexAt(0,0)=row0 ⇒ 钉顶即滚动值
 *          归 0（派生视图 indexAt 按视口坐标命中，语义同源）。
 *          锁三件事：
 *          ① 换档（PerItem→Pixel）滚动值从播种的非零值落回顶端（旧行为
 *            原地 500 ⇒ 必红——杀旧实现）；
 *          ② 同值早退不滚（再次 reset，值原地——杀「早退也滚」的过修）；
 *          ③ indexAt 无效（根下无条目）时 reset 换档不崩、不动滚动值
 *            （Qt scrollTo(无效索引) 空操作）。
 */
XQ_TEST(XAbstractItemView, resetScrollModeScrollsToTopLeft)
{
    XAbstractItemView* v;
    XScrollBar* vbar;
    XQScrollHintStyle* style;
    XAbstractItemModel* m;

    v = XAbstractItemView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XQ_REQUIRE(v != NULL);
    style = xqScrollHint_create();
    XQ_REQUIRE(style != NULL);
    XWidget_setStyle((XWidget*)v, (XStyle*)style);
    m = XAbstractItemModel_create();
    XQ_REQUIRE(m != NULL);
    XAbstractItemModel_setDimension(m, 8, 2);
    XAbstractItemView_setModel_base(v, m);
    vbar = XAbstractScrollArea_verticalScrollBar((XAbstractScrollArea*)v);
    XQ_REQUIRE(vbar != NULL);

    /* ---- ① 换档钉顶：PerItem→Pixel，播种值 500 -> indexAt(0,0)=row0 的
     *      PositionAtTop => 滚动值归 0（旧行为原地 500，必红）。 ---- */
    XScrollBar_setRange(vbar, 0, 1000);
    XScrollBar_setValue(vbar, 500);
    XQ_EQ_I64(XScrollBar_value(vbar), 500);           /* 播种确认。 */
    XQ_EQ_I64(XAbstractItemView_verticalScrollMode(v),
              XAbstractItemViewScrollMode_ScrollPerItem);
    XAbstractItemView_resetVerticalScrollMode(v);
    XQ_EQ_I64(XAbstractItemView_verticalScrollMode(v),
              XAbstractItemViewScrollMode_ScrollPerPixel);
    XQ_EQ_I64(XScrollBar_value(vbar), 0);             /* 换档即钉顶。 */

    /* ---- ② 同值早退不滚（Qt :1301-1302 早退在 scrollTo 之前）。 ---- */
    XScrollBar_setValue(vbar, 500);
    XAbstractItemView_resetVerticalScrollMode(v);     /* Pixel == hint。 */
    XQ_EQ_I64(XAbstractItemView_verticalScrollMode(v),
              XAbstractItemViewScrollMode_ScrollPerPixel);
    XQ_EQ_I64(XScrollBar_value(vbar), 500);           /* 原地。 */

    /* ---- ③ indexAt 无效（根下 0 行）＝ Qt 的 scrollTo(无效索引) 空操作：
     *      换档照走（模式位/步进），滚动值不动。 ---- */
    XAbstractItemView_setVerticalScrollMode(
        v, XAbstractItemViewScrollMode_ScrollPerItem);
    XAbstractItemView_setRootIndex(v, 1, 0);          /* 平模型叶 => 根下 0 行。 */
    XQ_EQ_I64(XAbstractItemView_rootRowCount(v), 0);
    XScrollBar_setValue(vbar, 500);
    XAbstractItemView_resetVerticalScrollMode(v);     /* PerItem->Pixel 换档。 */
    XQ_EQ_I64(XAbstractItemView_verticalScrollMode(v),
              XAbstractItemViewScrollMode_ScrollPerPixel);
    XQ_EQ_I64(XScrollBar_value(vbar), 500);           /* 无左上条目：不滚。 */
    XAbstractItemView_setRootIndex(v, -1, -1);        /* 复位根。 */

    /* 解挂先于析构（借用指针），随后释放探针样式。 */
    XWidget_setStyle((XWidget*)v, NULL);
    XClassDelete((XClass*)v);
    XClassDelete((XClass*)style);
    XClassDelete((XClass*)m);
}

/**
 * @brief setVerticalScrollMode 自身换档也必须把视口钉回左上条目
 *        （2026-12-10 L4604 对齐；复用 F1 resetScrollModeScrollsToTopLeft
 *        夹具的播种/早退/无效根三段）。
 * @details Qt 6.8.3 原文（/home/xinyue/Qt-src/6.8.3/Src/qtbase/src/widgets/
 *          itemviews/qabstractitemview.cpp）：
 *          :1297 `void QAbstractItemView::setVerticalScrollMode(ScrollMode mode)`
 *          :1301 `if (mode == d->verticalScrollMode) return;`（同值早退在滚之前）
 *          :1303 `QModelIndex topLeft = indexAt(QPoint(0, 0));`（换档前捕获）
 *          :1310 `scrollTo(topLeft, QAbstractItemView::PositionAtTop);`
 *          resetVerticalScrollMode :1322 `setVerticalScrollMode(sm);` 只是转调。
 *          F1 只修了 reset 转调链；本入口自身换档仍原地不滚 = 真差距。
 *          基类固定网格 indexAt(0,0)=row0 -> 钉顶即滚动值归 0。锁三段：
 *          ① 换档（PerItem→Pixel）种子 500 -> 0（旧行为原地 500 -> 必红，
 *             杀旧实现）；② 同值再设不滚（杀「早退也滚」过修）；
 *          ③ 根下 0 行（indexAt 无效）换档不滚不崩（Qt scrollTo(无效索引)
 *             空操作）。
 */
XQ_TEST(XAbstractItemView, setScrollModeScrollsToTopLeft)
{
    XAbstractItemView* v;
    XScrollBar* vbar;
    XAbstractItemModel* m;

    v = XAbstractItemView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XQ_REQUIRE(v != NULL);
    m = XAbstractItemModel_create();
    XQ_REQUIRE(m != NULL);
    XAbstractItemModel_setDimension(m, 8, 2);
    XAbstractItemView_setModel_base(v, m);
    vbar = XAbstractScrollArea_verticalScrollBar((XAbstractScrollArea*)v);
    XQ_REQUIRE(vbar != NULL);

    /* ---- ① 换档钉顶：PerItem→Pixel，500 -> indexAt(0,0)=row0 归 0。 ---- */
    XScrollBar_setRange(vbar, 0, 1000);
    XScrollBar_setValue(vbar, 500);
    XQ_EQ_I64(XScrollBar_value(vbar), 500);           /* 播种确认。 */
    XQ_EQ_I64(XAbstractItemView_verticalScrollMode(v),
              XAbstractItemViewScrollMode_ScrollPerItem);
    XAbstractItemView_setVerticalScrollMode(
        v, XAbstractItemViewScrollMode_ScrollPerPixel);
    XQ_EQ_I64(XAbstractItemView_verticalScrollMode(v),
              XAbstractItemViewScrollMode_ScrollPerPixel);
    XQ_EQ_I64(XScrollBar_value(vbar), 0);             /* 换档即钉顶。 */

    /* ---- ② 同值早退不滚（Qt :1301-1302 早退在 scrollTo 之前）。 ---- */
    XScrollBar_setValue(vbar, 500);
    XAbstractItemView_setVerticalScrollMode(
        v, XAbstractItemViewScrollMode_ScrollPerPixel); /* 同值。 */
    XQ_EQ_I64(XAbstractItemView_verticalScrollMode(v),
              XAbstractItemViewScrollMode_ScrollPerPixel);
    XQ_EQ_I64(XScrollBar_value(vbar), 500);           /* 原地。 */

    /* ---- ③ indexAt 无效（根下 0 行）：换档照走，滚动值不动。 ---- */
    XAbstractItemView_setVerticalScrollMode(
        v, XAbstractItemViewScrollMode_ScrollPerItem);
    XAbstractItemView_setRootIndex(v, 1, 0);          /* 平模型叶 => 0 行。 */
    XQ_EQ_I64(XAbstractItemView_rootRowCount(v), 0);
    XScrollBar_setValue(vbar, 500);
    XAbstractItemView_setVerticalScrollMode(
        v, XAbstractItemViewScrollMode_ScrollPerPixel);
    XQ_EQ_I64(XAbstractItemView_verticalScrollMode(v),
              XAbstractItemViewScrollMode_ScrollPerPixel);
    XQ_EQ_I64(XScrollBar_value(vbar), 500);           /* 无左上条目：不滚。 */
    XAbstractItemView_setRootIndex(v, -1, -1);        /* 复位根。 */

    XClassDelete((XClass*)v);
    XClassDelete((XClass*)m);
}

/**
 * @brief 横向两入口**不得**钉顶（审计「三入口同 scrollTo」 premise 订正）。
 * @details Qt 6.8.3 原文（同 qabstractitemview.cpp）：
 *          :1336 `void QAbstractItemView::setHorizontalScrollMode(ScrollMode mode)`
 *          :1340-1341 同值早退；:1342 换模式；:1343-1346 步进；
 *          :1347 `updateGeometries();`；:1348 `}`——**无 topLeft、无 scrollTo**。
 *          :1356 `void QAbstractItemView::resetHorizontalScrollMode()`
 *          :1358 hint；:1359 `setHorizontalScrollMode(sm);`——转调上面那个
 *          无 scrollTo 的入口，故同样不钉顶。
 *          全树 `grep -n "scrollTo(topLeft" qabstractitemview.cpp` 仅命中
 *          :1310（竖向）一处。X 当前横向两入口不滚 = 已经与 Qt 一致；给它们
 *          加钉顶反而制造真实偏差。此锁 kills「把 F1 助手误用到横向」的过修。
 */
XQ_TEST(XAbstractItemView, horizontalScrollModeChangeDoesNotPin)
{
    XAbstractItemView* v;
    XScrollBar* hbar;
    XAbstractItemModel* m;

    v = XAbstractItemView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XQ_REQUIRE(v != NULL);
    m = XAbstractItemModel_create();
    XQ_REQUIRE(m != NULL);
    XAbstractItemModel_setDimension(m, 8, 2);
    XAbstractItemView_setModel_base(v, m);
    hbar = XAbstractScrollArea_horizontalScrollBar((XAbstractScrollArea*)v);
    XQ_REQUIRE(hbar != NULL);

    XScrollBar_setRange(hbar, 0, 1000);
    XScrollBar_setValue(hbar, 500);
    XQ_EQ_I64(XAbstractItemView_horizontalScrollMode(v),
              XAbstractItemViewScrollMode_ScrollPerItem);
    XAbstractItemView_setHorizontalScrollMode(
        v, XAbstractItemViewScrollMode_ScrollPerPixel);
    XQ_EQ_I64(XAbstractItemView_horizontalScrollMode(v),
              XAbstractItemViewScrollMode_ScrollPerPixel);
    XQ_EQ_I64(XScrollBar_value(hbar), 500);           /* Qt 无 scrollTo。 */

    /* reset 转调 setHorizontalScrollMode（:1359），同样不滚。 */
    XAbstractItemView_resetHorizontalScrollMode(v);
    XQ_EQ_I64(XAbstractItemView_horizontalScrollMode(v),
              XAbstractItemViewScrollMode_ScrollPerItem);
    XQ_EQ_I64(XScrollBar_value(hbar), 500);

    /* 同值早退也不滚。 */
    XAbstractItemView_setHorizontalScrollMode(
        v, XAbstractItemViewScrollMode_ScrollPerItem);
    XQ_EQ_I64(XScrollBar_value(hbar), 500);

    XClassDelete((XClass*)v);
    XClassDelete((XClass*)m);
}

#if XINPUTMETHOD_ON
/** @brief 读 User 变体的 XRectF 载荷（输入法查询结果）。 */
static bool xqAiv_imReadRect(const XVariant* v, XRectF* out)
{
    if (!v || !out) return false;
    if (XVariant_type((XVariant*)v) != XVariantType_User) return false;
    if (XVariant_dataSize((XVariant*)v) != sizeof(XRectF)) return false;
    XMemcpy(out, XVariant_data((XVariant*)v), sizeof(*out));
    return true;
}
#endif /* XINPUTMETHOD_ON */

/**
 * @brief [2026-12-11 VIEW 订正] 输入法查询虚槽：编辑器转发**仅在
 *        waitForIMCommit 窗口内**（Qt qabstractitemview.cpp:893-906）；
 *        未编辑/非预编辑态 ImCursorRectangle 取当前项 visualRect，
 *        其余链回基类缺省。旧用例「有编辑器即转发」锁的是旧（错）行为，
 *        本批连同用例订正：先断言无转发，再注入 waitForIMCommit 断言
 *        转发 + 矩形 mapTo(view)，最后清位再断言回到视图层。
 */
XQ_TEST(XAbstractItemView, inputMethodQueryForwardsEditor)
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

    /* [2026-12-11 VIEW] Qt 构造期置 WA_InputMethodEnabled（:117）⇒
     * ImEnabled 真值；旧壳不置位时基类查询为 false，杀旧行为。 */
    var = XWidget_inputMethodQuery_base((const XWidget*)v,
                                   XInputMethodQuery_ImEnabled);
    XQ_CHECK_PTR(var);
    if (var) {
        XQ_CHECK(XVariant_toBool(var));
        XClassDelete((XClass*)var);
    }

    /* 无当前索引：链回基类缺省——ImCursorRectangle = (w/2, 0, 1, h)。 */
    var = XWidget_inputMethodQuery_base((const XWidget*)v,
                                   XInputMethodQuery_ImCursorRectangle);
    XQ_CHECK_PTR(var);
    if (var) {
        XQ_CHECK(xqAiv_imReadRect(var, &rectF));
        XQ_EQ_I64((long long)rectF.x, 120); /* 240 / 2 */
        XQ_EQ_I64((long long)rectF.y, 0);
        XQ_EQ_I64((long long)rectF.width, 1);
        XQ_EQ_I64((long long)rectF.height, 120);
        XClassDelete((XClass*)var);
    }

    /* 有当前索引：ImCursorRectangle 按 visualRect 给出（基类网格
       80x24 ⇒ (1,1) 的矩形是 (80,24,80,24)）。 */
    XAbstractItemView_setCurrentIndex(v, 1, 1);
    var = XWidget_inputMethodQuery_base((const XWidget*)v,
                                   XInputMethodQuery_ImCursorRectangle);
    XQ_CHECK_PTR(var);
    if (var) {
        XQ_CHECK(xqAiv_imReadRect(var, &rectF));
        XQ_EQ_I64((long long)rectF.x, 80);
        XQ_EQ_I64((long long)rectF.y, 24);
        XQ_EQ_I64((long long)rectF.width, 80);
        XQ_EQ_I64((long long)rectF.height, 24);
        XClassDelete((XClass*)var);
    }
    /* 未编辑时 ImSurroundingText 无承载（基类缺省 NULL=无效 QVariant）。 */
    XQ_CHECK(XWidget_inputMethodQuery_base((const XWidget*)v,
                                      XInputMethodQuery_ImSurroundingText) ==
             NULL);

    /* 编辑中但 waitForIMCommit=false（缺省，X 无 preedit 通道）：**不转发**
     * ——Qt :893 的门未开，查询按视图层处理（ImSurroundingText 仍无效）。
     * 旧「有编辑器即转发」在这一点必红。当前项与编辑器同格 (0,0)。 */
    XAbstractItemView_setCurrentIndex(v, 0, 0);
    XAbstractItemView_setItemsEditable(v, true);
    XQ_CHECK(XAbstractItemView_edit(v, 0, 0));
    XQ_CHECK(XAbstractItemView_isEditing(v));
    XQ_CHECK(XWidget_inputMethodQuery_base((const XWidget*)v,
                                      XInputMethodQuery_ImSurroundingText) ==
             NULL);
    var = XWidget_inputMethodQuery_base((const XWidget*)v,
                                   XInputMethodQuery_ImCursorRectangle);
    XQ_CHECK_PTR(var);
    if (var) {
        XQ_CHECK(xqAiv_imReadRect(var, &rectF));
        /* 视图级：当前项 (0,0) 的 visualRect = (0,0,80,24)，不是编辑器光标。 */
        XQ_EQ_I64((long long)rectF.x, 0);
        XQ_EQ_I64((long long)rectF.y, 0);
        XQ_EQ_I64((long long)rectF.width, 80);
        XQ_EQ_I64((long long)rectF.height, 24);
        XClassDelete((XClass*)var);
    }

    /* 注入 waitForIMCommit=true：转给编辑器（内嵌 XLineEdit 装载了条目
     * 文本 ⇒ ImSurroundingText 拿到 "cell"），光标矩形经 mapTo(view)。 */
    XAbstractItemView_setWaitForIMCommit(v, true);
    var = XWidget_inputMethodQuery_base((const XWidget*)v,
                                   XInputMethodQuery_ImSurroundingText);
    XQ_CHECK_PTR(var);
    if (var) {
        const XString* text = XString_fromVariant_const(var);
        XQ_CHECK_PTR(text);
        if (text) XQ_EQ_STR(XString_toUtf8(text), "cell");
        XClassDelete((XClass*)var);
    }
    var = XWidget_inputMethodQuery_base((const XWidget*)v,
                                   XInputMethodQuery_ImCursorRectangle);
    XQ_CHECK_PTR(var);
    if (var) {
        XQ_CHECK(xqAiv_imReadRect(var, &rectF));
        XQ_CHECK(rectF.height > 0.0f);
        XQ_CHECK(!(rectF.x == 0.0f && rectF.y == 0.0f &&
                   rectF.width == 80.0f && rectF.height == 24.0f));
        XClassDelete((XClass*)var);
    }
    XAbstractItemView_setWaitForIMCommit(v, false);

    /* 复位（放弃分支）关闭编辑器：查询回到视图层（ImSurroundingText
       重新变为无效变体）。 */
    XAbstractItemView_reset(v);
    XQ_CHECK(!XAbstractItemView_isEditing(v));
    XQ_CHECK(XWidget_inputMethodQuery_base((const XWidget*)v,
                                      XInputMethodQuery_ImSurroundingText) ==
             NULL);

    XClassDelete((XClass*)v);
    XClassDelete((XClass*)m);
#endif /* XINPUTMETHOD_ON */
}

/* ==================== Tab 项导航（tabKeyNavigation） ==================== */

/** @brief currentChanged 命中计数与最近一次载荷。
 *  @note  Qt 6.8 的 QAbstractItemView::currentChanged 是 **protected 槽**
 *        （不是信号，qabstractitemview.h:222），由选择模型驱动——
 *        qabstractitemview.cpp:822-823
 *        `connect(d->selectionModel, &QItemSelectionModel::currentChanged,
 *        this, &QAbstractItemView::currentChanged)`；本框架无视图级
 *        currentChanged 信号，对等观测点是选择模型的 currentChanged
 *        （视图与选择模型同步当前索引，XItemSelectionModel.c:945-950）。 */
static int g_aivCurHits;      /**< currentChanged 命中次数。 */
static int g_aivCurRow;       /**< 最近一次 currentChanged 的当前行。 */
static int g_aivCurCol;       /**< 最近一次 currentChanged 的当前列。 */
static int g_aivCurPrevRow;   /**< 最近一次 currentChanged 的前行。 */
static int g_aivCurPrevCol;   /**< 最近一次 currentChanged 的前列。 */

/** @brief currentChanged(row,col,prevRow,prevCol) 槽。 */
static void xqAiv_currentChangedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    ++g_aivCurHits;
    if (!args) return;
    XVarList_args_4(args, int, row, int, col, int, prevRow, int, prevCol);
    g_aivCurRow = row;
    g_aivCurCol = col;
    g_aivCurPrevRow = prevRow;
    g_aivCurPrevCol = prevCol;
}

/** @brief 向视图投递一次按键（对标 Qt 探针的 QTest::keyClick 落点：键事件
 *         进视图的 keyPressEvent 虚槽）。 */
static void xqAiv_pressKey(XAbstractItemView* v, int key,
                           XKeyboardModifiers mods)
{
    XKeyEvent ke;
    if (!v) return;
    XKeyEvent_init(&ke, XEVENT_TYPE_KEY_PRESS, key, mods);
    XWidget_keyPressEvent_base((XWidget*)v, (XEvent*)&ke);
}

/** @brief 断言视图当前索引落在 (row,col)。 */
#define XQ_AIV_CURRENT(v, r, c)                                          \
    do {                                                                 \
        int aiv_r = -9;                                                  \
        int aiv_c = -9;                                                  \
        XQ_CHECK(XAbstractItemView_currentIndex((v), &aiv_r, &aiv_c));  \
        XQ_EQ_I64(aiv_r, (r));                                           \
        XQ_EQ_I64(aiv_c, (c));                                           \
    } while (0)

/**
 * @brief Tab/Backtab 项导航：缺省 false ⇒ 零行为变化；开启后逐格前进/后退
 *        （行主序，末格回绕首格 / 首格回绕末格）。
 * @details 真值依据（Qt 6.8.0 offscreen 探针 + Qt 6.8.3 源码）：
 *          - 缺省 false：qabstractitemview.cpp:64（构造置 false）、
 *            qabstractitemview.cpp:2439-2446（Key_Tab/Key_Backtab 分支
 *            以 tabKeyNavigation 为闸）⇒ 关闭时视图不因该键改当前项、
 *            事件接受态与改前一致；
 *          - 落点：QTableView 口径（qtableview.cpp:1862-1943）——
 *            MoveNext 行主序下一格、行末换行、表末回绕首格；
 *            MovePrevious 行主序上一格、行首回到行尾、表首回绕末格；
 *            探针实测（3×2 QTableView，tabKeyNavigation(true)）：
 *            (0,0)→Tab⇒(0,1)→(1,0)→(1,1)→(2,0)→(2,1)→Tab⇒**(0,0) 回绕**；
 *            (0,0)+Backtab⇒**(2,1) 回绕**。
 */
XQ_TEST(XAbstractItemView, tabKeyNavigationMovesCurrent)
{
    XWidget* window = XWidget_create(NULL, 0);
    XAbstractItemView* v;
    XAbstractItemModel* m;
    XQ_REQUIRE(window != NULL);
    v = XAbstractItemView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, window, 0);
    m = XAbstractItemModel_create();
    XQ_REQUIRE(v != NULL && m != NULL);

    XAbstractItemModel_setDimension(m, 3, 2);
    XAbstractItemView_setModel_base(v, m);
    XWidget_show(window);
    XWidget_show((XWidget*)v);

    /* ---- 缺省 false（Qt 基类缺省同）：Tab/Backtab 不改当前项 ---- */
    XQ_CHECK(!XAbstractItemView_tabKeyNavigation(v));
    XAbstractItemView_setCurrentIndex(v, 0, 0);
    xqAiv_pressKey(v, XKey_Tab, XKeyboardModifier_NoModifier);
    XQ_AIV_CURRENT(v, 0, 0);
    xqAiv_pressKey(v, XKey_Backtab, XKeyboardModifier_NoModifier);
    XQ_AIV_CURRENT(v, 0, 0);

    /* ---- 开启后：Tab 逐格前进（行主序），末格回绕首格 ---- */
    XAbstractItemView_setTabKeyNavigation(v, true);
    XQ_CHECK(XAbstractItemView_tabKeyNavigation(v));
    XAbstractItemView_setCurrentIndex(v, 0, 0);
    xqAiv_pressKey(v, XKey_Tab, XKeyboardModifier_NoModifier);
    XQ_AIV_CURRENT(v, 0, 1);
    xqAiv_pressKey(v, XKey_Tab, XKeyboardModifier_NoModifier);
    XQ_AIV_CURRENT(v, 1, 0);
    xqAiv_pressKey(v, XKey_Tab, XKeyboardModifier_NoModifier);
    XQ_AIV_CURRENT(v, 1, 1);
    xqAiv_pressKey(v, XKey_Tab, XKeyboardModifier_NoModifier);
    XQ_AIV_CURRENT(v, 2, 0);
    xqAiv_pressKey(v, XKey_Tab, XKeyboardModifier_NoModifier);
    XQ_AIV_CURRENT(v, 2, 1);
    xqAiv_pressKey(v, XKey_Tab, XKeyboardModifier_NoModifier);
    XQ_AIV_CURRENT(v, 0, 0); /* 表末回绕首格（探针真值）。 */

    /* ---- Backtab 逐格后退，首格回绕末格 ---- */
    xqAiv_pressKey(v, XKey_Backtab, XKeyboardModifier_NoModifier);
    XQ_AIV_CURRENT(v, 2, 1);
    xqAiv_pressKey(v, XKey_Backtab, XKeyboardModifier_NoModifier);
    XQ_AIV_CURRENT(v, 2, 0);
    xqAiv_pressKey(v, XKey_Backtab, XKeyboardModifier_NoModifier);
    XQ_AIV_CURRENT(v, 1, 1);
    xqAiv_pressKey(v, XKey_Backtab, XKeyboardModifier_NoModifier);
    XQ_AIV_CURRENT(v, 1, 0);
    xqAiv_pressKey(v, XKey_Backtab, XKeyboardModifier_NoModifier);
    XQ_AIV_CURRENT(v, 0, 1);
    xqAiv_pressKey(v, XKey_Backtab, XKeyboardModifier_NoModifier);
    XQ_AIV_CURRENT(v, 0, 0);

    /* ---- Shift+Tab 归一为 Backtab 口径（后退一格）----
     * 平台把 Shift+Tab 递成 Key_Backtab（Qt 口径，qwidget.cpp:8996-8999），
     * 部分后端递成 Key_Tab+Shift ⇒ 本框架按同一口径归一。 */
    XAbstractItemView_setCurrentIndex(v, 1, 1);
    xqAiv_pressKey(v, XKey_Tab, XKeyboardModifier_ShiftModifier);
    XQ_AIV_CURRENT(v, 1, 0);

    XClassDelete((XClass*)window); /* 视图随窗口析构。 */
    XClassDelete((XClass*)m);
}

/**
 * @brief Tab 项导航驱动当前索引变化的信号（Qt 6.8：视图的 currentChanged
 *        是 protected 槽，由选择模型的 currentChanged 驱动——
 *        qabstractitemview.cpp:822-823；本框架观测选择模型的同名信号）。
 */
XQ_TEST(XAbstractItemView, tabKeyNavigationEmitsCurrentChanged)
{
    XWidget* window = XWidget_create(NULL, 0);
    XAbstractItemView* v;
    XAbstractItemModel* m;
    XItemSelectionModel* sm;
    XQ_REQUIRE(window != NULL);
    v = XAbstractItemView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, window, 0);
    m = XAbstractItemModel_create();
    XQ_REQUIRE(v != NULL && m != NULL);

    XAbstractItemModel_setDimension(m, 3, 2);
    XAbstractItemView_setModel_base(v, m);
    XWidget_show(window);
    XWidget_show((XWidget*)v);
    sm = XAbstractItemView_selectionModel(v);
    XQ_REQUIRE(sm != NULL);

    g_aivCurHits = 0;
    XObject_connect((XObject*)sm,
                    XSignal(XItemSelectionModel_currentChanged_signal),
                    (XObject*)sm, xqAiv_currentChangedSlot,
                    XConnectionType_Direct);

    /* 缺省 false：Tab 不改当前项 ⇒ 无 currentChanged。 */
    XAbstractItemView_setCurrentIndex(v, 0, 0);
    g_aivCurHits = 0;
    xqAiv_pressKey(v, XKey_Tab, XKeyboardModifier_NoModifier);
    XQ_EQ_I64(g_aivCurHits, 0);

    /* 开启后：Tab 改当前项 ⇒ currentChanged 发出（载荷含新旧当前项）。 */
    XAbstractItemView_setTabKeyNavigation(v, true);
    g_aivCurHits = 0;
    xqAiv_pressKey(v, XKey_Tab, XKeyboardModifier_NoModifier);
    XQ_EQ_I64(g_aivCurHits, 1);
    XQ_EQ_I64(g_aivCurRow, 0);
    XQ_EQ_I64(g_aivCurCol, 1);
    XQ_EQ_I64(g_aivCurPrevRow, 0);
    XQ_EQ_I64(g_aivCurPrevCol, 0);

    /* Backtab 同样驱动一次（当前项回退一格）。 */
    g_aivCurHits = 0;
    xqAiv_pressKey(v, XKey_Backtab, XKeyboardModifier_NoModifier);
    XQ_EQ_I64(g_aivCurHits, 1);
    XQ_EQ_I64(g_aivCurRow, 0);
    XQ_EQ_I64(g_aivCurCol, 0);
    XQ_EQ_I64(g_aivCurPrevRow, 0);
    XQ_EQ_I64(g_aivCurPrevCol, 1);

    XClassDelete((XClass*)window);
    XClassDelete((XClass*)m);
}

/**
 * @brief 焦点链（**槽级**直调 XWidget_focusNextPrevChild_base）：
 *        tabKeyNavigation 开启 ⇒ Tab 项导航优先、焦点留在视图内
 *        （Qt qabstractitemview.cpp:1659-1669：合成 Tab/Backtab 事件，
 *        被接受即 `return true` 消费焦点移动）；关闭 ⇒ 视图不吞焦点遍历，
 *        焦点链照旧走到下一控件。
 * @note  本段断言的是**虚槽级**行为（直接调 focusNextPrevChild 入口），
 *        不是「真实按键的端到端」：框架的 Tab 端到端路径由
 *        XWidget.c:6220 的「事件未被接受」闸决定，而框架事件**缺省已
 *        接受**（XEvent.c:78，对标 Qt qcoreevent.h:344）⇒ 视图
 *        keyPressEvent 在关闭态不碰事件状态时，焦点链在端到端根本不
 *        触发（焦点留在视图）。Qt 侧相反：QWidget::event **先**走
 *        focusNextPrevChild（qwidget.cpp:8992-9003），tabKeyNavigation
 *        关闭时 Tab 直接把焦点交给下一控件（Qt 6.8.0 探针实测）。
 *        该端到端差异是本批之前既有的（XWidget 域），本域「缺省零行为
 *        变化」成立，但**不可**被读成「端到端与 Qt 一致」。
 */
XQ_TEST(XAbstractItemView, tabKeyNavigationFocusChain)
{
    XWidget* window = XWidget_create(NULL, 0);
    XAbstractItemView* v;
    XAbstractItemModel* m;
    XWidget* other;
    XQ_REQUIRE(window != NULL);
    v = XAbstractItemView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, window, 0);
    m = XAbstractItemModel_create();
    /* 文档序在视图之后的第二个可聚焦控件（焦点链的下一站）。 */
    other = XWidget_create(window, 0);
    XQ_REQUIRE(v != NULL && m != NULL && other != NULL);
    XWidget_setFocusPolicy(other, XWidgetFocusPolicy_StrongFocus);

    XAbstractItemModel_setDimension(m, 3, 2);
    XAbstractItemView_setModel_base(v, m);
    XWidget_show(window);
    XWidget_show((XWidget*)v);
    XWidget_show(other);

    /* ---- 缺省 false（槽级）：视图不吞焦点遍历 ⇒ 焦点链走到下一控件 ---- */
    XAbstractItemView_setCurrentIndex(v, 0, 0);
    XWidget_setFocus((XWidget*)v);
    XQ_CHECK(XWidget_focusWidget(window) == (XWidget*)v);
    XQ_CHECK(XWidget_focusNextPrevChild_base((XWidget*)v, true));
    XQ_CHECK(XWidget_focusWidget(window) == other);

    /* ---- 开启 true（槽级）：Tab 项导航优先 ⇒ 焦点留在视图内 ---- */
    XWidget_setFocus((XWidget*)v);
    XAbstractItemView_setTabKeyNavigation(v, true);
    XQ_CHECK(XWidget_focusNextPrevChild_base((XWidget*)v, true));
    XQ_CHECK(XWidget_focusWidget(window) == (XWidget*)v);
    /* 焦点留在视图的同时当前项前进一格（对标 Qt 合成事件的同一路径）。 */
    XQ_AIV_CURRENT(v, 0, 1);
    /* Backtab 方向同理（焦点仍在视图内，当前项后退一格）。 */
    XQ_CHECK(XWidget_focusNextPrevChild_base((XWidget*)v, false));
    XQ_CHECK(XWidget_focusWidget(window) == (XWidget*)v);
    XQ_AIV_CURRENT(v, 0, 0);

    XClassDelete((XClass*)window);
    XClassDelete((XClass*)m);
}

/**
 * @brief Tab 项导航的选择集合语义（对标 Qt 6.8 探针真值）：
 *        - SingleSelection：选择**跟随**当前项（ClearAndSelect）——
 *          Qt 源码 qabstractitemview.cpp:4140-4181 的 SingleSelection
 *          分支对 KeyPress 事件返回 ClearAndSelect|behaviorFlags；
 *          探针实测：QTableView(SingleSelection) 按 Tab 后
 *          selectedIndexes 由 [(0,0)] 变为 [(0,1)]。
 *          （任务书验收⑤ 写「单选时导航不选中新格」与 Qt 6.8 相反，
 *          按 Qt 真语义落码并在此登记差异。）
 *        - MultiSelection：选择集合**不变**（NoUpdate）——Qt
 *          multiSelectionCommand 对非 Space/Select 键回落 NoUpdate
 *          （qabstractitemview.cpp:4190-4196），探针实测选择集合保持
 *          [(0,0)]。当前项照常移动：与 NoSelection 同一放行门
 *          （SH_ItemView_MovementWithoutUpdatingSelection 缺省 true，
 *          见下方 NoSelection 条目的 :2453-2455/:5317-5318 引文）；
 *          [B24 multi-nav 订正] 本条目 B21 时只引到 NoUpdate 半截、
 *          曾被登记为「偏离 Qt 整键忽略语义」——Qt 6.8 桌面口径下
 *          方向键同样移动当前项（探针 probe2 A2：Down cur (2,0)→(3,0)、
 *          选区不变、accepted=1），X 行为本就与之一致，偏差登记作废，
 *          全量取证见 multiSelectionNavMovesCurrentAndSpaceToggles。
 *        - NoSelection：选择集合恒空、当前项照常移动——Qt 里
 *          selectionCommand 的 NoSelection → NoUpdate
 *          （qabstractitemview.cpp:4148-4150），而**当前项仍能移动**靠的
 *          是样式提示 SH_ItemView_MovementWithoutUpdatingSelection
 *          （qcommonstyle.cpp:5317-5318 缺省返 true；放行条件见
 *          qabstractitemview.cpp:2453-2455 `command != NoUpdate ||
 *          style()->styleHint(...)`）；本框架等价口径＝选择集合不动
 *          （NoUpdate）+ 当前项照常移动。
 * @note  各模式分段前显式 clearSelection：Qt 的 setSelectionMode **不清**
 *        既有选区（本文件 setModelResetsCurrentAndSelection 段已记该口径），
 *        不清则上一段的选区会带进下一段，断言不可比。
 */
XQ_TEST(XAbstractItemView, tabKeyNavigationSelectionModes)
{
    XWidget* window = XWidget_create(NULL, 0);
    XAbstractItemView* v;
    XAbstractItemModel* m;
    XItemSelectionModel* sm;
    XQ_REQUIRE(window != NULL);
    v = XAbstractItemView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, window, 0);
    m = XAbstractItemModel_create();
    XQ_REQUIRE(v != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 3, 2);
    XAbstractItemView_setModel_base(v, m);
    XWidget_show(window);
    XWidget_show((XWidget*)v);
    sm = XAbstractItemView_selectionModel(v);
    XQ_REQUIRE(sm != NULL);
    XAbstractItemView_setTabKeyNavigation(v, true);

    /* ---- SingleSelection：选择跟随当前项（Qt ClearAndSelect）---- */
    XAbstractItemView_setSelectionMode(
        v, XAbstractItemViewSelectionMode_SingleSelection);
    XItemSelectionModel_clearSelection(sm);
    XAbstractItemView_setCurrentIndex(v, 0, 0);
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 0, 0));
    xqAiv_pressKey(v, XKey_Tab, XKeyboardModifier_NoModifier);
    XQ_AIV_CURRENT(v, 0, 1);
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 0, 1));
    XQ_CHECK(!XItemSelectionModel_isSelected(sm, 0, 0));
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 1);

    /* ---- MultiSelection：Tab 导航不触碰选择集合（Qt NoUpdate）---- */
    XAbstractItemView_setSelectionMode(
        v, XAbstractItemViewSelectionMode_MultiSelection);
    XItemSelectionModel_clearSelection(sm);
    XAbstractItemView_setCurrentIndex(v, 0, 0);
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 0, 0));
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 1);
    xqAiv_pressKey(v, XKey_Tab, XKeyboardModifier_NoModifier);
    XQ_AIV_CURRENT(v, 0, 1);
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 0, 0));
    XQ_CHECK(!XItemSelectionModel_isSelected(sm, 0, 1));
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 1);

    /* ---- NoSelection：选择集合恒空，当前项照常移动 ---- */
    XAbstractItemView_setSelectionMode(
        v, XAbstractItemViewSelectionMode_NoSelection);
    XItemSelectionModel_clearSelection(sm);
    XAbstractItemView_setCurrentIndex(v, 0, 0);
    xqAiv_pressKey(v, XKey_Tab, XKeyboardModifier_NoModifier);
    XQ_AIV_CURRENT(v, 0, 1);
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 0);

    /* ---- ExtendedSelection：选择跟随当前项（Qt ClearAndSelect）---- */
    XAbstractItemView_setSelectionMode(
        v, XAbstractItemViewSelectionMode_ExtendedSelection);
    XItemSelectionModel_clearSelection(sm);
    XAbstractItemView_setCurrentIndex(v, 0, 0);
    xqAiv_pressKey(v, XKey_Tab, XKeyboardModifier_NoModifier);
    XQ_AIV_CURRENT(v, 0, 1);
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 0, 1));
    XQ_CHECK(!XItemSelectionModel_isSelected(sm, 0, 0));
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 1);

    XClassDelete((XClass*)window);
    XClassDelete((XClass*)m);
}

/* ==================== 派生视图的 Tab 可达（B22） ==================== */

static int g_aivTabActHits; /**< XTableWidget itemActivated 命中次数。 */
static int g_aivTabCollapseHits; /**< XTreeWidget itemCollapsed 命中次数。 */

/* ==================== B23 Return 激活 + 未处理键上抛 ==================== */

static int g_aivActivatedHits; /**< activated(row,col) 命中次数。 */
static int g_aivActivatedRow;  /**< 最近一次 activated 行。 */
static int g_aivActivatedCol;  /**< 最近一次 activated 列。 */

/** @brief 视图级 activated(row,col) 槽（判「Return 发激活且载荷=当前项」）。 */
static void xqAiv_activatedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    ++g_aivActivatedHits;
    if (!args) return;
    XVarList_args_2(args, int, row, int, col);
    g_aivActivatedRow = row;
    g_aivActivatedCol = col;
}

/** @brief XTableWidget itemActivated 槽（判「Return 走自有激活路径」）。 */
static void xqAiv_tableItemActivatedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_aivTabActHits;
}

/** @brief XTreeWidget itemCollapsed 槽（判「Left 走自有收拢路径」）。 */
static void xqAiv_treeItemCollapsedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_aivTabCollapseHits;
}

/** @brief 投递一次按键并回传**事件接受态**。
 * @details 与 xqAiv_pressKey 同一落点（虚分派到最派生实现的 keyPressEvent
 *          槽），只多回传接受态，供「缺省态行为与改前一致」的回归断言用。
 *          本框架事件**缺省已接受**（XEvent.c:78，对标 Qt
 *          qcoreevent.h:344）⇒ 「视图是否消费该键」= 事件是否被接受。
 */
static bool xqAiv_pressKeyAccept(XAbstractItemView* v, int key,
                                 XKeyboardModifiers mods)
{
    XKeyEvent ke;
    if (!v) return false;
    XKeyEvent_init(&ke, XEVENT_TYPE_KEY_PRESS, key, mods);
    XWidget_keyPressEvent_base((XWidget*)v, (XEvent*)&ke);
    return XEvent_isAccepted((XEvent*)&ke);
}

/**
 * @brief 派生视图的 Tab/Backtab 项导航**可达**（B22）。
 * @details 缺口成因：B21 把 tabKeyNavigation 的 Tab 分支落在
 *          **XAbstractItemView::keyPressEvent**（qabstractitemview.cpp
 *          :2439-2446），但 XTreeView / XTreeWidget / XTableWidget 各自
 *          覆写了 keyPressEvent 且回落链止于 XWidget ⇒ **到不了**该分支
 *          ⇒ 派生视图内 Tab 无法做项导航。
 * @details 真值依据（Qt 6.8.3 源码 + 本机 Qt 6.8.0 offscreen 探针）：
 *          - QTreeView::keyPressEvent 处理完 Asterisk/Plus/Minus 后
 *            **无条件**回落基类（qtreeview.cpp:2096
 *            `QAbstractItemView::keyPressEvent(event);`）⇒ Tab/Backtab
 *            落基类 Tab 分支；
 *          - QTreeWidget / QTableWidget **不覆写** keyPressEvent
 *            （qtreewidget.cpp / qtablewidget.cpp 全文无 keyPressEvent）
 *            ⇒ 走 QTreeView / QTableView 的同一条链；
 *          - 探针实测（QTableView 3×2，tabKeyNavigation(true)）：
 *            (0,0)→Tab⇒(0,1)→(1,0)→(1,1)→(2,0)→(2,1)→Tab⇒**回绕**
 *            (0,0)；(0,0)+Backtab⇒**回绕**(2,1)；
 *          - 探针实测（QTreeView，tabKeyNavigation(false)）：按 Tab 时
 *            **keyPressEvent 调用次数=0**（视图根本不消费该键 ⇒ 焦点链
 *            直接接管）；tabKeyNavigation(true) 时调用次数=1
 *            （focusNextPrevChild 合成 Tab 事件喂虚槽，
 *            qabstractitemview.cpp:1659-1669）。
 *          - **B24（2026-11-20）口径分型**：落点由 moveCursor 虚槽
 *            （qabstractitemview.h:251-252）按视图自定——树族纵向移动
 *            且末/首项停住（qtreeview.cpp:2275-2288 + below/above
 *            qtreeview_p.h:223-226 + 探针 accepted=false）、表格族行主序
 *            回绕（qtableview.cpp:1862-1943）；本用例树族两段已照 Qt
 *            原文翻正，表格段维持基类口径。
 */
XQ_TEST(XAbstractItemView, tabKeyNavigationReachableInDerivedViews)
{
    XWidget* window = XWidget_create(NULL, 0);
    XTreeView* tv;
    XTreeWidget* tw;
    XTableWidget* tabw;
    XAbstractItemModel* m;
    XQ_REQUIRE(window != NULL);

    /* ==================== XTreeView ==================== */
    tv = XTreeView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, window, 0);
    m = XAbstractItemModel_create();
    XQ_REQUIRE(tv != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 3, 2);
    XAbstractItemView_setModel_base(&tv->m_base, m);
    XWidget_show(window);
    XWidget_show((XWidget*)tv);

    /* 缺省 false（Qt 基类缺省同）：Tab 不改当前项；事件**未被消费**
     * （改前 Tab 走 XWidget 的忽略默认 ⇒ 未接受 ⇒ 焦点链照旧）。 */
    XQ_CHECK(!XAbstractItemView_tabKeyNavigation(&tv->m_base));
    XAbstractItemView_setCurrentIndex(&tv->m_base, 0, 0);
    XQ_CHECK(!xqAiv_pressKeyAccept(&tv->m_base, XKey_Tab,
                                   XKeyboardModifier_NoModifier));
    XQ_AIV_CURRENT(&tv->m_base, 0, 0);

    /* 开启后：Tab **纵向前进**（below，列保留——B24 2026-11-20 对齐 Qt：
     * qtreeview.cpp:2275-2281 MoveNext/MoveDown 同 case 返回
     * d->below(vi) 且列取 current.column()；非行主序逐格）；末项停住
     * 不回绕（below 越界返回传入项自身，qtreeview_p.h:225-226；Qt
     * 6.8.0 offscreen 探针：QTreeView 末项+Tab current 停住、
     * accepted=false）。
     * [B24 改断言依据] B22 旧断言按基类行主序回绕口径写；QTreeView
     * 有自己的 moveCursor 覆写（qtreeview.cpp:2247-2288），B24 开放
     * moveCursor 虚槽后 XTreeView 挂同口径覆写——本段照 Qt 原文与
     * 探针翻正为纵向停住口径。 */
    XAbstractItemView_setTabKeyNavigation(&tv->m_base, true);
    XQ_CHECK(XAbstractItemView_tabKeyNavigation(&tv->m_base));
    XAbstractItemView_setCurrentIndex(&tv->m_base, 0, 0);
    XQ_CHECK(xqAiv_pressKeyAccept(&tv->m_base, XKey_Tab,
                                  XKeyboardModifier_NoModifier));
    XQ_AIV_CURRENT(&tv->m_base, 1, 0);
    xqAiv_pressKey(&tv->m_base, XKey_Tab, XKeyboardModifier_NoModifier);
    XQ_AIV_CURRENT(&tv->m_base, 2, 0);
    /* 末项 Tab：停住（below 越界返回自身）且事件未消费（探针
     * accepted=false）——对照表格族基类口径的回绕。 */
    XQ_CHECK(!xqAiv_pressKeyAccept(&tv->m_base, XKey_Tab,
                                   XKeyboardModifier_NoModifier));
    XQ_AIV_CURRENT(&tv->m_base, 2, 0);

    /* Backtab 纵向后退（above），首项停住不回绕（above 越界返回自身，
     * qtreeview_p.h:223-224；探针 [9]：首项+Backtab current 停 0、
     * accepted=false）。 */
    xqAiv_pressKey(&tv->m_base, XKey_Backtab, XKeyboardModifier_NoModifier);
    XQ_AIV_CURRENT(&tv->m_base, 1, 0);
    xqAiv_pressKey(&tv->m_base, XKey_Backtab, XKeyboardModifier_NoModifier);
    XQ_AIV_CURRENT(&tv->m_base, 0, 0);
    /* 首项 Backtab：停住且事件未消费（对照表格族基类口径的回绕）。 */
    XQ_CHECK(!xqAiv_pressKeyAccept(&tv->m_base, XKey_Backtab,
                                   XKeyboardModifier_NoModifier));
    XQ_AIV_CURRENT(&tv->m_base, 0, 0);

    XClassDelete((XClass*)m); /* 视图随窗口析构。 */

    /* ==================== XTreeWidget ==================== */
    tw = XTreeWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, window, 0);
    XQ_REQUIRE(tw != NULL);
    XTreeWidget_setColumnCount(tw, 2);
    XQ_EQ_I64(XTreeWidget_addTopLevelItems(
                  tw, (const char* const[]){ "r0", "r1", "r2", NULL }, 3),
              3);
    XWidget_show((XWidget*)tw);

    /* 缺省 false：Tab 不改当前项、事件未被消费（同改前）。 */
    XQ_CHECK(!XAbstractItemView_tabKeyNavigation(&tw->m_base.m_base));
    XTreeWidget_setCurrentItem(tw, 0);
    XQ_CHECK(!xqAiv_pressKeyAccept(&tw->m_base.m_base, XKey_Tab,
                                   XKeyboardModifier_NoModifier));
    XQ_EQ_I64(XTreeWidget_currentItem(tw), 0);

    /* 开启后：Tab **纵向前进**（below，列保留）——B24 对齐：QTreeWidget
     * 不覆写 moveCursor（qtreewidget.cpp 全文无 moveCursor）⇒ 走
     * QTreeView 的（qtreeview.cpp:2275-2281，MoveNext=below(vi) 列取
     * current.column()），不是行主序逐格。[B24 改断言依据] 同上方
     * XTreeView 段注。 */
    XAbstractItemView_setTabKeyNavigation(&tw->m_base.m_base, true);
    XTreeWidget_setCurrentItem_2(tw, 0, 0,
                                 XItemSelectionModelSelectionFlag_ClearAndSelect);
    XQ_CHECK(xqAiv_pressKeyAccept(&tw->m_base.m_base, XKey_Tab,
                                  XKeyboardModifier_NoModifier));
    XQ_EQ_I64(XTreeWidget_currentItem(tw), 1);
    XQ_EQ_I64(XTreeWidget_currentColumn(tw), 0);
    xqAiv_pressKey(&tw->m_base.m_base, XKey_Tab, XKeyboardModifier_NoModifier);
    XQ_EQ_I64(XTreeWidget_currentItem(tw), 2);
    XQ_EQ_I64(XTreeWidget_currentColumn(tw), 0);
    /* 末项 Tab：停住不回绕（below 越界返回自身，qtreeview_p.h:225-226）。 */
    xqAiv_pressKey(&tw->m_base.m_base, XKey_Tab, XKeyboardModifier_NoModifier);
    XQ_EQ_I64(XTreeWidget_currentItem(tw), 2);
    XQ_EQ_I64(XTreeWidget_currentColumn(tw), 0);
    /* Backtab 纵向后退（above）。 */
    xqAiv_pressKey(&tw->m_base.m_base, XKey_Backtab,
                   XKeyboardModifier_NoModifier);
    XQ_EQ_I64(XTreeWidget_currentItem(tw), 1);
    XQ_EQ_I64(XTreeWidget_currentColumn(tw), 0);

    /* ==================== XTableWidget ==================== */
    tabw = XTableWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, window, 0);
    XQ_REQUIRE(tabw != NULL);
    XTableWidget_setRowCount(tabw, 3);
    XTableWidget_setColumnCount(tabw, 2);
    XWidget_show((XWidget*)tabw);

    /* 缺省 true（[B23 2026-11-20] 对齐 Qt：QTableViewPrivate::init 置
     * tabKeyNavigation=true，qtableview.cpp:591；本机 Qt 6.8.0 offscreen
     * 探针 QTableWidget 缺省 1——XTableWidget 继承 XTableView 缺省，Qt
     * 同构）⇒ 构造后 Tab 即做逐格导航：事件被消费、当前格 (0,0)→(0,1)。 */
    XQ_CHECK(XAbstractItemView_tabKeyNavigation(&tabw->m_base.m_base));
    XTableWidget_setCurrentCell(tabw, 0, 0);
    XQ_CHECK(xqAiv_pressKeyAccept(&tabw->m_base.m_base, XKey_Tab,
                                  XKeyboardModifier_NoModifier));
    XQ_EQ_I64(XTableWidget_currentRow(tabw), 0);
    XQ_EQ_I64(XTableWidget_currentColumn(tabw), 1);

    /* 开启后：Tab 逐格前进（行主序），末格回绕首格。 */
    XAbstractItemView_setTabKeyNavigation(&tabw->m_base.m_base, true);
    XTableWidget_setCurrentCell(tabw, 0, 0);
    XQ_CHECK(xqAiv_pressKeyAccept(&tabw->m_base.m_base, XKey_Tab,
                                  XKeyboardModifier_NoModifier));
    XQ_EQ_I64(XTableWidget_currentRow(tabw), 0);
    XQ_EQ_I64(XTableWidget_currentColumn(tabw), 1);
    xqAiv_pressKey(&tabw->m_base.m_base, XKey_Tab, XKeyboardModifier_NoModifier);
    XQ_EQ_I64(XTableWidget_currentRow(tabw), 1);
    XQ_EQ_I64(XTableWidget_currentColumn(tabw), 0);
    xqAiv_pressKey(&tabw->m_base.m_base, XKey_Backtab,
                   XKeyboardModifier_NoModifier);
    XQ_EQ_I64(XTableWidget_currentRow(tabw), 0);
    XQ_EQ_I64(XTableWidget_currentColumn(tabw), 1);

    XClassDelete((XClass*)window);
}

/**
 * @brief XTableView（**不覆写** keyPressEvent ⇒ 继承基类）：Tab 项导航
 *        仍可达（B22 回归锁：派生视图接线不得把继承路径改坏）。
 * @details Qt 的 QTableView 构造置 tabKeyNavigation=**true**
 *          （qtableview.cpp:591）；[B23 2026-11-20] 已对齐——
 *          XTableView_init 显式置真（XTableWidget 经 init 链同缺省；
 *          本机 Qt 6.8.0 offscreen 探针：QTableView/QTableWidget 缺省 1、
 *          QTreeView/QTreeWidget/QListView 缺省 0=基类缺省）。本用例
 *          断言相应改判为「构造后缺省 true、Tab 即逐格导航」。
 */
XQ_TEST(XAbstractItemView, tabKeyNavigationReachableInTableView)
{
    XWidget* window = XWidget_create(NULL, 0);
    XTableView* tv;
    XAbstractItemModel* m;
    XQ_REQUIRE(window != NULL);
    tv = XTableView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, window, 0);
    m = XAbstractItemModel_create();
    XQ_REQUIRE(tv != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 3, 2);
    XAbstractItemView_setModel_base(&tv->m_base, m);
    XWidget_show(window);
    XWidget_show((XWidget*)tv);

    /* 缺省 true（[B23] 对齐 qtableview.cpp:591）：Tab 即逐格导航。 */
    XQ_CHECK(XAbstractItemView_tabKeyNavigation(&tv->m_base));
    XAbstractItemView_setCurrentIndex(&tv->m_base, 0, 0);
    xqAiv_pressKey(&tv->m_base, XKey_Tab, XKeyboardModifier_NoModifier);
    XQ_AIV_CURRENT(&tv->m_base, 0, 1);

    /* 开启后：Tab 逐格前进（继承基类路径，未被派生接线改坏）。 */
    XAbstractItemView_setTabKeyNavigation(&tv->m_base, true);
    XAbstractItemView_setCurrentIndex(&tv->m_base, 0, 0);
    XQ_CHECK(xqAiv_pressKeyAccept(&tv->m_base, XKey_Tab,
                                  XKeyboardModifier_NoModifier));
    XQ_AIV_CURRENT(&tv->m_base, 0, 1);
    xqAiv_pressKey(&tv->m_base, XKey_Tab, XKeyboardModifier_NoModifier);
    XQ_AIV_CURRENT(&tv->m_base, 1, 0);

    XClassDelete((XClass*)window);
    XClassDelete((XClass*)m);
}

/**
 * @brief 三派生视图的**既有键路径零回归**：树专属语义（XTreeView 的
 *        Left 收拢 / Plus 展开 / Minus 收拢、XTreeWidget 的 Left 收拢）
 *        与表格语义（XTableWidget 的 Return/Enter 激活、方向键移格）
 *        仍走各自路径，**未被基类接管**。
 * @details 判据设计：基类的 Left/Right 是**列**位移（moveCursor
 *          MoveLeft/MoveRight），树视图的 Left 是**行收拢**⇒ 用「当前列
 *          是否左移」区分两条路径；基类的 Return 只发视图级 activated，
 *          XTableWidget 的自有路径发 itemActivated/cellActivated ⇒ 用
 *          「itemActivated 是否发出」区分两条路径（XTableWidget 不把
 *          基类 activated 转成本控件信号，XTableWidget.c 全文无该接线）。
 */
XQ_TEST(XAbstractItemView, derivedViewsKeepOwnKeyPaths)
{
    XWidget* window = XWidget_create(NULL, 0);
    XTreeView* tv;
    XTreeWidget* tw;
    XTreeWidgetItem* top;
    XTreeWidgetItem* leaf;
    XTableWidget* tabw;
    XAbstractItemModel* m;
    XQ_REQUIRE(window != NULL);

    /* ==================== XTreeView：Left/Plus/Minus 树专属语义 ==================== */
    tv = XTreeView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, window, 0);
    m = XAbstractItemModel_create();
    XQ_REQUIRE(tv != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 3, 2);
    XAbstractItemView_setModel_base(&tv->m_base, m);
    XWidget_show(window);
    XWidget_show((XWidget*)tv);

    /* Left 落在**展开行**上 ⇒ 收拢（不是基类的列左移）。 */
    XAbstractItemView_setCurrentIndex(&tv->m_base, 0, 1);
    XTreeView_expand(tv, 0);
    XQ_CHECK(XTreeView_isExpanded(tv, 0));
    xqAiv_pressKey(&tv->m_base, XKey_Left, XKeyboardModifier_NoModifier);
    XQ_CHECK(!XTreeView_isExpanded(tv, 0));
    XQ_AIV_CURRENT(&tv->m_base, 0, 1); /* 列未被基类左移。 */

    /* Plus 展开 / Minus 收拢（树专属语义未被基类接管）。 */
    xqAiv_pressKey(&tv->m_base, XKey_Plus, XKeyboardModifier_NoModifier);
    XQ_CHECK(XTreeView_isExpanded(tv, 0));
    xqAiv_pressKey(&tv->m_base, XKey_Minus, XKeyboardModifier_NoModifier);
    XQ_CHECK(!XTreeView_isExpanded(tv, 0));

    XClassDelete((XClass*)m);

    /* ==================== XTreeWidget：Left 走自有「收拢」路径 ==================== */
    tw = XTreeWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, window, 0);
    XQ_REQUIRE(tw != NULL);
    XTreeWidget_setColumnCount(tw, 2);
    top = XTreeWidgetItem_create_2("r0", NULL);
    leaf = XTreeWidgetItem_create_2("c0", NULL);
    XQ_REQUIRE(top != NULL && leaf != NULL);
    /* 子条目：XTreeWidget 的 Left「收拢」路径要求当前条目**有子条目**
     * 且已展开（Left 分支的 item->childCount > 0 门禁）。 */
    XQ_CHECK(XTreeWidgetItem_addChild(top, leaf));
    XQ_CHECK(XTreeWidget_addTopLevelItem(tw, top));
    XWidget_show((XWidget*)tw);
    XTreeWidget_expandItem(tw, 0);
    g_aivTabCollapseHits = 0;
    XObject_connect((XObject*)tw, XSignal(XTreeWidget_itemCollapsed_signal),
                    (XObject*)tw, xqAiv_treeItemCollapsedSlot,
                    XConnectionType_Direct);
    XTreeWidget_setCurrentItem_2(tw, 0, 1,
                                 XItemSelectionModelSelectionFlag_ClearAndSelect);
    xqAiv_pressKey(&tw->m_base.m_base, XKey_Left, XKeyboardModifier_NoModifier);
    /* 自有路径：收拢当前展开行（发 itemCollapsed）；基类的 Left 只是
     * 列左移（不发 itemCollapsed）⇒ 用信号区分两条路径。 */
    XQ_EQ_I64(g_aivTabCollapseHits, 1);
    XQ_EQ_I64(XTreeWidget_currentItem(tw), 0);

    /* ==================== XTableWidget：Return/Enter 走自有激活路径 ==================== */
    tabw = XTableWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, window, 0);
    XQ_REQUIRE(tabw != NULL);
    XTableWidget_setRowCount(tabw, 2);
    XTableWidget_setColumnCount(tabw, 2);
    XWidget_show((XWidget*)tabw);
    XTableWidget_setCurrentCell(tabw, 0, 0);
    g_aivTabActHits = 0;
    XObject_connect((XObject*)tabw,
                    XSignal(XTableWidget_itemActivated_signal),
                    (XObject*)tabw, xqAiv_tableItemActivatedSlot,
                    XConnectionType_Direct);
    xqAiv_pressKey(&tabw->m_base.m_base, XKey_Return,
                   XKeyboardModifier_NoModifier);
    XQ_EQ_I64(g_aivTabActHits, 1); /* 自有路径发 itemActivated（非基类）。 */

    /* 方向键仍移动当前格（自有路径）。 */
    XTableWidget_setCurrentCell(tabw, 0, 0);
    xqAiv_pressKey(&tabw->m_base.m_base, XKey_Down, XKeyboardModifier_NoModifier);
    XQ_EQ_I64(XTableWidget_currentRow(tabw), 1);
    XQ_EQ_I64(XTableWidget_currentColumn(tabw), 0);

    /* ============ [UAF 根修 2026-12-02] connect/disconnect 令牌不误发射 move 信号 ============
     * 根因：`XAbstractItemModel_*_signal` 是**双用途**函数——self 非空时
     * 真发射信号、self==NULL 时仅返回令牌。connect/disconnect 的令牌实参
     * 若写成 `(size_t)XAbstractItemModel_rowsMoved_signal(realModel, ...)`，
     * 取令牌的同时就**真发射**一次；断链时模型可能已析构 ⇒ ASan
     * heap-use-after-free（xaim_emitMoved 解引用已释放模型）。正确写法
     * 一律 `XSignal(XAbstractItemModel_*_signal)`（宏以 NULL 调用只取令牌，
     * 与 XListView.c:2985-3030 同款）。
     * 观察：把计数槽挂在模型 move 族四信号上，setModel **建链**（mp）、
     * **断链**（换挂 mp2 时断开 mp）与析构前后计数必须恒 0；改前建链/断链
     * 都以真实 model 调信号函数 ⇒ 计数 > 0（先红），根修后恒 0（后绿）。 */
    {
        XTreeView* mv = XTreeView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                            window, 0);
        XTableView* mtv = XTableView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                               window, 0);
        XAbstractItemModel* mp = XAbstractItemModel_create();
        XAbstractItemModel* mp2 = XAbstractItemModel_create();
        XQ_REQUIRE(mv != NULL && mtv != NULL && mp != NULL && mp2 != NULL);
        XAbstractItemModel_setDimension(mp, 2, 2);
        XAbstractItemModel_setDimension(mp2, 2, 2);
        g_aivMoveEmitHits = 0;
        /* 计数槽 receiver 用模型自身（连接表生命周期与信号同源）。 */
        XObject_connect((XObject*)mp,
                        XSignal(XAbstractItemModel_rowsAboutToBeMoved_signal),
                        (XObject*)mp, xqAiv_moveEmitSlot,
                        XConnectionType_Direct);
        XObject_connect((XObject*)mp,
                        XSignal(XAbstractItemModel_rowsMoved_signal),
                        (XObject*)mp, xqAiv_moveEmitSlot,
                        XConnectionType_Direct);
        XObject_connect((XObject*)mp,
                        XSignal(XAbstractItemModel_columnsAboutToBeMoved_signal),
                        (XObject*)mp, xqAiv_moveEmitSlot,
                        XConnectionType_Direct);
        XObject_connect((XObject*)mp,
                        XSignal(XAbstractItemModel_columnsMoved_signal),
                        (XObject*)mp, xqAiv_moveEmitSlot,
                        XConnectionType_Direct);

        /* ① 建链：setModel(mp) 只接线，不得发射（改前 = 红）。 */
        XAbstractItemView_setModel_base(&mv->m_base, mp);
        XAbstractItemView_setModel_base(&mtv->m_base, mp);
        XQ_EQ_I64(g_aivMoveEmitHits, 0);

        /* ② 断链：换挂 mp2 时断开 mp 全部连接，不得发射（改前 = 红）。 */
        g_aivMoveEmitHits = 0;
        XObject_connect((XObject*)mp2,
                        XSignal(XAbstractItemModel_rowsAboutToBeMoved_signal),
                        (XObject*)mp2, xqAiv_moveEmitSlot,
                        XConnectionType_Direct);
        XObject_connect((XObject*)mp2,
                        XSignal(XAbstractItemModel_rowsMoved_signal),
                        (XObject*)mp2, xqAiv_moveEmitSlot,
                        XConnectionType_Direct);
        XObject_connect((XObject*)mp2,
                        XSignal(XAbstractItemModel_columnsAboutToBeMoved_signal),
                        (XObject*)mp2, xqAiv_moveEmitSlot,
                        XConnectionType_Direct);
        XObject_connect((XObject*)mp2,
                        XSignal(XAbstractItemModel_columnsMoved_signal),
                        (XObject*)mp2, xqAiv_moveEmitSlot,
                        XConnectionType_Direct);
        XAbstractItemView_setModel_base(&mv->m_base, mp2);
        XAbstractItemView_setModel_base(&mtv->m_base, mp2);
        XQ_EQ_I64(g_aivMoveEmitHits, 0);

        /* ③ 析构：视图析构时选择模型断开已换挂的 mp2、模型析构前后均不得
         *    发射；改前断链还会解引用已删模型 ⇒ ASan UAF。 */
        g_aivMoveEmitHits = 0;
        XClassDelete((XClass*)mp);
        XClassDelete((XClass*)mv);
        XClassDelete((XClass*)mtv);
        XClassDelete((XClass*)mp2);
        XQ_EQ_I64(g_aivMoveEmitHits, 0);
    }

    XClassDelete((XClass*)window);
}

/**
 * @brief **基类 Return/Enter 只激活不开编辑器 + 未处理键沿父链上抛**（B23）。
 * @details 真值依据（Qt 6.8.3 源码 + 本机 Qt 6.8.0 offscreen 探针，探针
 *          于 2026-11-20 实跑）：
 *          - **Return/Enter 非 macOS 分支不调 edit()**（qabstractitemview.cpp
 *            :2544-2554）：`if (state() != EditingState || hasFocus()) {
 *            if (currentIndex().isValid()) emit activated(currentIndex());
 *            event->ignore(); }`——Qt 原文注释「### we can't open the editor
 *            on enter, because some widgets will forward the enter event
 *            back to the viewport, starting an endless loop」；EditKeyPressed
 *            触发位的键盘入口只有 F2（:2540-2542）。探针 RET1/ENT：
 *            `activated=1 state=0 accepted=0`（只发 activated、编辑器未开、
 *            事件未接受）。X 旧实现「先 edit(EditKeyPressed) 拦截」与 Qt
 *            相反，本批改判（任务书 B23 ①）。
 *          - **条件假分支（编辑器已开且视图无焦）什么都不做**：探针
 *            EDITING-RET `activated=0 accepted=1 state=3`——事件保持缺省
 *            接受态，防「编辑器把 Enter 转发回视口」的无限回环。
 *          - **未处理键显式 ignore**（函数尾/ignored-keys 段）：
 *            Escape/Shift/Control/Delete/Backspace（:2502-2507）、F2 开启
 *            失败（:2541-2542）、带修饰不可打印键（:2573-2574）——探针
 *            `ESC accepted=0`、`DEL accepted=0`。X 旧实现函数尾直接收
 *            函数 ⇒ 未处理键保持「已接受」被视图吞掉，父链传播无从发起
 *            （与 Qt 相反），本批补 `XEvent_ignore` 收口（任务书 B23 ②）。
 *          - **端到端 Tab（nav=false ⇒ 焦点交下一控件）**：探针 probe2
 *            `tabNav=0 → afterTab focusOnOther=1`。机制注：Qt 经
 *            QWidget::event 的 pre-keyPress 虚 focusNextPrevChild
 *            （qwidget.cpp:8995-9002）+ QAbstractItemView::focusNextPrevChild
 *            覆写回落（qabstractitemview.cpp:1659-1669）；X 经 XWidget::event
 *            的「keyPress 未接受才遍历」闸（XWidget.c:6220-6237）——
 *            派发顺序不同、观测行为同形（焦点离开视图）。
 *          - **XListWidget 走基类 Return 的连带**：activated 照发、
 *            itemActivated 照发（XListWidget.c:996-1005 在基类回落后补发），
 *            事件随基类 ignore 上抛——Qt 的 QListWidget/QTreeWidget 同款
 *            （connect activated→itemActivated、事件不 accept）。
 *          - **QTableView 缺省 tabKeyNavigation=true**（qtableview.cpp:591，
 *            探针 tabNav=1）：归「QTableView 缺省」域，本域不动缺省值，
 *            nav=true 路径以 ⑦ 段零回归锁兜底。
 */
XQ_TEST(XAbstractItemView, returnActivatesNotEditsAndUnhandledKeysPropagate)
{
    XWidget* window = XWidget_create(NULL, 0);
    XAbstractItemView* v;
    XAbstractItemModel* m;
    XWidget* other;
    int beforeHits;
    XQ_REQUIRE(window != NULL);
    v = XAbstractItemView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, window, 0);
    m = XAbstractItemModel_create();
    /* 文档序在视图之后的第二个可聚焦控件（端到端 Tab 的下一站）。 */
    other = XWidget_create(window, 0);
    XQ_REQUIRE(v != NULL && m != NULL && other != NULL);
    XWidget_setFocusPolicy(other, XWidgetFocusPolicy_StrongFocus);
    XAbstractItemModel_setDimension(m, 2, 2);
    XAbstractItemView_setModel_base(v, m);
    XWidget_show(window);
    XWidget_show((XWidget*)v);
    /* 可编辑总闸 + EditKeyPressed 触发位（旧实现会在此组合下把 Return
     * 先拿去开编辑器；Qt 只让 F2 干这件事）。 */
    XAbstractItemView_setItemsEditable(v, true);
    XAbstractItemView_setEditTriggers(
        v, XAbstractItemViewEditTrigger_EditKeyPressed);
    XObject_connect((XObject*)v, XSignal(XAbstractItemView_activated_signal),
                    (XObject*)v, xqAiv_activatedSlot,
                    XConnectionType_Direct);

    /* ---- ① Return/Enter：只发 activated、编辑器未开、事件未接受 ---- */
    XAbstractItemView_setCurrentIndex(v, 0, 0);
    XWidget_setFocus((XWidget*)v);
    g_aivActivatedHits = 0;
    g_aivActivatedRow = -9;
    g_aivActivatedCol = -9;
    XQ_CHECK(!xqAiv_pressKeyAccept(v, XKey_Return,
                                   XKeyboardModifier_NoModifier));
    XQ_EQ_I64(g_aivActivatedHits, 1);
    XQ_EQ_I64(g_aivActivatedRow, 0);
    XQ_EQ_I64(g_aivActivatedCol, 0);
    XQ_CHECK(!XAbstractItemView_isEditing(v)); /* 编辑器未开（Qt state=0）。 */
    /* Enter 同口径（Qt 同一 case，qabstractitemview.cpp:2544-2545）。 */
    XQ_CHECK(!xqAiv_pressKeyAccept(v, XKey_Enter,
                                   XKeyboardModifier_NoModifier));
    XQ_EQ_I64(g_aivActivatedHits, 2);
    XQ_CHECK(!XAbstractItemView_isEditing(v));

    /* ---- ② 无当前项：不发 activated、仍 ignore（Qt :2550-2552 ——
     *      activated 只在 isValid 时发，ignore 无条件） ---- */
    XAbstractItemView_reset(v); /* 当前项复位 -1（reset 语义）。 */
    XQ_CHECK(!XAbstractItemView_currentIndex(v, NULL, NULL));
    beforeHits = g_aivActivatedHits;
    XQ_CHECK(!xqAiv_pressKeyAccept(v, XKey_Return,
                                   XKeyboardModifier_NoModifier));
    XQ_EQ_I64(g_aivActivatedHits, beforeHits);

    /* ---- ③ 编辑器已开且视图无焦：不发 activated、事件保持缺省接受
     *      （Qt :2549 条件假分支 = 防回环位；探针 EDITING-RET
     *      activated=0 accepted=1 state=3） ---- */
    XAbstractItemView_setCurrentIndex(v, 0, 0);
    XQ_CHECK(XAbstractItemView_edit(v, 0, 0)); /* 程序化编辑（K-51：不受触发位拦截）。 */
    XQ_CHECK(XAbstractItemView_isEditing(v));
    XQ_CHECK(xqAiv_pressKeyAccept(v, XKey_Return,
                                  XKeyboardModifier_NoModifier));
    XQ_EQ_I64(g_aivActivatedHits, beforeHits); /* 不发激活。 */
    XAbstractItemView_reset(v); /* 收敛编辑器。 */
    XQ_CHECK(!XAbstractItemView_isEditing(v));

    /* ---- ④ 未处理键沿父链上抛（事件未接受，Qt :2502-2507） ---- */
    XQ_CHECK(!xqAiv_pressKeyAccept(v, XKey_Escape, XKeyboardModifier_NoModifier));
    XQ_CHECK(!xqAiv_pressKeyAccept(v, XKey_Delete, XKeyboardModifier_NoModifier));
    XQ_CHECK(!xqAiv_pressKeyAccept(v, XKey_Backspace,
                                   XKeyboardModifier_NoModifier));
    XQ_CHECK(!xqAiv_pressKeyAccept(v, XKey_Shift, XKeyboardModifier_NoModifier));
    /* F2 开启失败（总闸关）⇒ ignore（Qt :2541-2542）。 */
    XAbstractItemView_setItemsEditable(v, false);
    XQ_CHECK(!xqAiv_pressKeyAccept(v, XKey_F2, XKeyboardModifier_NoModifier));
    XQ_CHECK(!XAbstractItemView_isEditing(v));
    /* F2 开启成功 ⇒ accept + 编辑器开（探针 F2 editing=1 accepted=1，
     * qabstractitemview.cpp:2540-2542——F2 才是 EditKeyPressed 的键盘入口）。
     * ②③ 段尾的 reset 把当前项清成 -1，这里显式恢复（F2 与 Return 同样
     * 以「当前项有效」为门禁）。 */
    XAbstractItemView_setItemsEditable(v, true);
    XAbstractItemView_setCurrentIndex(v, 0, 0);
    XQ_CHECK(xqAiv_pressKeyAccept(v, XKey_F2, XKeyboardModifier_NoModifier));
    XQ_CHECK(XAbstractItemView_isEditing(v));
    XAbstractItemView_reset(v);

    /* ---- ⑤ 方向键 / keyboardSearch 零回归：仍消费 ---- */
    XAbstractItemView_setCurrentIndex(v, 0, 0);
    XQ_CHECK(xqAiv_pressKeyAccept(v, XKey_Down, XKeyboardModifier_NoModifier));
    XQ_AIV_CURRENT(v, 1, 0);
    XQ_CHECK(xqAiv_pressKeyAccept(v, (int)'a', XKeyboardModifier_NoModifier));

    /* ---- ⑥ 端到端 Tab（真实事件路径）：nav=false ⇒ 焦点交下一控件
     *      （探针 probe2 focusOnOther=1；Qt qwidget.cpp:8995-9002 +
     *      qabstractitemview.cpp:1659-1669，X 同形于 XWidget.c:6220 闸）---- */
    XAbstractItemView_setTabKeyNavigation(v, false);
    XAbstractItemView_setCurrentIndex(v, 0, 0);
    XWidget_setFocus((XWidget*)v);
    XQ_CHECK(XWidget_focusWidget(window) == (XWidget*)v);
    {
        XKeyEvent tab;
        XKeyEvent_init(&tab, XEVENT_TYPE_KEY_PRESS, XKey_Tab,
                       XKeyboardModifier_NoModifier);
        (void)XCoreApplication_sendEvent((XObject*)v, (XEvent*)&tab);
        XQ_CHECK(XWidget_focusWidget(window) == other);
    }

    /* ---- ⑦ nav=true 逐格导航零回归（B21 口径）：事件接受、焦点留视图 ---- */
    XWidget_setFocus((XWidget*)v);
    XAbstractItemView_setTabKeyNavigation(v, true);
    XAbstractItemView_setCurrentIndex(v, 0, 0);
    XQ_CHECK(xqAiv_pressKeyAccept(v, XKey_Tab, XKeyboardModifier_NoModifier));
    XQ_AIV_CURRENT(v, 0, 1);
    XQ_CHECK(XWidget_focusWidget(window) == (XWidget*)v);

    XClassDelete((XClass*)window);
    XClassDelete((XClass*)m); /* 模型为借用（setModel 不接管），测试自删。 */
}

/**
 * @brief **基类 Ctrl+A 全选（QKeySequence::SelectAll 标准键分支）**（B24）。
 * @details 真值依据（Qt 6.8.3 源码 + 本机 Qt 6.8.0 offscreen 探针，
 *          探针于 2026-11-20 实跑，QTableView 3×2 预选 (1,0)）：
 *          - **default 分支标准键判定**（qabstractitemview.cpp:2555-2561）：
 *            `if (event == QKeySequence::SelectAll && selectionMode() !=
 *            NoSelection) { selectAll(); break; }`——门是 NoSelection，
 *            命中即 selectAll 并 break（不触碰接受态 ⇒ 键被消费不上抛）；
 *          - **匹配口径**（QKeyEvent::matches，qevent.cpp）：searchkey =
 *            `(modifiers|key) & ~(KeypadModifier|GroupSwitchModifier)` 与
 *            keyBindings(SelectAll) 逐项**精确**比较；绑定事实源
 *            qplatformtheme.cpp:248 `{QKeySequence::SelectAll, 1,
 *            Qt::CTRL|Qt::Key_A, KB_All}`，KB_All=0xffff ⇒ **全平台唯一
 *            绑定 Ctrl+A**（文档表 qkeysequence.cpp:251 Windows/X11/
 *            macOS 四列均为 Ctrl+A，**无 mac Cmd+A 平台差异**）；
 *          - **selectAll 本体按模式分支**（qabstractitemview.cpp:1199-1217）：
 *            Multi/Extended → ClearAndSelect 全选；Single → **空操作**
 *            （:1214-1215 `case SingleSelection: break;`）；NoSelection/
 *            Contiguous → selectionCommand(index(0,0))；
 *          - 探针逐组（accepted / selectedIndexes().count()）：
 *            SINGLE ctrl+a = 1/1（保持 (1,0)）；EXT ctrl+a = 1/6；
 *            MULTI ctrl+a = 1/6；CONTIG ctrl+a = 1/6；NOSEL ctrl+a =
 *            0/1（选区不变且**上抛**）；EXT ctrl+shift+a = 0/1（精确
 *            比较 ⇒ 附加 Shift 不匹配）；EXT ctrl+a+keypad = 1/6
 *            （Keypad 被剥 ⇒ 仍匹配）；EXT ctrl+b = 0/1（其它 Ctrl+
 *            字母不选且上抛）；EXTRO plain a = 1/1（只读模型
 *            keyboardSearch+accept——缺省可编辑模型下 plain a 走
 *            AnyKeyPressed 编辑路径 accepted=0，与本域无关）。
 *          X 侧键码同值：XKey_A=0x41（XEvent.h:200）= Qt::Key_A；平台
 *          字母大写归一（XPlatformNativeWindow_posix.c:4441「问题 #32」
 *          ，Android 同款）⇒ Ctrl+a 实键递 XKey_A，与 Qt::Key_A 同口径。
 */
XQ_TEST(XAbstractItemView, ctrlASelectAllPerQtProbe)
{
    XWidget* window = XWidget_create(NULL, 0);
    XAbstractItemView* v;
    XAbstractItemModel* m;
    XItemSelectionModel* sm;
    XQ_REQUIRE(window != NULL);
    v = XAbstractItemView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, window, 0);
    m = XAbstractItemModel_create();
    XQ_REQUIRE(v != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 3, 2);
    XAbstractItemView_setModel_base(v, m);
    XWidget_show(window);
    XWidget_show((XWidget*)v);
    sm = XAbstractItemView_selectionModel(v);
    XQ_REQUIRE(sm != NULL);

    /* ---- ① ExtendedSelection：Ctrl+A 全选 6 格（探针 EXT=1/6）---- */
    XAbstractItemView_setSelectionMode(
        v, XAbstractItemViewSelectionMode_ExtendedSelection);
    XAbstractItemView_setCurrentIndex(v, 1, 0); /* 初始单选 (1,0)。 */
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 1, 0));
    XQ_CHECK(!XItemSelectionModel_isSelected(sm, 0, 0));
    XQ_CHECK(xqAiv_pressKeyAccept(v, XKey_A,
                                  XKeyboardModifier_ControlModifier));
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 0, 0));
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 0, 1));
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 1, 0));
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 1, 1));
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 2, 0));
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 2, 1));

    /* ---- ② MultiSelection：Ctrl+A 全选（探针 MULTI=1/6）。初始态
     *      用 selectSelection 直接造（setCurrentIndex 在 Multi 下是
     *      Toggle 语义，非探针的 ClearAndSelect 单点）---- */
    XAbstractItemView_setSelectionMode(
        v, XAbstractItemViewSelectionMode_MultiSelection);
    XItemSelectionModel_clearSelection(sm);
    XItemSelectionModel_selectSelection(
        sm, 1, 0, 1, 0, XItemSelectionModelSelectionFlag_ClearAndSelect);
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 1, 0));
    XQ_CHECK(!XItemSelectionModel_isSelected(sm, 0, 1));
    XQ_CHECK(xqAiv_pressKeyAccept(v, XKey_A,
                                  XKeyboardModifier_ControlModifier));
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 0, 0));
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 2, 1));

    /* ---- ③ ContiguousSelection：Ctrl+A 全选（探针 CONTIG=1/6；Qt 走
     *      selectionCommand(index(0,0)) ⇒ ClearAndSelect 全选）---- */
    XAbstractItemView_setSelectionMode(
        v, XAbstractItemViewSelectionMode_ContiguousSelection);
    XItemSelectionModel_clearSelection(sm);
    XAbstractItemView_setCurrentIndex(v, 1, 0);
    XQ_CHECK(xqAiv_pressKeyAccept(v, XKey_A,
                                  XKeyboardModifier_ControlModifier));
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 0, 0));
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 0, 1));
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 2, 1));

    /* ---- ④ SingleSelection：键被消费但 selectAll 空操作 ⇒ 选区保持
     *      单点（探针 SINGLE=1/1 keep(1,0)=1 keep(0,1)=0；Qt
     *      :1214-1215 `case SingleSelection: break;`——**不选当前项**，
     *      任务书「Single 只选当前项？」的猜想被 Qt 原文+探针否定）---- */
    XAbstractItemView_setSelectionMode(
        v, XAbstractItemViewSelectionMode_SingleSelection);
    XItemSelectionModel_clearSelection(sm);
    XAbstractItemView_setCurrentIndex(v, 1, 0);
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 1, 0));
    XQ_CHECK(!XItemSelectionModel_isSelected(sm, 0, 1));
    XQ_CHECK(xqAiv_pressKeyAccept(v, XKey_A,
                                  XKeyboardModifier_ControlModifier));
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 1, 0));
    XQ_CHECK(!XItemSelectionModel_isSelected(sm, 0, 0));
    XQ_CHECK(!XItemSelectionModel_isSelected(sm, 2, 1));

    /* ---- ⑤ NoSelection：门拦住 ⇒ 不选、事件上抛、选区保持（探针
     *      NOSEL=0/1；初始选区用 selectSelection 直接造——NoSelection
     *      下 setCurrentIndex 不产生选择）---- */
    XAbstractItemView_setSelectionMode(
        v, XAbstractItemViewSelectionMode_NoSelection);
    XItemSelectionModel_clearSelection(sm);
    XItemSelectionModel_selectSelection(
        sm, 1, 0, 1, 0, XItemSelectionModelSelectionFlag_ClearAndSelect);
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 1, 0));
    XQ_CHECK(!xqAiv_pressKeyAccept(v, XKey_A,
                                   XKeyboardModifier_ControlModifier));
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 1, 0));
    XQ_CHECK(!XItemSelectionModel_isSelected(sm, 0, 0));
    XQ_CHECK(!XItemSelectionModel_isSelected(sm, 2, 1));

    /* ---- ⑥ 匹配口径（回 EXT 模式；探针同款三组）----
     *      a) Ctrl+Shift+A：Qt matches 精确比较 ⇒ 附加 Shift 不匹配 →
     *         上抛、选区不变（探针 EXT ctrl+shift+a=0/1）；
     *      b) Ctrl+B：其它 Ctrl+字母不选且上抛（探针 EXT ctrl+b=0/1）；
     *      c) Ctrl+A+Keypad：Keypad 被剥 ⇒ 仍匹配、全选（探针=1/6）。 */
    XAbstractItemView_setSelectionMode(
        v, XAbstractItemViewSelectionMode_ExtendedSelection);
    XItemSelectionModel_clearSelection(sm);
    XAbstractItemView_setCurrentIndex(v, 1, 0);
    XQ_CHECK(!xqAiv_pressKeyAccept(
        v, XKey_A, XKeyboardModifier_ControlModifier |
                       XKeyboardModifier_ShiftModifier));
    XQ_CHECK(!XItemSelectionModel_isSelected(sm, 0, 0));
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 1, 0));
    XQ_CHECK(!xqAiv_pressKeyAccept(v, XKey_B,
                                    XKeyboardModifier_ControlModifier));
    XQ_CHECK(!XItemSelectionModel_isSelected(sm, 0, 0));
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 1, 0));
    XQ_CHECK(xqAiv_pressKeyAccept(
        v, XKey_A, XKeyboardModifier_ControlModifier |
                       XKeyboardModifier_KeypadModifier));
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 0, 0));
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 2, 1));

    /* ---- ⑦ 无 Ctrl 的 a：keyboardSearch 既有路径零回归（Qt 只读
     *      模型探针 EXTRO plain a accepted=1；B23 ⑤ 段同款断言），
     *      不改选择集合 ---- */
    XItemSelectionModel_clearSelection(sm);
    XAbstractItemView_setCurrentIndex(v, 1, 0);
    XQ_CHECK(xqAiv_pressKeyAccept(v, (int)'a', XKeyboardModifier_NoModifier));
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 1, 0));
    XQ_CHECK(!XItemSelectionModel_isSelected(sm, 0, 0));

    XClassDelete((XClass*)window);
    XClassDelete((XClass*)m); /* 模型为借用（setModel 不接管），测试自删。 */
}

/**
 * @brief MultiSelection 键盘语义端到端（B24 multi-nav）。
 * @details 真值依据（Qt 6.8.3 源码 + 本机 Qt 6.8.0 offscreen 探针，
 *          2026-11-20 实跑 probe1/probe2/probe3；QListView/QTableView
 *          setSelectionMode(MultiSelection)+setTabKeyNavigation(false)，
 *          QTest 真键；程序化预选经 selectionModel select/Toggle）：
 *          - **方向键移动当前项、选择集合不动、事件接受**：
 *            multiSelectionCommand 对非 Space/Select 键回落 NoUpdate
 *            （qabstractitemview.cpp:4183-4228，NoUpdate 回落在 :4224），
 *            但 keyPressEvent 放行门 `command != NoUpdate ||
 *            styleHint(SH_ItemView_MovementWithoutUpdatingSelection)`
 *            （:2453-2455）在缺省样式下因 QCommonStyle 返 true 而放行
 *            （qcommonstyle.cpp:5317-5318）⇒ setCurrentIndex(newCurrent,
 *            NoUpdate) + accept（:2457-2472，accept 在 :2472）。
 *            探针 probe2 A2：Down ⇒ cur (2,0)→(3,0)、sel=[(1,0),(2,0)]
 *            不变。**任务书预判「Qt 整键忽略、current 不动」与探针相反**
 *            ——B21 登记的「X 偏离 Qt」实为误读，本批按探针真值登记订正
 *            （X 行为本就与 Qt 一致，只订正注释与登记）。
 *          - **Shift+方向键 = 只移当前项不扩选**：multiSelectionCommand
 *            不读修饰键 ⇒ Shift+Down 同 Down（探针 probe1 MS-shift-down：
 *            cur (2,0)→(3,0)、sel [(1,1)] 不变）。X 旧实现 Shift+方向键
 *            误入共享扩选分支（xaiv_selectRect 锚点扩选）＝真实偏差，
 *            本批落码（MultiSelection 分支前提到 ctrl/shift 分派之前）。
 *          - **Ctrl+方向键同无修饰**（探针 probe3 P1：cur (1,0)→(2,0)、
 *            sel 不变、accepted=1；multiSelectionCommand 同样不看 Ctrl）。
 *          - **边界整键忽略**：moveCursor 到界回落当前项自身 ⇒ Qt
 *            `newCurrent != oldCurrent` 门失败（:2450）⇒ ignored-keys 段
 *            ignore（:2477-2508，ignore 在 :2507）。探针：底行 Down
 *            accepted=0（probe2 A11/A12）、列左边界 Left accepted=0
 *            （probe3 P4）。
 *          - **Space 切换当前项选中**：keyPressEvent 的 Space/Select 分支
 *            （:2509-2530，被引代码块 :2511-2518）编辑优先、未编辑才
 *            select(currentIndex(), selectionCommand) ⇒ MultiSelection =
 *            Toggle（multiSelectionCommand 的 KeyPress Space 分支
 *            :4190-4193）+
 *            keyboardSearch + accept。探针 probe2 A5/A6：Space 连按 ⇒
 *            (3,0) 选中态翻转 on→off、cur 不动、accepted=1；AnyKeyPressed
 *            触发位+可编辑条目（QTableView 缺省含 AnyKeyPressed，
 *            qtableview.cpp:579）Space ⇒ 开编辑器 state=3、选择不动
 *            （probe2 B1）＝编辑门先行；无当前项 ⇒ select(invalid,Toggle)
 *            无事发生、事件照收（probe3 P6-P8）。Qt 还有 Key_Select 走
 *            同一分支，但 X 键表无 Key_Select（Qt 0x01000007 槽位在
 *            XEvent.h:269 是 XKey_Delete）⇒ 平台不可达不落码。
 *          - **其它模式零回归**：Extended/Single 方向键 ClearAndSelect
 *            跟随（探针 ES-down/SS-down：cur 移、选区跟随新当前项）、
 *            NoSelection 纯移当前（探针 NS-down）；Extended 的
 *            Shift+方向键扩选仍走共享分支（Qt extendedSelectionCommand
 *            的 ShiftModifier → SelectCurrent，qabstractitemview.cpp
 *            :4326-4327）。
 * @note    各模式分段前显式 clearSelection 并用 setCurrentIndex_2(NoUpdate)
 *          摆当前项：X 的单参 setCurrentIndex 在 MultiSelection 也是
 *          Toggle（xaiv_selectionCommand 尾段 Toggle，与 Qt one-arg
 *          selectionCommand(index,null)=Toggle 同构，apitest views 2c 与
 *          探针 probe2 A0/A1 双证）——不清不摆则上段状态带进下段。
 */
XQ_TEST(XAbstractItemView, multiSelectionNavMovesCurrentAndSpaceToggles)
{
    XWidget* window = XWidget_create(NULL, 0);
    XAbstractItemView* v;
    XAbstractItemModel* m;
    XItemSelectionModel* sm;
    XQ_REQUIRE(window != NULL);
    v = XAbstractItemView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, window, 0);
    m = XAbstractItemModel_create();
    XQ_REQUIRE(v != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 3, 2);
    XAbstractItemView_setModel_base(v, m);
    XWidget_show(window);
    XWidget_show((XWidget*)v);
    sm = XAbstractItemView_selectionModel(v);
    XQ_REQUIRE(sm != NULL);
    XAbstractItemView_setTabKeyNavigation(v, false); /* 对齐探针口径。 */
    XAbstractItemView_setSelectionMode(
        v, XAbstractItemViewSelectionMode_MultiSelection);

    /* ---- ① 无修饰 Down：移动当前项、选区不动、事件接受 ----
     *      （Qt 探针 probe2 A2；任务书「current 不动」预判相反，见头注） */
    XItemSelectionModel_select(sm, 0, 0,
                               XItemSelectionModelSelectionFlag_Select);
    XItemSelectionModel_select(sm, 1, 1,
                               XItemSelectionModelSelectionFlag_Toggle);
    XAbstractItemView_setCurrentIndex_2(
        v, 1, 0, XItemSelectionModelSelectionFlag_NoUpdate);
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 0, 0));
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 1, 1));
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 2);
    XQ_CHECK(xqAiv_pressKeyAccept(v, XKey_Down, XKeyboardModifier_NoModifier));
    XQ_AIV_CURRENT(v, 2, 0);
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 0, 0));
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 1, 1));
    XQ_CHECK(!XItemSelectionModel_isSelected(sm, 2, 0));
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 2);

    /* ---- ② 边界整键忽略：底行 Down / 首列 Left ⇒ 不移、选区不动、
     *      事件 ignore 上抛（Qt :2450 门 + :2477-2508 段；探针 probe2 A11/A12、
     *      probe3 P4 accepted=0） ---- */
    XQ_CHECK(!xqAiv_pressKeyAccept(v, XKey_Down, XKeyboardModifier_NoModifier));
    XQ_AIV_CURRENT(v, 2, 0);
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 2);
    XAbstractItemView_setCurrentIndex_2(
        v, 1, 0, XItemSelectionModelSelectionFlag_NoUpdate);
    XQ_CHECK(!xqAiv_pressKeyAccept(v, XKey_Left, XKeyboardModifier_NoModifier));
    XQ_AIV_CURRENT(v, 1, 0);
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 2);

    /* ---- ③ Shift+Down：只移当前项**不扩选**（Qt 探针 MS-shift-down；
     *      X 旧实现误入扩选分支＝已订正的真实偏差） ---- */
    XQ_CHECK(xqAiv_pressKeyAccept(v, XKey_Down,
                                  XKeyboardModifier_ShiftModifier));
    XQ_AIV_CURRENT(v, 2, 0);
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 0, 0));
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 1, 1));
    XQ_CHECK(!XItemSelectionModel_isSelected(sm, 2, 0));
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 2);

    /* ---- ④ Ctrl+Down：同无修饰（Qt 探针 P1） ---- */
    XAbstractItemView_setCurrentIndex_2(
        v, 0, 0, XItemSelectionModelSelectionFlag_NoUpdate);
    XQ_CHECK(xqAiv_pressKeyAccept(v, XKey_Down,
                                  XKeyboardModifier_ControlModifier));
    XQ_AIV_CURRENT(v, 1, 0);
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 2);
    XQ_CHECK(!XItemSelectionModel_isSelected(sm, 1, 0));

    /* ---- ⑤ Space 切换当前项选中：cur 不动、Toggle、事件接受
     *      （Qt :2509-2530 + multiSelectionCommand Toggle :4190-4193；
     *      探针 probe2 A5/A6 on→off 连按） ---- */
    XQ_CHECK(!XItemSelectionModel_isSelected(sm, 1, 0));
    XQ_CHECK(xqAiv_pressKeyAccept(v, XKey_Space, XKeyboardModifier_NoModifier));
    XQ_AIV_CURRENT(v, 1, 0); /* Space 不移动当前项（探针 cur 不动）。 */
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 1, 0));
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 3);
    XQ_CHECK(xqAiv_pressKeyAccept(v, XKey_Space, XKeyboardModifier_NoModifier));
    XQ_AIV_CURRENT(v, 1, 0);
    XQ_CHECK(!XItemSelectionModel_isSelected(sm, 1, 0));
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 2);

    /* ---- ⑥ 编辑门先行：AnyKeyPressed 触发位+可编辑 ⇒ Space 开编辑器
     *      不切换选中（Qt 探针 probe2 B1：state=3、选择不动；
     *      QTableView 缺省触发位含 AnyKeyPressed，qtableview.cpp:579）
     *      ——编辑成功路径提前 return，不进键盘搜索。 ---- */
    XAbstractItemView_setItemsEditable(v, true);
    XAbstractItemView_setEditTriggers(
        v, XAbstractItemViewEditTrigger_DoubleClicked |
               XAbstractItemViewEditTrigger_EditKeyPressed |
               XAbstractItemViewEditTrigger_AnyKeyPressed);
    XQ_CHECK(xqAiv_pressKeyAccept(v, XKey_Space, XKeyboardModifier_NoModifier));
    XQ_CHECK(XAbstractItemView_isEditing(v));
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 2);
    XQ_CHECK(!XItemSelectionModel_isSelected(sm, 1, 0));
    XAbstractItemView_setItemsEditable(v, false);
    XAbstractItemView_setEditTriggers(
        v, XAbstractItemViewEditTrigger_DoubleClicked |
               XAbstractItemViewEditTrigger_EditKeyPressed);
    XAbstractItemView_reset(v); /* 收敛编辑器（B23 同款）。 */
    XQ_CHECK(!XAbstractItemView_isEditing(v));

    /* ---- ⑦ 无当前项 Space：无事发生、事件照收（Qt 探针 P6-P8：
     *      select(invalid,Toggle) 无操作、cur 保持无效）。reset 复位
     *      当前项到 -1 并清选择模型（XAbstractItemView.c:615-640，
     *      B23「当前项复位 -1」同款口径）。 ---- */
    XAbstractItemView_reset(v);
    XQ_CHECK(xqAiv_pressKeyAccept(v, XKey_Space, XKeyboardModifier_NoModifier));
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 0);
    XQ_CHECK(!XAbstractItemView_currentIndex(v, NULL, NULL));

    /* ---- ⑧ 其它模式零回归：Extended/Single 方向键 ClearAndSelect 跟随
     *      （Qt 探针 ES-down/SS-down）、NoSelection 纯移当前（NS-down）；
     *      Extended Shift+Down 仍扩选（Qt SelectCurrent :4326-4327） ---- */
    XAbstractItemView_setSelectionMode(
        v, XAbstractItemViewSelectionMode_ExtendedSelection);
    XAbstractItemView_setCurrentIndex(v, 0, 0); /* ClearAndSelect 选中 (0,0)。 */
    XQ_CHECK(xqAiv_pressKeyAccept(v, XKey_Down, XKeyboardModifier_NoModifier));
    XQ_AIV_CURRENT(v, 1, 0);
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 1, 0));
    XQ_CHECK(!XItemSelectionModel_isSelected(sm, 0, 0));
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 1);
    /* Extended Shift+Down：扩选分支未被本批前置改动波及（Qt
     * SelectCurrent :4326-4327）。序列同 Qt 键盘路径：plain Down 的
     * ClearAndSelect 分支写锚点=新当前项（Qt :2466 else 分支同形——
     * setCurrentIndex 程序化摆位**不写锚**，X 的锚点只由键盘/鼠标路径
     * 维护）⇒ plain Down 到 (1,0) 后 Shift+Down 扩选矩形 (1,0)~(2,0)。 */
    XAbstractItemView_setCurrentIndex(v, 0, 0);
    xqAiv_pressKey(v, XKey_Down, XKeyboardModifier_NoModifier);
    XQ_CHECK(xqAiv_pressKeyAccept(v, XKey_Down,
                                  XKeyboardModifier_ShiftModifier));
    XQ_AIV_CURRENT(v, 2, 0);
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 1, 0));
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 2, 0));
    XQ_CHECK(!XItemSelectionModel_isSelected(sm, 0, 0));
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 2);
    /* Single：Down 跟随（探针 SS-down：sel=[(1,0)] 跟 cur）。 */
    XAbstractItemView_setSelectionMode(
        v, XAbstractItemViewSelectionMode_SingleSelection);
    XItemSelectionModel_clearSelection(sm);
    XAbstractItemView_setCurrentIndex(v, 0, 0);
    xqAiv_pressKey(v, XKey_Down, XKeyboardModifier_NoModifier);
    XQ_AIV_CURRENT(v, 1, 0);
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 1, 0));
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 1);
    /* NoSelection：Down 纯移当前、选区恒空（探针 NS-down）。 */
    XAbstractItemView_setSelectionMode(
        v, XAbstractItemViewSelectionMode_NoSelection);
    XItemSelectionModel_clearSelection(sm);
    XAbstractItemView_setCurrentIndex_2(
        v, 0, 0, XItemSelectionModelSelectionFlag_NoUpdate);
    XQ_CHECK(xqAiv_pressKeyAccept(v, XKey_Down, XKeyboardModifier_NoModifier));
    XQ_AIV_CURRENT(v, 1, 0);
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 0);

    XClassDelete((XClass*)window);
    XClassDelete((XClass*)m); /* 模型为借用（setModel 不接管），测试自删。 */
}

/**
 * @brief      `reset()` 是虚槽，且派生视图覆写**真的清掉自己的状态表**。
 * @details    对标 Qt `virtual void QAbstractItemView::reset()`
 *             （qabstractitemview.h:205），派生覆写：
 *             - `QTreeView::reset` 清 expanded / hidden / spanning
 *               （qtreeview.cpp:2194-2202）；
 *             - `QListView::reset` 清 hiddenRows（qlistview.cpp:644-651）。
 *             〔2026-11-21 开放〕此前 reset 是普通函数、不在虚表 ⇒
 *             **模型 reset 后展开/行隐藏/列隐藏态全部残留**（矩阵 §2
 *             能力面缺口）。本用例同时锁「槽已注册」与「覆写生效」。
 */
XQ_TEST(XAbstractItemView, resetIsVirtualAndDerivedClearsState)
{
    XAbstractItemModel* m = XAbstractItemModel_create();
    XTreeView* tv = XTreeView_create(NULL, 0);
    XListView* lv = XListView_create(NULL, 0);
    XQ_REQUIRE(m != NULL && tv != NULL && lv != NULL);
    XAbstractItemModel_setDimension(m, 3, 3);

    /* ① 槽已注册（能力面：派生可覆写）。 */
    XQ_CHECK(XClassGetVirtualFunc(tv, EXAbstractItemView_Reset, bool) != NULL);
    XQ_CHECK(XClassGetVirtualFunc(lv, EXAbstractItemView_Reset, bool) != NULL);

    /* ② XTreeView：展开一行 + 隐藏一行 + 隐藏一列，reset 后**行级**状态
       复位；**列级**状态（列隐藏）保留——Qt 6.8.3 探针实测
       （`QTreeView::reset` qtreeview.cpp:2194-2202 只清
       expandedIndexes/hiddenIndexes/spanningIndexes；`QHeaderView::reset`
       qheaderview.cpp:1761-1770 **刻意不调 d->clear()**（源码注释：apps
       rely on the header keeping the sections）⇒ 段尺寸与列隐藏态保留）。 */
    XAbstractItemView_setModel_base((XAbstractItemView*)tv, m);
    XTreeView_expand(tv, 0);
    XTreeView_setRowHidden(tv, 1, true);
    XTreeView_setColumnHidden(tv, 1, true);
    XQ_CHECK(XTreeView_isExpanded(tv, 0));
    XQ_CHECK(XTreeView_isRowHidden(tv, 1));
    XQ_CHECK(XTreeView_isColumnHidden(tv, 1));

    XAbstractItemView_reset((XAbstractItemView*)tv);
    XQ_CHECK(!XTreeView_isExpanded(tv, 0));
    XQ_CHECK(!XTreeView_isRowHidden(tv, 1));
    XQ_CHECK(XTreeView_isColumnHidden(tv, 1));

    /* ③ XListView：隐藏一行，reset 后复位。 */
    XAbstractItemView_setModel_base((XAbstractItemView*)lv, m);
    XListView_setRowHidden(lv, 2, true);
    XQ_CHECK(XListView_isRowHidden(lv, 2));
    XAbstractItemView_reset((XAbstractItemView*)lv);
    XQ_CHECK(!XListView_isRowHidden(lv, 2));

    XClassDelete((XClass*)tv);
    XClassDelete((XClass*)lv);
    XClassDelete((XClass*)m); /* 模型为借用（setModel 不接管），测试自删。 */
}

/* ============ V2 探针模型（前移：派生覆写夹具与滚到底用例共用） ============ */

/* 〔2026-11-25 A2 前移〕本探针模型原定义在「滚到底」一节之前，现前移到派生
   覆写夹具之前 ⇒ 夹具用例的 verticalScrollbarValueChanged 断言可复用它
   （「派生覆写被调到 + 基类回落取数」两件都能观测）。模型语义零改动。 */
XCLASS_DEFINE_BEGING(XQFetchModel)
XCLASS_DEFINE_EXTEND_END(XQFetchModel, XAbstractItemModel)

/** @brief 增量取数探针模型（V2）：canFetchMore 受行数上限约束，
 *         fetchMore 每次插入一批行。 */
typedef struct XQFetchModel
{
    XAbstractItemModel m_base;
    int m_fetchHits; /**< fetchMore 被调用次数。 */
    int m_batch;     /**< 每次追加行数。 */
    int m_limit;     /**< 行数达到该值后 canFetchMore 为 false。 */
} XQFetchModel;

/** @brief canFetchMore 虚槽：行数未到上限即有更多数据。 */
static bool xqFetchModel_canFetchMore(const XAbstractItemModel* self, int row,
                                      int col)
{
    const XQFetchModel* m = (const XQFetchModel*)self;
    (void)row;
    (void)col;
    if (!m) return false;
    return XAbstractItemModel_rowCount(&m->m_base) < m->m_limit;
}

/** @brief fetchMore 虚槽：尾部追加一批行（真结构变化，发 rowsInserted）。 */
static void xqFetchModel_fetchMore(XAbstractItemModel* self, int row, int col)
{
    XQFetchModel* m = (XQFetchModel*)self;
    int at;
    (void)row;
    (void)col;
    if (!m) return;
    ++m->m_fetchHits;
    at = XAbstractItemModel_rowCount(&m->m_base);
    (void)XAbstractItemModel_insertRows(&m->m_base, at,
                                        m->m_batch > 0 ? m->m_batch : 1);
}

static void xqFetchModel_deinit(XQFetchModel* self)
{
    if (!self) return;
    XClass_Parent(XAbstractItemModel, EXClass_Deinit,
                  void (*)(XAbstractItemModel*))(&self->m_base);
}

static XVtable* XQFetchModel_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQFetchModel)
    XVTABLE_INHERIT_XCLASS(XAbstractItemModel);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, xqFetchModel_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_CanFetchMore,
                             xqFetchModel_canFetchMore);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_FetchMore,
                             xqFetchModel_fetchMore);
    return XVTABLE_DEFAULT;
}

/** @brief 初始化探针模型（栈对象；析构用 XClassDeinit）。 */
static void xqFetchModel_init(XQFetchModel* self, int rows, int cols,
                              int batch, int limit)
{
    if (!self) return;
    XAbstractItemModel_init(&self->m_base);
    XClassSetVtable(self, XQFetchModel);
    self->m_fetchHits = 0;
    self->m_batch = batch;
    self->m_limit = limit;
    XAbstractItemModel_setDimension(&self->m_base, rows, cols);
}

/* ============ 派生视图（验证五个新开放虚槽可被覆写） ============ */

/* 〔2026-11-21 Lane A2〕`doItemsLayout` / `keyboardSearch` / `scrollTo` /
   `setRootIndex` / `setSelectionModel` 五条在开放前是**普通函数** ⇒ 派生
   视图无法覆写（矩阵 §2「虚函数面」能力面缺口）。本派生视图覆写其中
   **两槽**（doItemsLayout / scrollTo），另三槽**刻意不覆写** ⇒ 分别用来
   断言「覆写真的生效」与「未覆写的仍走基类缺省」。

   〔2026-11-25 A1/A2 扩展〕再覆写**六槽**：① commitData
   （qabstractitemview.h:231）② closeEditor（:230）③ updateEditorGeometries
   （:224）④ initViewItemOption（:272，随 XSTYLE_ON 裁剪）⑤
   verticalScrollbarValueChanged（:228）⑥ selectionCommand（:265，上一批
   已提槽但只有「槽已挂表」断言——审计指出缺派生覆写锁）。前五槽本批刚
   从普通函数/static 信号槽提进虚表；每槽的覆写都**记命中 + 记实参 +
   XClass_Parent 回落一次**，断言据此同时锁「派生被调到」与「基类回落
   真的发生了」（后者以基类副作用为证：提交落模型 / 关闭清会话 / 几何
   重摆显隐 editor / 选项填 decorationSize / 滚到底 fetchMore / 选择命令
   位掩码回值）。 */

XCLASS_DEFINE_BEGING(XQSlotView)
XCLASS_DEFINE_EXTEND_END(XQSlotView, XAbstractItemView)

typedef struct XQSlotView
{
    XAbstractItemView m_base;   /**< 基类成员；必须是第一个。 */
    int m_layoutHits;           /**< doItemsLayout 覆写命中次数。 */
    int m_scrollHits;           /**< scrollTo 覆写命中次数。 */
    int m_scrollRow;            /**< 最近一次 scrollTo 的行号（-1=无）。 */
    int m_scrollCol;            /**< 最近一次 scrollTo 的列号（-1=无）。 */
    /* 〔2026-11-25 A2〕六个新提/补锁槽的覆写观测字段。 */
    int m_commitHits;           /**< commitData 覆写命中次数。 */
    XWidget* m_commitEditor;    /**< 最近一次 commitData 的编辑器实参。 */
    int m_closeHits;            /**< closeEditor 覆写命中次数。 */
    XWidget* m_closeEditor;     /**< 最近一次 closeEditor 的编辑器实参。 */
    int m_closeHint;            /**< 最近一次 closeEditor 的 hint（-1=无）。 */
    int m_geometriesHits;       /**< updateEditorGeometries 覆写命中次数。 */
#if XSTYLE_ON
    int m_optionHits;           /**< initViewItemOption 覆写命中次数。 */
    int m_optionDecoW;          /**< 最近一次 initViewItemOption 的装饰宽。 */
#endif /* XSTYLE_ON */
    int m_vscrollHits;          /**< verticalScrollbarValueChanged 命中次数。 */
    int m_vscrollValue;         /**< 最近一次 vscroll value 实参（-1=无）。 */
    int m_selCmdHits;           /**< selectionCommand 覆写命中次数。 */
    int m_selCmdRow;            /**< 最近一次 selectionCommand 行（-1=无）。 */
    int m_selCmdCol;            /**< 最近一次 selectionCommand 列（-1=无）。 */
    /* 〔2026-11-25 B1〕三个关联钩子槽的覆写观测字段。 */
    int m_curHits;              /**< currentChanged 覆写命中次数。 */
    int m_curCurRow;            /**< 最近一次 currentChanged 新当前行（-9=无）。 */
    int m_curCurCol;            /**< 最近一次 currentChanged 新当前列（-9=无）。 */
    int m_curPrevRow;           /**< 最近一次 currentChanged 旧当前行（-9=无）。 */
    int m_curPrevCol;           /**< 最近一次 currentChanged 旧当前列（-9=无）。 */
    int m_selChgHits;           /**< selectionChanged 覆写命中次数。 */
    int m_edDestroyHits;        /**< editorDestroyed 覆写命中次数。 */
    void* m_edDestroyArg;       /**< 最近一次 editorDestroyed 的编辑器实参。 */
    /* 〔2026-11-25 B2〕数据/几何刷新两槽的覆写观测字段。 */
    int m_updDataHits;          /**< updateEditorData 覆写命中次数。 */
    int m_updGeomHits;          /**< updateGeometries 覆写命中次数。 */
    /* 〔2026-11-25 B3〕两个滚动条动作槽的覆写观测字段。 */
    int m_vActionHits;          /**< verticalScrollbarAction 覆写命中次数。 */
    int m_vActionArg;           /**< 最近一次垂直动作码（-1=无）。 */
    int m_hActionHits;          /**< horizontalScrollbarAction 覆写命中次数。 */
    int m_hActionArg;           /**< 最近一次水平动作码（-1=无）。 */
    /* 〔2026-11-25 C1/C2〕几何族六槽的覆写观测字段 + 可控隐藏行。 */
    int m_hOffHits;             /**< horizontalOffset 覆写命中次数。 */
    int m_vOffHits;             /**< verticalOffset 覆写命中次数。 */
    int m_idxHiddenHits;        /**< isIndexHidden 覆写命中次数。 */
    int m_selIdxHits;           /**< selectedIndexes 覆写命中次数。 */
    int m_setSelHits;           /**< setSelection 覆写命中次数。 */
    int m_setSelX;              /**< 最近一次 setSelection 矩形 x（-1=无）。 */
    int m_setSelY;              /**< 最近一次 setSelection 矩形 y（-1=无）。 */
    int m_regionHits;           /**< visualRegionForSelection 覆写命中次数。 */
    int m_hideRow;              /**< 探针隐藏行号（-1=不隐藏；测基类缺省过滤）。 */
    /* 〔2026-12-08 B8②③〕dataChanged / rowsAboutToBeRemoved 两槽的覆写
       观测字段（台账「仍缺视图 3 条」锁）。 */
    int m_dataChgHits;          /**< dataChanged 覆写命中次数。 */
    int m_dataChgRoles;         /**< 最近一次 dataChanged 的 roles 实参（-9=无）。 */
    int m_rabrHits;             /**< rowsAboutToBeRemoved 覆写命中次数。 */
    int m_rabrFirst;            /**< 最近一次 rowsAboutToBeRemoved 首行（-9=无）。 */
    int m_rabrLast;             /**< 最近一次 rowsAboutToBeRemoved 末行（-9=无）。 */
    int m_visRectHits;          /**< visualRect 覆写命中次数（roles 闸观测）。 */
} XQSlotView;

/** @brief doItemsLayout 覆写：记命中 + 用 XClass_Parent 回落基类。 */
static void xqSlotView_doItemsLayout(XQSlotView* self)
{
    if (!self) return;
    ++self->m_layoutHits;
    XClass_Parent(XAbstractItemView, EXAbstractItemView_DoItemsLayout,
                  void (*)(XAbstractItemView*))(&self->m_base);
}

/** @brief scrollTo 覆写：记命中 + 记参数 + 用 XClass_Parent 回落基类。 */
static void xqSlotView_scrollTo(XQSlotView* self, int row, int column)
{
    if (!self) return;
    ++self->m_scrollHits;
    self->m_scrollRow = row;
    self->m_scrollCol = column;
    XClass_Parent(XAbstractItemView, EXAbstractItemView_ScrollTo,
                  void (*)(XAbstractItemView*, int, int))(&self->m_base, row,
                                                         column);
}

/* ---- 〔2026-11-25 A2〕六个新提/补锁槽的派生覆写（各记命中 + 回落一次） ---- */

/** @brief commitData 覆写（qabstractitemview.h:231）：记命中/实参 + 回落。 */
static void xqSlotView_commitData(XQSlotView* self, XWidget* editor)
{
    if (!self) return;
    ++self->m_commitHits;
    self->m_commitEditor = editor;
    XClass_Parent(XAbstractItemView, EXAbstractItemView_CommitData,
                  void (*)(XAbstractItemView*, XWidget*))(&self->m_base,
                                                          editor);
}

/** @brief closeEditor 覆写（:230）：记命中/实参/hint + 回落。 */
static void xqSlotView_closeEditor(XQSlotView* self, XWidget* editor,
                                   int hint)
{
    if (!self) return;
    ++self->m_closeHits;
    self->m_closeEditor = editor;
    self->m_closeHint = hint;
    XClass_Parent(XAbstractItemView, EXAbstractItemView_CloseEditor,
                  void (*)(XAbstractItemView*, XWidget*, int))(&self->m_base,
                                                               editor, hint);
}

/** @brief updateEditorGeometries 覆写（:224）：记命中 + 回落。 */
static void xqSlotView_updateEditorGeometries(XQSlotView* self)
{
    if (!self) return;
    ++self->m_geometriesHits;
    XClass_Parent(XAbstractItemView, EXAbstractItemView_UpdateEditorGeometries,
                  void (*)(XAbstractItemView*))(&self->m_base);
}

/* ---- 〔2026-12-08 B8②③〕dataChanged / rowsAboutToBeRemoved 派生覆写
 *      （记命中/实参 + 回落基类缺省一次；锁「roles 载荷分发通道」与
 *      「行删除前置 current 迁移」经虚槽可达）。 ---- */

/** @brief dataChanged 覆写（qabstractitemview.h:217）：记命中/roles + 回落。 */
static void xqSlotView_dataChanged(XQSlotView* self, int topRow, int topCol,
                                   int bottomRow, int bottomCol, int roles)
{
    if (!self) return;
    ++self->m_dataChgHits;
    self->m_dataChgRoles = roles;
    XClass_Parent(XAbstractItemView, EXAbstractItemView_DataChanged,
                  void (*)(XAbstractItemView*, int, int, int, int, int))(
        &self->m_base, topRow, topCol, bottomRow, bottomCol, roles);
}

/** @brief rowsAboutToBeRemoved 覆写（qabstractitemview.h:220）：记
 *         命中/闭区间 + 回落。 */
static void xqSlotView_rowsAboutToBeRemoved(XQSlotView* self, int first,
                                            int last)
{
    if (!self) return;
    ++self->m_rabrHits;
    self->m_rabrFirst = first;
    self->m_rabrLast = last;
    XClass_Parent(XAbstractItemView, EXAbstractItemView_RowsAboutToBeRemoved,
                  void (*)(XAbstractItemView*, int, int))(&self->m_base,
                                                          first, last);
}

/** @brief visualRect 覆写：计数后回落基类缺省（dataChanged roles 闸的
 *         失效通路观测——基类缺省按两角查 visualRect，闸跳过则 0 命中）。 */
static bool xqSlotView_visualRect(const XAbstractItemView* view, int row,
                                  int col, XRect* out)
{
    XQSlotView* probe = (XQSlotView*)view;
    if (probe) ++probe->m_visRectHits;
    return XClass_Parent(XAbstractItemView, EXAbstractItemView_VisualRect,
                         bool (*)(const XAbstractItemView*, int, int,
                                  XRect*))(view, row, col, out);
}

#if XSTYLE_ON
/** @brief initViewItemOption 覆写（:272，const 成员）：记命中/装饰宽 + 回落。
 *  @note  Qt 的该函数是 const 成员，派生覆写同为 const；探针要累加计数 ⇒
 *         在**探针内部**把 const 指针转回可写（测试夹具惯用，不改公共签名）。
 *         装饰宽在**回落之后**读 ⇒ 该字段非基类新填值即证明回落没跑
 *         （0 = 选项初值，与 iconSize 24 可辨）。 */
static void xqSlotView_initViewItemOption(const XQSlotView* self,
                                          XStyleOptionViewItem* option)
{
    XQSlotView* probe = (XQSlotView*)self;
    if (!probe) return;
    ++probe->m_optionHits;
    XClass_Parent(XAbstractItemView, EXAbstractItemView_InitViewItemOption,
                  void (*)(const XAbstractItemView*,
                           XStyleOptionViewItem*))(&self->m_base, option);
    probe->m_optionDecoW = option ? option->m_decorationSize.width : -1;
}
#endif /* XSTYLE_ON */

/** @brief verticalScrollbarValueChanged 覆写（:228）：记命中/实参 + 回落。 */
static void xqSlotView_verticalScrollbarValueChanged(XQSlotView* self,
                                                     int value)
{
    if (!self) return;
    ++self->m_vscrollHits;
    self->m_vscrollValue = value;
    XClass_Parent(XAbstractItemView,
                  EXAbstractItemView_VerticalScrollbarValueChanged,
                  void (*)(XAbstractItemView*, int))(&self->m_base, value);
}

/** @brief selectionCommand 覆写（:265，const 成员）：记命中/坐标 + 回落。
 *  @note  上一批（2026-11-24 M1）只锁了「槽已挂表」+ 缺省分派；本条补
 *         「派生覆写生效 + 父类回落」锁（审计缺口）。 */
static int xqSlotView_selectionCommand(const XQSlotView* self, int row,
                                       int col)
{
    XQSlotView* probe = (XQSlotView*)self;
    if (probe) {
        ++probe->m_selCmdHits;
        probe->m_selCmdRow = row;
        probe->m_selCmdCol = col;
    }
    return XClass_Parent(XAbstractItemView,
                         EXAbstractItemView_SelectionCommand,
                         int (*)(const XAbstractItemView*, int, int))(
        &self->m_base, row, col);
}

/* ---- 〔2026-11-25 B1〕三个关联钩子槽的派生覆写（记命中 + 回落一次） ---- */

/** @brief currentChanged 覆写（qabstractitemview.h:222）：记命中/四参 + 回落。 */
static void xqSlotView_currentChanged(XQSlotView* self, int curRow, int curCol,
                                      int prevRow, int prevCol)
{
    if (!self) return;
    ++self->m_curHits;
    self->m_curCurRow = curRow;
    self->m_curCurCol = curCol;
    self->m_curPrevRow = prevRow;
    self->m_curPrevCol = prevCol;
    XClass_Parent(XAbstractItemView, EXAbstractItemView_CurrentChanged,
                  void (*)(XAbstractItemView*, int, int, int, int))(
        &self->m_base, curRow, curCol, prevRow, prevCol);
}

/** @brief selectionChanged 覆写（:221）：记命中 + 回落。 */
static void xqSlotView_selectionChanged(XQSlotView* self)
{
    if (!self) return;
    ++self->m_selChgHits;
    XClass_Parent(XAbstractItemView, EXAbstractItemView_SelectionChanged,
                  void (*)(XAbstractItemView*))(&self->m_base);
}

/** @brief editorDestroyed 覆写（:232）：记命中/实参 + 回落。 */
static void xqSlotView_editorDestroyed(XQSlotView* self, void* editor)
{
    if (!self) return;
    ++self->m_edDestroyHits;
    self->m_edDestroyArg = editor;
    XClass_Parent(XAbstractItemView, EXAbstractItemView_EditorDestroyed,
                  void (*)(XAbstractItemView*, void*))(&self->m_base, editor);
}

/* ---- 〔2026-11-25 B2〕数据/几何刷新两槽的派生覆写（记命中 + 回落一次） ---- */

/** @brief updateEditorData 覆写（qabstractitemview.h:223）：记命中 + 回落。 */
static void xqSlotView_updateEditorData(XQSlotView* self)
{
    if (!self) return;
    ++self->m_updDataHits;
    XClass_Parent(XAbstractItemView, EXAbstractItemView_UpdateEditorData,
                  void (*)(XAbstractItemView*))(&self->m_base);
}

/** @brief updateGeometries 覆写（:225）：记命中 + 回落。 */
static void xqSlotView_updateGeometries(XQSlotView* self)
{
    if (!self) return;
    ++self->m_updGeomHits;
    XClass_Parent(XAbstractItemView, EXAbstractItemView_UpdateGeometries,
                  void (*)(XAbstractItemView*))(&self->m_base);
}

/* ---- 〔2026-11-25 B3〕两个滚动条动作槽的派生覆写（记命中/动作码 + 回落） ---- */

/** @brief verticalScrollbarAction 覆写（qabstractitemview.h:226）。 */
static void xqSlotView_verticalScrollbarAction(XQSlotView* self, int action)
{
    if (!self) return;
    ++self->m_vActionHits;
    self->m_vActionArg = action;
    XClass_Parent(XAbstractItemView,
                  EXAbstractItemView_VerticalScrollbarAction,
                  void (*)(XAbstractItemView*, int))(&self->m_base, action);
}

/** @brief horizontalScrollbarAction 覆写（:227）。 */
static void xqSlotView_horizontalScrollbarAction(XQSlotView* self, int action)
{
    if (!self) return;
    ++self->m_hActionHits;
    self->m_hActionArg = action;
    XClass_Parent(XAbstractItemView,
                  EXAbstractItemView_HorizontalScrollbarAction,
                  void (*)(XAbstractItemView*, int))(&self->m_base, action);
}

/* ---- 〔2026-11-25 C1/C2〕几何族六槽的派生覆写（记命中 + 回落一次） ---- */

/** @brief horizontalOffset 覆写（qabstractitemview.h:254）：父值 + 100。
 *  @note  +100 让「父类回落**被调到**」可由返回值区分（父值恒 0）。 */
static int xqSlotView_horizontalOffset(const XQSlotView* self)
{
    if (!self) return 0;
    ((XQSlotView*)self)->m_hOffHits++;
    return XClass_Parent(XAbstractItemView,
                         EXAbstractItemView_HorizontalOffset,
                         int (*)(const XAbstractItemView*))(
               &self->m_base) + 100;
}

/** @brief verticalOffset 覆写（:255）：父值 + 200。 */
static int xqSlotView_verticalOffset(const XQSlotView* self)
{
    if (!self) return 0;
    ((XQSlotView*)self)->m_vOffHits++;
    return XClass_Parent(XAbstractItemView, EXAbstractItemView_VerticalOffset,
                         int (*)(const XAbstractItemView*))(&self->m_base) +
           200;
}

/** @brief isIndexHidden 覆写（:257）：记命中 + 可选隐藏一行 + 回落。 */
static bool xqSlotView_isIndexHidden(const XQSlotView* self, int row, int col)
{
    if (!self) return false;
    ((XQSlotView*)self)->m_idxHiddenHits++;
    if (self->m_hideRow >= 0 && row == self->m_hideRow) return true;
    return XClass_Parent(XAbstractItemView, EXAbstractItemView_IsIndexHidden,
                         bool (*)(const XAbstractItemView*, int, int))(
        &self->m_base, row, col);
}

/** @brief selectedIndexes 覆写（:261）：记命中 + 回落。 */
static int xqSlotView_selectedIndexes(const XQSlotView* self, int* outRows,
                                      int* outCols, int maxCount)
{
    if (!self) return 0;
    ((XQSlotView*)self)->m_selIdxHits++;
    return XClass_Parent(XAbstractItemView,
                         EXAbstractItemView_SelectedIndexes,
                         int (*)(const XAbstractItemView*, int*, int*, int))(
        &self->m_base, outRows, outCols, maxCount);
}

/** @brief setSelection 覆写（:259）：记命中/矩形 + 回落。 */
static void xqSlotView_setSelection(XQSlotView* self, int x, int y, int w,
                                    int h, int command)
{
    if (!self) return;
    ++self->m_setSelHits;
    self->m_setSelX = x;
    self->m_setSelY = y;
    XClass_Parent(XAbstractItemView, EXAbstractItemView_SetSelection,
                  void (*)(XAbstractItemView*, int, int, int, int, int))(
        &self->m_base, x, y, w, h, command);
}

/** @brief visualRegionForSelection 覆写（:260）：记命中 + 回落。 */
static bool xqSlotView_visualRegionForSelection(const XQSlotView* self,
                                                XRect* out)
{
    if (!self) return false;
    ((XQSlotView*)self)->m_regionHits++;
    return XClass_Parent(
        XAbstractItemView, EXAbstractItemView_VisualRegionForSelection,
        bool (*)(const XAbstractItemView*, XRect*))(&self->m_base, out);
}

/* 命名必须与 XClassSetVtable(XQSlotView) 展开的符号逐字一致。 */
static XVtable* XQSlotView_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQSlotView)
    XVTABLE_INHERIT_XCLASS(XAbstractItemView);    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_DoItemsLayout,
                             xqSlotView_doItemsLayout);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_ScrollTo, xqSlotView_scrollTo);
    /* 〔2026-11-25 A2〕六个新提/补锁槽的派生覆写登记。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_CommitData,
                             xqSlotView_commitData);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_CloseEditor,
                             xqSlotView_closeEditor);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_UpdateEditorGeometries,
                             xqSlotView_updateEditorGeometries);
#if XSTYLE_ON
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_InitViewItemOption,
                             xqSlotView_initViewItemOption);
#endif /* XSTYLE_ON */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_VerticalScrollbarValueChanged,
                             xqSlotView_verticalScrollbarValueChanged);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_SelectionCommand,
                             xqSlotView_selectionCommand);
    /* 〔2026-11-25 B1〕三个关联钩子槽的派生覆写登记。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_CurrentChanged,
                             xqSlotView_currentChanged);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_SelectionChanged,
                             xqSlotView_selectionChanged);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_EditorDestroyed,
                             xqSlotView_editorDestroyed);
    /* 〔2026-11-25 B2〕数据/几何刷新两槽的派生覆写登记。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_UpdateEditorData,
                             xqSlotView_updateEditorData);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_UpdateGeometries,
                             xqSlotView_updateGeometries);
    /* 〔2026-11-25 B3〕两个滚动条动作槽的派生覆写登记。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_VerticalScrollbarAction,
                             xqSlotView_verticalScrollbarAction);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_HorizontalScrollbarAction,
                             xqSlotView_horizontalScrollbarAction);
    /* 〔2026-11-25 C1/C2〕几何族六槽的派生覆写登记。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_HorizontalOffset,
                             xqSlotView_horizontalOffset);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_VerticalOffset,
                             xqSlotView_verticalOffset);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_IsIndexHidden,
                             xqSlotView_isIndexHidden);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_SelectedIndexes,
                             xqSlotView_selectedIndexes);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_SetSelection,
                             xqSlotView_setSelection);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_VisualRegionForSelection,
                             xqSlotView_visualRegionForSelection);
    /* 〔2026-12-08 B8②③〕dataChanged / rowsAboutToBeRemoved 派生覆写登记。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_DataChanged,
                             xqSlotView_dataChanged);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_RowsAboutToBeRemoved,
                             xqSlotView_rowsAboutToBeRemoved);
    /* B8② roles 闸的失效通路观测（计数 + 回落基类缺省）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_VisualRect,
                             xqSlotView_visualRect);
    return XVTABLE_DEFAULT;
}

/** @brief 创建派生视图（堆对象；派生字段逐个点名赋值，不用位置初始化器）。 */
static XQSlotView* XQSlotView_create(void)
{
    XQSlotView* v = (XQSlotView*)XMemory_malloc(sizeof(XQSlotView),
                                                XCLASS_DEFAULT_MEMORY_TYPE);
    if (!v) return NULL;
    /* 基类 init 只 memset 基类那段（m_base 是首成员），派生字段在其后，
       必须在基类 init 之后逐个点名赋值（结构体初值铁律）。 */
    XAbstractItemView_init(&v->m_base, NULL, 0);
    XClassSetVtable(v, XQSlotView);
    v->m_layoutHits = 0;
    v->m_scrollHits = 0;
    v->m_scrollRow = -1;
    v->m_scrollCol = -1;
    v->m_commitHits = 0;
    v->m_commitEditor = NULL;
    v->m_closeHits = 0;
    v->m_closeEditor = NULL;
    v->m_closeHint = -1;
    v->m_geometriesHits = 0;
#if XSTYLE_ON
    v->m_optionHits = 0;
    v->m_optionDecoW = -1;
#endif /* XSTYLE_ON */
    v->m_vscrollHits = 0;
    v->m_vscrollValue = -1;
    v->m_selCmdHits = 0;
    v->m_selCmdRow = -1;
    v->m_selCmdCol = -1;
    v->m_curHits = 0;
    v->m_curCurRow = -9;
    v->m_curCurCol = -9;
    v->m_curPrevRow = -9;
    v->m_curPrevCol = -9;
    v->m_selChgHits = 0;
    v->m_edDestroyHits = 0;
    v->m_edDestroyArg = NULL;
    v->m_updDataHits = 0;
    v->m_updGeomHits = 0;
    v->m_vActionHits = 0;
    v->m_vActionArg = -1;
    v->m_hActionHits = 0;
    v->m_hActionArg = -1;
    v->m_hOffHits = 0;
    v->m_vOffHits = 0;
    v->m_idxHiddenHits = 0;
    v->m_selIdxHits = 0;
    v->m_setSelHits = 0;
    v->m_setSelX = -1;
    v->m_setSelY = -1;
    v->m_regionHits = 0;
    v->m_hideRow = -1;
    /* 〔2026-12-08 B8②③〕两新槽观测字段初值（-9 = 尚未命中）。 */
    v->m_dataChgHits = 0;
    v->m_dataChgRoles = -9;
    v->m_rabrHits = 0;
    v->m_rabrFirst = -9;
    v->m_rabrLast = -9;
    v->m_visRectHits = 0;
    Set_Class_Memory(v, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(v, true);
    return v;
}

/* V5 的「找可见持久编辑器」助手定义在文件后段（本用例先用到 ⇒ 前置声明）。 */
static XLineEdit* xqAiv_findShownEditor(const XWidget* root);

/**
 * @brief      五个新开放虚槽（doItemsLayout / keyboardSearch / scrollTo /
 *             setRootIndex / setSelectionModel）**派生可覆写**且覆写真生效。
 * @details    对标 Qt 6.8 `QAbstractItemView` 的同名虚函数
 *             （qabstractitemview.h:207/170/173/206/100）。〔2026-11-21
 *             Lane A2〕此前五者都是普通函数 ⇒ 派生视图无法覆写（矩阵 §2
 *             「虚函数面」能力面缺口）。本用例断言三件事：
 *             ① 槽已注册（能力面）+ 派生覆写真的生效（基类入口调用后派生
 *                实现被调到、副作用可观测）；
 *             ② **未覆写**的槽仍走基类缺省（keyboardSearch / setRootIndex
 *                / setSelectionModel 三槽的基类语义逐条可观测）；
 *             ③ `XClass_Parent` 父类回落可用（直接取父类槽调用并观测效果）。
 *
 *             〔2026-11-25 A1/A2 扩展〕⑤ 再锁**六个槽**的「派生覆写被调到 +
 *             XClass_Parent 回落一次」：commitData（qabstractitemview.h:231）/
 *             closeEditor（:230）/ updateEditorGeometries（:224）/
 *             initViewItemOption（:272，随 XSTYLE_ON）/
 *             verticalScrollbarValueChanged（:228）/ selectionCommand（:265，
 *             上一批只锁了「槽已挂表」，本批补覆写+回落）。回落以**基类
 *             副作用**为证（提交落模型 / 关闭清会话 / 几何重摆翻 editor
 *             显隐 / 选项填 decorationSize / 滚到底 fetchMore / 选择命令
 *             位掩码回值），不只看计数器。
 */
XQ_TEST(XAbstractItemView, derivedOverridesVirtualSlots)
{
    XQSlotView* v = XQSlotView_create();
    XAbstractItemModel* m = XAbstractItemModel_create();
    XItemSelectionModel* sm = XItemSelectionModel_create();
    int row = -9;
    int col = -9;
    XQ_REQUIRE(v != NULL && m != NULL && sm != NULL);

    /* ① 槽已注册（能力面：派生可覆写）。
       注：XClassGetVirtualFunc 第三参传 bool 只是取「槽是否非空」的
       布尔真值（与基类分派入口同款写法），与 0 比较避免指针/整型比较告警。 */
    XQ_CHECK(XClassGetVirtualFunc(v, EXAbstractItemView_DoItemsLayout,
                                  bool) != 0);
    XQ_CHECK(XClassGetVirtualFunc(v, EXAbstractItemView_KeyboardSearch,
                                  bool) != 0);
    XQ_CHECK(XClassGetVirtualFunc(v, EXAbstractItemView_ScrollTo,
                                  bool) != 0);
    XQ_CHECK(XClassGetVirtualFunc(v, EXAbstractItemView_SetRootIndex,
                                  bool) != 0);
    XQ_CHECK(XClassGetVirtualFunc(v, EXAbstractItemView_SetSelectionModel,
                                  bool) != 0);

    /* ② 派生覆写真的生效：走基类公开入口 → 派生实现被调到（副作用可观测）。 */
    XAbstractItemView_doItemsLayout((XAbstractItemView*)v);
    XQ_EQ_I64(v->m_layoutHits, 1);
    XAbstractItemView_scrollTo((XAbstractItemView*)v, 2, 3);
    XQ_EQ_I64(v->m_scrollHits, 1);
    XQ_EQ_I64(v->m_scrollRow, 2);
    XQ_EQ_I64(v->m_scrollCol, 3);

    /* ③ 未覆写的槽仍走基类缺省（回归）：
       - setRootIndex：〔2026-11-28 view-root〕基类缺省已按 Qt 口径**根真
         消费**（qabstractitemview.cpp:1163-1183）——先挂 8×3 模型，
         (1,2) 是本模型根级索引 ⇒ 收下；坐标型承载读回 (1,2)。 */
    XAbstractItemModel_setDimension(m, 8, 3);
    XAbstractItemView_setModel_base((XAbstractItemView*)v, m);
    XAbstractItemView_setRootIndex((XAbstractItemView*)v, 1, 2);
    XQ_CHECK(XAbstractItemView_rootIndex((XAbstractItemView*)v, &row, &col));
    XQ_EQ_I64(row, 1);
    XQ_EQ_I64(col, 2);
    /* - setSelectionModel：基类缺省采纳**已绑定本视图模型**的新入参
       （〔2026-12-03 Qt 6.8 对齐〕外部模型**借用**、视图不删；未绑定模型
       入参被拒收）；NULL 按 Qt 是无效入参（:793 Q_ASSERT / :792 注释
       意图）⇒ 保持原模型不动（旧「NULL 懒创建」语义已作废）。 */
    XItemSelectionModel_setModel(sm, m);
    XAbstractItemView_setSelectionModel((XAbstractItemView*)v, sm);
    XQ_CHECK(XAbstractItemView_selectionModel((XAbstractItemView*)v) == sm);
    XQ_CHECK_MSG(!v->m_base.m_selModelOwned,
                 "外部传入的选择模型只借用（视图不删）");
    XAbstractItemView_setSelectionModel((XAbstractItemView*)v, NULL);
    XQ_CHECK_MSG(XAbstractItemView_selectionModel((XAbstractItemView*)v) == sm,
                 "setSelectionModel(NULL) 保持原模型（Qt：无效入参）");
    /* - keyboardSearch：基类缺省在当前列做**前缀**匹配，命中即移动当前项。
       先把根复位为无效（Qt 无效索引恒收）⇒ 键盘搜索回到全量 8 行域。 */
    XAbstractItemView_setRootIndex((XAbstractItemView*)v, -1, -1);
    XQ_CHECK(XAbstractItemView_rootIndex((XAbstractItemView*)v, &row, &col));
    XQ_CHECK(row == -1 && col == -1);
    XAbstractItemModel_setData_2(m, 1, 0, "alpha");
    XQ_CHECK(XAbstractItemView_keyboardSearch((XAbstractItemView*)v, "al"));
    XQ_CHECK(XAbstractItemView_currentIndex((XAbstractItemView*)v, &row, &col));
    XQ_EQ_I64(row, 1);
    XQ_EQ_I64(col, 0);
    /* keyboardSearch 命中后的滚动走 **scrollTo 虚槽** ⇒ 派生覆写被调到
       （Qt 同口径：QAbstractItemView::keyboardSearch 末尾调 scrollTo，
       qabstractitemview.cpp:3074+；两者同为虚函数）。 */
    XQ_EQ_I64(v->m_scrollHits, 2);
    XQ_EQ_I64(v->m_scrollRow, 1);
    XQ_EQ_I64(v->m_scrollCol, 0);

    /* ④ 父类回落可用：直接取父类槽调用，基类语义照旧生效。
       〔view-root〕回落同样过基类归属校验：(5,2) 在 8×3 模型网格内。 */
    XClass_Parent(XAbstractItemView, EXAbstractItemView_SetRootIndex,
                  void (*)(XAbstractItemView*, int, int))(
                      (XAbstractItemView*)v, 5, 2);
    XQ_CHECK(XAbstractItemView_rootIndex((XAbstractItemView*)v, &row, &col));
    XQ_EQ_I64(row, 5);
    XQ_EQ_I64(col, 2);
    /* 随后 (a)(b) 段以全量网格为域（编辑/持久编辑器按模型坐标），先把根
       复位为无效——同时再锁一次「无效根恒收 + 根下维度恢复」。 */
    XAbstractItemView_setRootIndex((XAbstractItemView*)v, -1, -1);
    XQ_EQ_I64(XAbstractItemView_rootRowCount((XAbstractItemView*)v), 8);
    XQ_EQ_I64(XAbstractItemView_rootColumnCount((XAbstractItemView*)v), 3);

    /* ⑤ 〔2026-11-25 A2〕六个新提/补锁槽：① 槽已注册（能力面）；
       ② 派生覆写被调到（命中计数 + 实参）；③ XClass_Parent 回落**真的发生**
       （以基类副作用为证，见各段注释）。 */
    XQ_CHECK(XClassGetVirtualFunc(v, EXAbstractItemView_CommitData, bool) != 0);
    XQ_CHECK(XClassGetVirtualFunc(v, EXAbstractItemView_CloseEditor, bool) != 0);
    XQ_CHECK(XClassGetVirtualFunc(v, EXAbstractItemView_UpdateEditorGeometries,
                                  bool) != 0);
#if XSTYLE_ON
    XQ_CHECK(XClassGetVirtualFunc(v, EXAbstractItemView_InitViewItemOption,
                                  bool) != 0);
#endif /* XSTYLE_ON */
    XQ_CHECK(XClassGetVirtualFunc(
                 v, EXAbstractItemView_VerticalScrollbarValueChanged, bool) !=
             0);
    XQ_CHECK(XClassGetVirtualFunc(v, EXAbstractItemView_SelectionCommand,
                                  bool) != 0);

    /* (a) commitData + closeEditor：开瞬时会话编辑器 → 改文本 → 经公开入口
       提交。派生覆写命中一次；**基类回落**的证据 = 模型该格真落库。再经
       公开入口关闭：派生命中一次（带 hint 实参）；基类回落证据 = 会话清空
       且编辑器被 hide。 */
    XAbstractItemView_setItemsEditable((XAbstractItemView*)v, true);
    XAbstractItemModel_setData_2(m, 0, 0, "seed");
    XQ_CHECK(XAbstractItemView_edit((XAbstractItemView*)v, 0, 0));
    XQ_REQUIRE(v->m_base.m_editor != NULL);
    {
        XWidget* editor = v->m_base.m_editor;
        XLineEdit_setText((XLineEdit*)editor, "slot");
        v->m_commitHits = 0;
        v->m_commitEditor = NULL;
        XAbstractItemView_commitData((XAbstractItemView*)v, editor);
        XQ_EQ_I64(v->m_commitHits, 1);        /* 派生覆写被调到（一次）。 */
        XQ_CHECK(v->m_commitEditor == editor);
        XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "slot"); /* 基类回落落库。 */
        v->m_closeHits = 0;
        v->m_closeEditor = NULL;
        v->m_closeHint = -1;
        XAbstractItemView_closeEditor((XAbstractItemView*)v, editor,
                                      XItemDelegateEndEditHint_NoHint);
        XQ_EQ_I64(v->m_closeHits, 1);         /* 派生覆写被调到（一次）。 */
        XQ_CHECK(v->m_closeEditor == editor);
        XQ_EQ_I64(v->m_closeHint, XItemDelegateEndEditHint_NoHint);
        XQ_CHECK(v->m_base.m_editor == NULL); /* 基类回落：会话已清。 */
        XQ_CHECK(!XAbstractItemView_isEditing((XAbstractItemView*)v));
        XQ_CHECK(XWidget_isHidden(editor));   /* 基类回落：编辑器已 hide。 */
    }

    /* (b) updateEditorGeometries：开持久编辑器 → 收缩模型维度使该格索引
       消失。派生覆写命中一次；**基类回落**的证据 = 该编辑器按 Qt
       editorsToRelease 分支收回（摘槽 + hide + destroyEditor，
       qabstractitemview.cpp:2828-2872；被删行/列的持久编辑器由
       rowsAboutToBeRemoved :3535-3569 / columnsAboutToBeRemoved :3606-3644
       同口径收回）。收回后**不复活**——Qt 已把条目从 editorIndexHash
       摘除，恢复维度也不重建。注：setDimension 会发结构信号 ⇒ 视图内部
       已调过一次本槽，故每次**测量前清零计数器**，只数显式调用的那一次。 */
    XAbstractItemModel_setDimension(m, 3, 2);
    XAbstractItemView_openPersistentEditor((XAbstractItemView*)v, 2, 1);
    XQ_REQUIRE(XAbstractItemView_isPersistentEditorOpen((XAbstractItemView*)v,
                                                        2, 1));
    {
        XLineEdit* pe = xqAiv_findShownEditor((const XWidget*)v);
        XQ_REQUIRE(pe != NULL);
        XQ_CHECK(!XWidget_isHidden((XWidget*)pe));
        XAbstractItemModel_setDimension(m, 1, 1); /* (2,1) 索引消失。 */
        XQ_CHECK(!XAbstractItemView_isPersistentEditorOpen(
            (XAbstractItemView*)v, 2, 1));      /* 基类回落：收回。 */
        XQ_CHECK(XWidget_isHidden((XWidget*)pe));
        v->m_geometriesHits = 0;
        XAbstractItemView_updateEditorGeometries((XAbstractItemView*)v);
        XQ_EQ_I64(v->m_geometriesHits, 1);    /* 派生覆写被调到（一次）。 */
        XQ_CHECK(!XAbstractItemView_isPersistentEditorOpen(
            (XAbstractItemView*)v, 2, 1));      /* 基类回落：已收回。 */
        XAbstractItemModel_setDimension(m, 3, 2); /* 恢复维度 ⇒ 不复活。 */
        v->m_geometriesHits = 0;
        XAbstractItemView_updateEditorGeometries((XAbstractItemView*)v);
        XQ_EQ_I64(v->m_geometriesHits, 1);
        XQ_CHECK(!XAbstractItemView_isPersistentEditorOpen(
            (XAbstractItemView*)v, 2, 1));
        XQ_CHECK(xqAiv_findShownEditor((const XWidget*)v) == NULL);
        /* 排空延迟删除（destroyEditor = deleteLater）。 */
        XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
        XAbstractItemView_closePersistentEditor((XAbstractItemView*)v, 2, 1);
    }

#if XSTYLE_ON
    /* (c) initViewItemOption：派生覆写命中一次；**基类回落**的证据 =
       选项被填进视图 iconSize 的 decorationSize（Qt
       qabstractitemview.cpp:3901 口径；派生覆写在回落之后读到的装饰宽
       也应为 24）。 */
    {
        XStyleOptionViewItem opt;
        XAbstractItemView_setIconSize((XAbstractItemView*)v, 24, 28);
        XStyleOptionViewItem_init(&opt, XStyleCE_ItemViewItem);
        v->m_optionHits = 0;
        v->m_optionDecoW = -1;
        XAbstractItemView_initViewItemOption_base((XAbstractItemView*)v, &opt);
        XQ_EQ_I64(v->m_optionHits, 1);       /* 派生覆写被调到（一次）。 */
        XQ_EQ_I64(v->m_optionDecoW, 24);     /* 基类回落已填（回落之后读）。 */
        XQ_EQ_I64(opt.m_decorationSize.width, 24);  /* 基类回落：填尺寸。 */
        XQ_EQ_I64(opt.m_decorationSize.height, 28);
        XQ_EQ_I64(opt.m_textElideMode, v->m_base.m_textElideMode);
    }
#endif /* XSTYLE_ON */

    /* (d) verticalScrollbarValueChanged：派生覆写命中一次且收到 value 实参；
       **基类回落**的证据 = 滚到底（value==maximum）且 canFetchMore 时
       fetchMore 真被取了一批行（Qt qabstractitemview.cpp:2890-2895）。 */
    {
        XQFetchModel fm;
        XScrollBar* vbar;
        xqFetchModel_init(&fm, 50, 1, 10, 80);
        XAbstractItemView_setModel_base((XAbstractItemView*)v, &fm.m_base);
        vbar = XAbstractScrollArea_verticalScrollBar((XAbstractScrollArea*)v);
        XQ_REQUIRE(vbar != NULL);
        XScrollBar_setRange(vbar, 0, 1000);
        /* 未到底：派生被调、基类不取数。 */
        XScrollBar_setValue(vbar, 500); /* 信号路径会调一次本槽（先污染）。 */
        v->m_vscrollHits = 0;
        v->m_vscrollValue = -1;
        XAbstractItemView_verticalScrollbarValueChanged((XAbstractItemView*)v,
                                                        500);
        XQ_EQ_I64(v->m_vscrollHits, 1);      /* 派生覆写被调到（一次）。 */
        XQ_EQ_I64(v->m_vscrollValue, 500);   /* 实参原样到达派生。 */
        XQ_EQ_I64(fm.m_fetchHits, 0);        /* 基类回落：未到底不取。 */
        /* 到底：派生被调一次 + 基类回落取一批（+10 行，50→60）。 */
        XScrollBar_setValue(vbar, 900);
        v->m_vscrollHits = 0;
        v->m_vscrollValue = -1;
        XAbstractItemView_verticalScrollbarValueChanged((XAbstractItemView*)v,
                                                        1000);
        XQ_EQ_I64(v->m_vscrollHits, 1);
        XQ_EQ_I64(v->m_vscrollValue, 1000);
        XQ_EQ_I64(fm.m_fetchHits, 1);        /* 基类回落：滚到底取数。 */
        XQ_EQ_I64(XAbstractItemModel_rowCount(&fm.m_base), 60);
        /* 栈上探针模型先摘链再析构（视图不得留下指向已析构模型的借用
           指针——夹具卫生，同 scrollToBottomFetchesMore 的收尾口径）。 */
        XAbstractItemView_setModel_base((XAbstractItemView*)v, NULL);
        XClassDeinit((XClass*)&fm);
    }

    /* (e) selectionCommand（上一批 2026-11-24 M1 只锁了「槽已挂表」——
       本批补派生覆写 + 回落锁）：MultiSelection 下基类缺省返回
       Toggle|behaviorFlags（SelectItems ⇒ 仅 Toggle）；派生覆写命中一次且
       收到坐标。 */
    XAbstractItemView_setSelectionMode((XAbstractItemView*)v,
                                       XAbstractItemViewSelectionMode_MultiSelection);
    {
        int cmd;
        v->m_selCmdHits = 0;
        v->m_selCmdRow = -1;
        v->m_selCmdCol = -1;
        cmd = XAbstractItemView_selectionCommand((const XAbstractItemView*)v,
                                                 1, 0);
        XQ_EQ_I64(v->m_selCmdHits, 1);       /* 派生覆写被调到（一次）。 */
        XQ_EQ_I64(v->m_selCmdRow, 1);
        XQ_EQ_I64(v->m_selCmdCol, 0);
        XQ_EQ_I64(cmd, XItemSelectionModelSelectionFlag_Toggle); /* 基类回落。 */
    }

    XClassDelete((XClass*)v); /* 〔2026-11-27 view-base〕视图不再删外部选择模型
                                 （sm 是借用的外部入参）⇒ 下一行由测试自删。 */
    XClassDelete((XClass*)sm); /* 外部选择模型：调用方负责（Qt qabstractitemview.cpp:
                                  782-786 文档口径）。 */
    XClassDelete((XClass*)m); /* 模型为借用（setModel 不接管），测试自删。 */
}

/* ============ B1：选择/编辑器关联钩子（2026-11-25） ============ */

/**
 * @brief      B1 三个关联钩子槽（currentChanged / selectionChanged /
 *             editorDestroyed）**派生覆写生效 + 缺省行为**双锁。
 * @details    对标 Qt 6.8：
 *             - `QAbstractItemView::currentChanged(current, previous)`
 *               （qabstractitemview.h:222 protected virtual；Qt 缺省
 *               qabstractitemview.cpp:3808-3859）；
 *             - `selectionChanged(selected, deselected)`（:221；缺省
 *               :3791-3800）；
 *             - `editorDestroyed(QObject*)`（:232；缺省 :3054-3062）。
 *             **接线真值**（Qt 原文）：选择模型的 currentChanged/
 *             selectionChanged 信号 → 视图虚槽（qabstractitemview.cpp:
 *             819-823 的 connect，disconnect 在 :813-814）；编辑器
 *             destroyed 信号 → editorDestroyed（:4488 / :4627）。本用例
 *             因此**不直接调公开入口**走完全程，而是：
 *             ① 槽已注册（能力面）；
 *             ② 真信号链：`setCurrentIndex` 换当前项 ⇒ 派生 currentChanged
 *                命中一次且四参正确；**同值重设不再命中**（信号只在真变化
 *                时发射 ⇒ 「同值不调」）；选择变化 ⇒ 派生 selectionChanged
 *                命中；编辑器被外部析构 ⇒ 派生 editorDestroyed 命中；
 *             ③ 回落一次以**基类副作用**为证：currentChanged 回落把上一格
 *                瞬时编辑器提交进模型并关闭（Qt :3822-3828）；editorDestroyed
 *                回落清会话（Qt :3054-3062）；
 *             ④ **缺省行为**在裸 XAbstractItemView 上逐条锁：currentChanged
 *                缺省提交/关闭、selectionChanged 缺省不动选区、editorDestroyed
 *                缺省清会话。
 */
XQ_TEST(XAbstractItemView, selectionAndEditorSlots)
{
    XQSlotView* v = XQSlotView_create();
    XAbstractItemModel* m = XAbstractItemModel_create();
    XQ_REQUIRE(v != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 3, 3);
    XAbstractItemView_setModel_base((XAbstractItemView*)v, m);
    XAbstractItemView_setItemsEditable((XAbstractItemView*)v, true);
    XAbstractItemModel_setData_2(m, 1, 1, "m11");
    /* 〔2026-12-03 Qt 6.8 对齐〕setModel 会新建并换挂选择模型 ⇒ 换挂本身按
     * qabstractitemview.cpp:824-826 回调一次 selectionChanged/currentChanged；
     * 本用例从**操作触发**处开始计数，先清零换挂那一次。 */
    v->m_curHits = 0;
    v->m_selChgHits = 0;
    v->m_edDestroyHits = 0;

    /* ① 槽已注册（能力面：派生可覆写）。按**真实函数指针类型**取槽再与
       NULL 比较（`bool` 强转只取低字节，低字节为 0 的函数会假"未注册"）。 */
    XQ_CHECK(XClassGetVirtualFunc(
                 v, EXAbstractItemView_CurrentChanged,
                 void (*)(XAbstractItemView*, int, int, int, int)) != NULL);
    XQ_CHECK(XClassGetVirtualFunc(
                 v, EXAbstractItemView_SelectionChanged,
                 void (*)(XAbstractItemView*)) != NULL);
    XQ_CHECK(XClassGetVirtualFunc(
                 v, EXAbstractItemView_EditorDestroyed,
                 void (*)(XAbstractItemView*, void*)) != NULL);

    /* ② currentChanged：真信号链 + 同值不调 + 四参正确。 */
    XAbstractItemView_setCurrentIndex((XAbstractItemView*)v, 0, 0);
    XQ_EQ_I64(v->m_curHits, 1);
    XQ_EQ_I64(v->m_curCurRow, 0);
    XQ_EQ_I64(v->m_curCurCol, 0);
    XQ_EQ_I64(v->m_curPrevRow, -1); /* 初值无当前索引 ⇒ 旧索引无效。 */
    XQ_EQ_I64(v->m_curPrevCol, -1);
    XAbstractItemView_setCurrentIndex((XAbstractItemView*)v, 0, 0); /* 同值。 */
    XQ_EQ_I64(v->m_curHits, 1); /* 信号未发射 ⇒ 槽未调（同值不调）。 */
    XAbstractItemView_setCurrentIndex((XAbstractItemView*)v, 1, 1);
    XQ_EQ_I64(v->m_curHits, 2);
    XQ_EQ_I64(v->m_curCurRow, 1);
    XQ_EQ_I64(v->m_curCurCol, 1);
    XQ_EQ_I64(v->m_curPrevRow, 0);
    XQ_EQ_I64(v->m_curPrevCol, 0);

    /* ③ selectionChanged：真信号链（选择模型真变化才发射）。 */
    {
        int hits0 = v->m_selChgHits;
        XQ_CHECK(XItemSelectionModel_select(v->m_base.m_selectionModel, 2, 2,
                                            XItemSelectionModelSelectionFlag_Select));
        XQ_CHECK_MSG(v->m_selChgHits > hits0,
                     "选择真变化后派生 selectionChanged 未命中（%d→%d）",
                     hits0, v->m_selChgHits);
    }

    /* ④ currentChanged 回落一次（基类副作用）：编辑 (1,1) ⇒ 换到 (2,1)
       触发缺省：上一格瞬时编辑器先提交（模型落 "edited"）再按「行变了」
       用 SubmitModelCache 关闭。 */
    XQ_CHECK(XAbstractItemView_edit((XAbstractItemView*)v, 1, 1));
    XQ_REQUIRE(v->m_base.m_editor != NULL);
    {
        XWidget* editor = v->m_base.m_editor;
        int hits0 = v->m_curHits;
        XLineEdit_setText((XLineEdit*)editor, "edited");
        XAbstractItemView_setCurrentIndex((XAbstractItemView*)v, 2, 1);
        XQ_EQ_I64(v->m_curHits, hits0 + 1); /* 派生覆写被调到（一次）。 */
        XQ_EQ_I64(v->m_curCurRow, 2);
        XQ_EQ_I64(v->m_curPrevRow, 1);
        XQ_EQ_STR(XAbstractItemModel_data_2(m, 1, 1), "edited"); /* 回落落库。 */
        XQ_CHECK(v->m_base.m_editor == NULL); /* 回落按 Submit 分支关闭。 */
        XQ_CHECK(XWidget_isHidden(editor));
    }

    /* ⑤ editorDestroyed：真 destroyed 信号链 + 回落清会话。 */
    XQ_CHECK(XAbstractItemView_edit((XAbstractItemView*)v, 0, 1));
    XQ_REQUIRE(v->m_base.m_editor != NULL);
    {
        XWidget* editor = v->m_base.m_editor;
        v->m_edDestroyHits = 0;
        v->m_edDestroyArg = NULL;
        XClassDelete((XClass*)editor); /* 外部直接析构编辑器（契约允许）。 */
        XQ_EQ_I64(v->m_edDestroyHits, 1); /* 派生覆写被调到（一次）。 */
        XQ_CHECK(v->m_edDestroyArg == (void*)editor);
        XQ_CHECK(v->m_base.m_editor == NULL); /* 基类回落：会话已清。 */
        XQ_CHECK(!XAbstractItemView_isEditing((XAbstractItemView*)v));
        XQ_CHECK(!XAbstractItemView_isEditing((XAbstractItemView*)v));
    }

    XClassDelete((XClass*)v);
    XClassDelete((XClass*)m);
}

/**
 * @brief      B1 三个关联钩子的**基类缺省**行为（裸 XAbstractItemView）。
 * @details    Qt 缺省口径：`currentChanged` 提交并关闭上一格瞬时编辑器
 *             （qabstractitemview.cpp:3822-3828；行变化 SubmitModelCache /
 *             同行 NoHint）；`selectionChanged` 只做视口失效、**不动选区**
 *             （:3791-3800）；`editorDestroyed` 摘除编辑器并清会话
 *             （:3054-3062）。三者直接用公开入口调（不经信号），确保「没
 *             覆写时也有行为」这一条被独立锁住。
 */
XQ_TEST(XAbstractItemView, selectionAndEditorSlotDefaults)
{
    XAbstractItemView* v = XAbstractItemView_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    int sel0;
    XQ_REQUIRE(v != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 3, 3);
    XAbstractItemModel_setData_2(m, 0, 0, "a");
    XAbstractItemView_setModel_base(v, m);
    XAbstractItemView_setItemsEditable(v, true);

    /* ① currentChanged 缺省：提交 + 关闭上一格瞬时编辑器（行变化分支）。 */
    XAbstractItemView_setCurrentIndex(v, 0, 0);
    XQ_CHECK(XAbstractItemView_edit(v, 0, 0));
    XQ_REQUIRE(v->m_editor != NULL);
    {
        XWidget* editor = v->m_editor;
        XLineEdit_setText((XLineEdit*)editor, "b");
        XAbstractItemView_currentChanged_base(v, 1, 0, 0, 0);
        XQ_EQ_STR(XAbstractItemModel_data_2(m, 0, 0), "b");
        XQ_CHECK(v->m_editor == NULL);
        XQ_CHECK(XWidget_isHidden(editor));
    }
    /* ② selectionChanged 缺省：不动选区（只请求视口失效）。 */
    XQ_CHECK(XItemSelectionModel_select(v->m_selectionModel, 1, 1,
                                        XItemSelectionModelSelectionFlag_Select));
    sel0 = XItemSelectionModel_selectedCount(v->m_selectionModel);
    XQ_CHECK(sel0 > 0);
    XAbstractItemView_selectionChanged_base(v);
    XQ_EQ_I64(XItemSelectionModel_selectedCount(v->m_selectionModel), sel0);
    /* ③ editorDestroyed 缺省：外部析构编辑器 ⇒ 会话被清、无悬空。 */
    XQ_CHECK(XAbstractItemView_edit(v, 2, 2));
    XQ_REQUIRE(v->m_editor != NULL);
    XAbstractItemView_editorDestroyed_base(v, (void*)v->m_editor);
    XQ_CHECK(v->m_editor == NULL);
    XQ_CHECK(!XAbstractItemView_isEditing(v));

    XClassDelete((XClass*)v);
    /* 模型为借用（setModel 不接管），测试自删。 */
    XClassDelete((XClass*)m);
}

/* ============ B2：数据/几何刷新槽（2026-11-25） ============ */

/**
 * @brief      B2 两个刷新槽（updateEditorData / updateGeometries）**派生
 *             覆写生效 + 缺省行为**双锁。
 * @details    对标 Qt 6.8：
 *             - `QAbstractItemView::updateEditorData()`（qabstractitemview.h:
 *               223 protected virtual；Qt 缺省 qabstractitemview.cpp:2818-2822
 *               → private :4502-4530 逐编辑器 setEditorData）；
 *             - `QAbstractItemView::updateGeometries()`（:225 public slot/
 *               virtual；Qt 缺省 :2879-2884 = updateEditorGeometries() +
 *               fetchMore 定时器 + d->updateGeometry()；本库只落第一件）。
 *             **updateEditorData 的隔离证明**：dataChanged 路径按本仓
 *             2026-11-24 V5 口径只刷**持久**编辑器（helper 传
 *             includeTransient=false）⇒ 用**瞬时**编辑器的文本来证明
 *             updateEditorData 全量路径真的刷新了编辑器（模型改值后
 *             dataChanged 不会碰瞬时编辑器，文本仍是旧值；调本入口才变新值）。
 *             **updateGeometries 的证明**：缺省转 updateEditorGeometries ⇒
 *             收缩模型维度后持久编辑器被 hide；派生覆写命中一次。
 */
XQ_TEST(XAbstractItemView, editorDataAndGeometrySlots)
{
    XQSlotView* v = XQSlotView_create();
    XAbstractItemModel* m = XAbstractItemModel_create();
    XQ_REQUIRE(v != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 3, 3);
    XAbstractItemView_setModel_base((XAbstractItemView*)v, m);
    XAbstractItemView_setItemsEditable((XAbstractItemView*)v, true);

    /* ① 槽已注册（真实函数指针类型取槽再与 NULL 比较）。 */
    XQ_CHECK(XClassGetVirtualFunc(
                 v, EXAbstractItemView_UpdateEditorData,
                 void (*)(XAbstractItemView*)) != NULL);
    XQ_CHECK(XClassGetVirtualFunc(
                 v, EXAbstractItemView_UpdateGeometries,
                 void (*)(XAbstractItemView*)) != NULL);

    /* ② updateEditorData 缺省：瞬时编辑器数据被重新装载。**口径订正
       （2026-11-25 终审）**：Qt 的 dataChanged → 私有 updateEditorData
       对瞬时与持久编辑器都会 setEditorData（只跳过 isStatic=setIndexWidget
       的静态条目控件），本仓此前 includeTransient=false 是反方向偏差；
       已改为 true ⇒ dataChanged 路径也刷新瞬时编辑器。 */
    XAbstractItemModel_setData_2(m, 0, 0, "old");
    XAbstractItemView_setCurrentIndex((XAbstractItemView*)v, 0, 0);
    XQ_CHECK(XAbstractItemView_edit((XAbstractItemView*)v, 0, 0));
    XQ_REQUIRE(v->m_base.m_editor != NULL);
    XQ_EQ_STR(XLineEdit_text((XLineEdit*)v->m_base.m_editor), "old");
    XAbstractItemModel_setData_2(m, 0, 0, "new"); /* dataChanged 路径。 */
    XQ_EQ_STR(XLineEdit_text((XLineEdit*)v->m_base.m_editor), "new");
    v->m_updDataHits = 0;
    XAbstractItemView_updateEditorData_base((XAbstractItemView*)v);
    XQ_EQ_I64(v->m_updDataHits, 1);                      /* 派生被调到一次。 */
    XQ_EQ_STR(XLineEdit_text((XLineEdit*)v->m_base.m_editor), "new"); /* 回落。 */
    XAbstractItemView_closeEditor((XAbstractItemView*)v, v->m_base.m_editor,
                                  XItemDelegateEndEditHint_RevertModelCache);

    /* ③ updateGeometries 缺省：收缩模型维度 ⇒ 持久编辑器按 Qt
       editorsToRelease 分支收回（缺省内部调 updateEditorGeometries 的直接
       证据，qabstractitemview.cpp:2828-2872）；恢复维度 ⇒ 不复活
       （editorIndexHash 已摘除）。 */
    XAbstractItemModel_setDimension(m, 3, 3);
    XAbstractItemView_openPersistentEditor((XAbstractItemView*)v, 2, 2);
    XQ_REQUIRE(XAbstractItemView_isPersistentEditorOpen((XAbstractItemView*)v,
                                                        2, 2));
    {
        XLineEdit* pe = xqAiv_findShownEditor((const XWidget*)v);
        XQ_REQUIRE(pe != NULL);
        XQ_CHECK(!XWidget_isHidden((XWidget*)pe));
        XAbstractItemModel_setDimension(m, 1, 1); /* (2,2) 索引消失。 */
        XQ_CHECK(!XAbstractItemView_isPersistentEditorOpen(
            (XAbstractItemView*)v, 2, 2));       /* 已收回。 */
        XQ_CHECK(XWidget_isHidden((XWidget*)pe));
        v->m_updGeomHits = 0;
        XAbstractItemView_updateGeometries_base((XAbstractItemView*)v);
        XQ_EQ_I64(v->m_updGeomHits, 1);                  /* 派生被调到一次。 */
        XQ_CHECK(!XAbstractItemView_isPersistentEditorOpen(
            (XAbstractItemView*)v, 2, 2));       /* 回落：收回后不复活。 */
        XAbstractItemModel_setDimension(m, 3, 3);
        v->m_updGeomHits = 0;
        XAbstractItemView_updateGeometries_base((XAbstractItemView*)v);
        XQ_EQ_I64(v->m_updGeomHits, 1);
        XQ_CHECK(!XAbstractItemView_isPersistentEditorOpen(
            (XAbstractItemView*)v, 2, 2));
        XQ_CHECK(xqAiv_findShownEditor((const XWidget*)v) == NULL);
        /* 排空延迟删除（destroyEditor = deleteLater）。 */
        XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
        XAbstractItemView_closePersistentEditor((XAbstractItemView*)v, 2, 2);
    }

    /* ④ doItemsLayout 缺省经虚槽调 updateGeometries（Qt :1258-1264 结构）：
       派生 correct 命中计数应随 doItemsLayout 增加。 */
    {
        int hits0 = v->m_updGeomHits;
        XAbstractItemView_doItemsLayout((XAbstractItemView*)v);
        XQ_CHECK_MSG(v->m_updGeomHits > hits0,
                     "doItemsLayout 未经 updateGeometries 虚槽（%d→%d）",
                     hits0, v->m_updGeomHits);
    }

    XClassDelete((XClass*)v);
    XClassDelete((XClass*)m); /* 模型为借用（setModel 不接管），测试自删。 */
}

/* ============ B8②③：dataChanged roles 分发 + 行删除前置迁移（2026-12-08） ==== */

/**
 * @brief      B8② dataChanged 虚槽 + roles 差异化闸双锁（台账 §六「仍缺
 *             视图 3 条」之 dataChanged（roles 载荷分发））。
 * @details    对标 Qt 6.8：QAbstractItemView::dataChanged 是 public slot/
 *             virtual（qabstractitemview.h:217），模型信号直连本虚槽
 *             （qabstractitemview.cpp:731）；Qt 基类本体 Q_UNUSED(roles)
 *             （qabstractitemview.cpp:3412），roles 的真实消费方是
 *             QHeaderView::dataChanged 的段尺寸闸（qheaderview.cpp:
 *             3089-3119，roles 空才全量、否则只认尺寸相关角色）。
 *             本库落法：① roles 经解码薄壳进虚槽 ⇒ 派生覆写可见（分发
 *             通道）；② 基类缺省按「可视/不可视」二分（可视 =
 *             Display/Decoration/Edit/Font/Alignment/Background/
 *             Foreground/CheckState/SizeHint/UserRole+ 与未知位；仅
 *             ToolTip/StatusTip/WhatsThis ⇒ 整槽跳过）。
 *             本用例锁：① 两虚槽已注册；② 模型信号链把 roles 原样送进
 *             派生覆写（setData 的 roles = Display|Edit = 0x5）；③
 *             DisplayRole 单独触发区间失效（visualRect 两角命中）；④
 *             CheckStateRole 单独同样触发；④b DecorationRole 单独同样
 *             触发（任务书点名三角色逐个显式锁）；⑤ 纯不可视角色（0x38）
 *             整槽跳过——通道照常送达派生但基类不失效（差异化）；⑥
 *             roles=0（未指明 = 全部角色）保持全量既有语义。
 */
XQ_TEST(XAbstractItemView, dataChangedRolesDistribution)
{
    XQSlotView* v = XQSlotView_create();
    XAbstractItemModel* m = XAbstractItemModel_create();
    XQ_REQUIRE(v != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 3, 3);
    XAbstractItemView_setModel_base((XAbstractItemView*)v, m);

    /* ① 两虚槽已注册（分发通道就位）。 */
    XQ_CHECK(XClassGetVirtualFunc(
                 v, EXAbstractItemView_DataChanged,
                 void (*)(XAbstractItemView*, int, int, int, int, int)) !=
             NULL);
    XQ_CHECK(XClassGetVirtualFunc(
                 v, EXAbstractItemView_RowsAboutToBeRemoved,
                 void (*)(XAbstractItemView*, int, int)) != NULL);

    /* ② 模型写值 ⇒ dataChanged 信号 ⇒ 解码薄壳 ⇒ 派生覆写：roles 原样
     *    透传（模型 setData 的 roles 位掩码 = Display|Edit = 0x5）。 */
    XAbstractItemModel_setData_2(m, 1, 1, "a");
    XQ_EQ_I64(v->m_dataChgHits, 1);
    XQ_EQ_I64(v->m_dataChgRoles, 0x5);

    /* ③ DisplayRole（可视）：区间失效通路命中（基类缺省查两角 visualRect）。 */
    v->m_visRectHits = 0;
    (void)XAbstractItemModel_dataChanged_signal(m, 0, 0, 0, 0, (1 << 0));
    XQ_EQ_I64(v->m_dataChgHits, 2);
    XQ_EQ_I64(v->m_visRectHits, 2);

    /* ④ CheckStateRole 单独（可视）：同样触发区间失效。 */
    v->m_visRectHits = 0;
    (void)XAbstractItemModel_dataChanged_signal(m, 2, 2, 2, 2, (1 << 10));
    XQ_EQ_I64(v->m_dataChgHits, 3);
    XQ_EQ_I64(v->m_visRectHits, 2);

    /* 〔B8② 补锁 2026-12-08〕DecorationRole（可视）：任务书点名三角色
     *    （Display/Decoration/CheckState）逐个显式锁——同样触发区间失效。 */
    v->m_visRectHits = 0;
    (void)XAbstractItemModel_dataChanged_signal(m, 1, 0, 1, 0, (1 << 1));
    XQ_EQ_I64(v->m_dataChgHits, 4);
    XQ_EQ_I64(v->m_visRectHits, 2);

    /* ⑤ 纯不可视角色（ToolTip|StatusTip|WhatsThis = 0x38）：整槽跳过——
     *    通道照常送达派生（命中 +1），基类缺省不失效（visualRect 0 命中）。 */
    v->m_visRectHits = 0;
    (void)XAbstractItemModel_dataChanged_signal(
        m, 0, 0, 0, 0, (1 << 3) | (1 << 4) | (1 << 5));
    XQ_EQ_I64(v->m_dataChgHits, 5);
    XQ_EQ_I64(v->m_dataChgRoles, 0x38);
    XQ_EQ_I64(v->m_visRectHits, 0);

    /* ⑥ roles = 0（未指明 = 全部角色）：全量既有语义（区间失效照旧）。 */
    v->m_visRectHits = 0;
    (void)XAbstractItemModel_dataChanged_signal(m, 0, 0, 0, 0, 0);
    XQ_EQ_I64(v->m_dataChgHits, 6);
    XQ_EQ_I64(v->m_visRectHits, 2);

    XClassDelete((XClass*)v);
    XClassDelete((XClass*)m);
}

/**
 * @brief      B8③ rowsAboutToBeRemoved 接线 + 单选当前项迁移锁（台账 §六
 *             「仍缺视图 3 条」之 rowsAboutToBeRemoved）。
 * @details    对标 Qt 6.8 QAbstractItemView::rowsAboutToBeRemoved
 *             （qabstractitemview.cpp:3480-3565，信号直连 :738-739）：
 *             SingleSelection 且当前项在删除块内 ⇒ 删前迁移（向后/向前找
 *             可见+启用行；删空 ⇒ 清空），迁移走 setCurrentIndex(next)
 *             （:3536 → :1098-1106）：**同步选择模型当前索引 + 按
 *             selectionCommand 清选/选中目标 + 发射 currentChanged**；
 *             选择模型自身还在 rowsAboutToBeRemoved 里迁移 current 并
 *             剔除被删区间（qitemselectionmodel.cpp:646-707）。载荷是
 *             **删前**闭区间。
 *             本库 m_currentRow 是平面 int（无持久索引）⇒ 迁移目标按
 *             删后坐标系落位：探测到的删前行号位于块后时平移 −块长
 *             （Qt 由持久索引机制自动完成同一映射）。
 *             本用例锁（〔2026-12-09 返修〕每条都能判别「旧实现只写视图
 *             镜像」与「迁移体/SingleSelection 闸被删」）：
 *             ① 信号链送达派生覆写（闭区间透传）；
 *             ② **非块首当前行**（5 行、current=2、删 [1,2]）⇒ 视图
 *                当前项落删后 1（旧 rowsRemoved 钳位会留在 2）、选择
 *                模型当前索引同落 1（旧实现停在已删行 2）、迁移目标被
 *                选中/旧选区不残留、currentChanged 恰一次（载荷为删前
 *                next=3/prev=2）、锚点随平移落 1；
 *             ③ 删空 ⇒ 视图与选择模型当前索引都清空、选区清空；
 *             ④ 删尾块 ⇒ 向前探到块前一行（并锁选择模型同步与
 *                currentChanged——旧钳位虽也落 1，但这些不成立）；
 *             ⑤ 扩展选择模式：块内当前项不由视图迁移（Qt :3488 闸），
 *                选择模型按 start-1 迁到 0（Qt :649-664）。若闸被删，
 *                视图会按 Single 口径选块后行 4 → 删后 2 ⇒ 断言 0 可判别；
 *             ⑥ 扩展模式选区裁剪/平移：块内选中格剔除、块后行整体上移；
 *             ⑦ 删除块上的会话编辑器随块收回（当前项在块外 ⇒ 既有
 *                刷新槽与 currentChanged 都不收，只有本槽收）；
 *             ⑧ 选择模型**脱离视图**也处理行删除（外挂模型同样迁移
 *                current/裁剪选区）。
 */
XQ_TEST(XAbstractItemView, rowsAboutToBeRemovedMovesCurrent)
{
    XQSlotView* v = XQSlotView_create();
    XAbstractItemModel* m = XAbstractItemModel_create();
    XItemSelectionModel* sm;
    XQ_REQUIRE(v != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 5, 2);
    XAbstractItemView_setModel_base((XAbstractItemView*)v, m);
    sm = XAbstractItemView_selectionModel((XAbstractItemView*)v);
    XQ_REQUIRE(sm != NULL);
    XAbstractItemView_setSelectionMode(
        (XAbstractItemView*)v,
        (int)XAbstractItemViewSelectionMode_SingleSelection);

    /* ①+② 信号链 + 非块首当前行迁移。5 行、current=2、删 [1,2]：
     *     向后探得删前行 3（原 last+1）⇒ 删后 3−2=1。旧实现直写镜像
     *     （1）但选择模型 current 仍 2、选区仍在第 2 行且没有
     *     currentChanged；旧 rowsRemoved 钳位（2 < 新行数 3）也会把
     *     镜像留 2 ⇒ 本段对「迁移体整段删掉」可判别。 */
    XAbstractItemView_setCurrentIndex((XAbstractItemView*)v, 2, 0);
    v->m_curHits = 0;
    v->m_curCurRow = -9;
    v->m_curPrevRow = -9;
    XQ_REQUIRE(XAbstractItemModel_removeRows(m, 1, 2));
    XQ_EQ_I64(v->m_rabrHits, 1);
    XQ_EQ_I64(v->m_rabrFirst, 1);
    XQ_EQ_I64(v->m_rabrLast, 2);
    XQ_EQ_I64(v->m_base.m_currentRow, 1);
    XQ_EQ_I64(v->m_base.m_currentColumn, 0);
    {
        int smRow = -9;
        int smCol = -9;
        XQ_CHECK_MSG(XItemSelectionModel_currentIndex(sm, &smRow, &smCol),
                     "删除块含当前行后选择模型当前索引应有值");
        XQ_EQ_I64(smRow, 1);
        XQ_EQ_I64(smCol, 0);
        XQ_CHECK_MSG(XItemSelectionModel_isSelected(sm, 1, 0),
                     "迁移目标应被 ClearAndSelect 选中（Qt :3536→:1098-1106）");
        XQ_CHECK_MSG(!XItemSelectionModel_isSelected(sm, 2, 0),
                     "已删行的旧选区不得残留（删后第 2 行是原第 4 行）");
    }
    /* currentChanged 恰一次，载荷为删前 next=3 / prev=2（Qt setCurrentIndex
     * 在 aboutTo 时刻拿到的是删前索引；删后由持久索引/平面平移跟随）。 */
    XQ_EQ_I64(v->m_curHits, 1);
    XQ_EQ_I64(v->m_curCurRow, 3);
    XQ_EQ_I64(v->m_curCurCol, 0);
    XQ_EQ_I64(v->m_curPrevRow, 2);
    XQ_EQ_I64(v->m_curPrevCol, 0);
    /* 锚点随当前项平移（Qt currentSelectionStartIndex 是持久索引）。 */
    XQ_EQ_I64(v->m_base.m_selectionAnchorRow, 1);
    XQ_EQ_I64(v->m_base.m_selectionAnchorCol, 0);

    /* ③ 删空：视图与选择模型当前索引都清空、选区清空
     *    （Qt 扁平模型由选择模型置无效 + 剔除选区，本库等价收口）。 */
    XAbstractItemView_setCurrentIndex((XAbstractItemView*)v, 0, 0);
    v->m_curHits = 0;
    XQ_REQUIRE(XAbstractItemModel_removeRows(m, 0, 3));
    XQ_EQ_I64(v->m_base.m_currentRow, -1);
    XQ_EQ_I64(v->m_base.m_currentColumn, -1);
    {
        int smRow = 0;
        int smCol = 0;
        XQ_CHECK(!XItemSelectionModel_currentIndex(sm, &smRow, &smCol));
        XQ_EQ_I64(smRow, -1);
        XQ_EQ_I64(smCol, -1);
        XQ_CHECK(!XItemSelectionModel_hasSelection(sm));
    }
    XQ_EQ_I64(v->m_curHits, 1);
    XQ_EQ_I64(v->m_curCurRow, -1);
    XQ_EQ_I64(v->m_curPrevRow, 0);

    /* ④ 删尾块：3 行、current=2 在块 [2,2] 内，向后无行 ⇒ 向前探到行 1
     *    （块前，删后坐标不变）。旧钳位也落 1，但旧实现不选中、不迁移
     *    选择模型、不发 currentChanged ⇒ 下列断言判别。 */
    XAbstractItemModel_setDimension(m, 3, 2);
    XAbstractItemView_setCurrentIndex((XAbstractItemView*)v, 2, 0);
    v->m_curHits = 0;
    XQ_REQUIRE(XAbstractItemModel_removeRows(m, 2, 1));
    XQ_EQ_I64(v->m_base.m_currentRow, 1);
    {
        int smRow = -9;
        int smCol = -9;
        XQ_CHECK(XItemSelectionModel_currentIndex(sm, &smRow, &smCol));
        XQ_EQ_I64(smRow, 1);
        XQ_EQ_I64(smCol, 0);
        XQ_CHECK(XItemSelectionModel_isSelected(sm, 1, 0));
    }
    XQ_EQ_I64(v->m_curHits, 1);
    XQ_EQ_I64(v->m_curCurRow, 1);
    XQ_EQ_I64(v->m_curPrevRow, 2);

    /* ⑤ 扩展选择模式：5 行、current=2 在块 [1,2] 内。
     *    - Qt 视图**不迁移**（:3488 闸）；选择模型按 start-1 迁到 0
     *      （qitemselectionmodel.cpp:649-664）⇒ 视图镜像/选择模型都是 0。
     *    - 若闸被删（视图按 Single 口径迁移）：向后探到行 3 ⇒ 删后 1，
     *      断言 0 立即红。 */
    XAbstractItemModel_setDimension(m, 5, 2);
    XAbstractItemView_setSelectionMode(
        (XAbstractItemView*)v,
        (int)XAbstractItemViewSelectionMode_ExtendedSelection);
    XAbstractItemView_setCurrentIndex((XAbstractItemView*)v, 2, 0);
    v->m_curHits = 0;
    XQ_REQUIRE(XAbstractItemModel_removeRows(m, 1, 2));
    XQ_EQ_I64(v->m_base.m_currentRow, 0);
    {
        int smRow = -9;
        int smCol = -9;
        XQ_CHECK(XItemSelectionModel_currentIndex(sm, &smRow, &smCol));
        XQ_EQ_I64(smRow, 0);
        XQ_EQ_I64(smCol, 0);
        XQ_CHECK(!XItemSelectionModel_hasSelection(sm));
    }
    XQ_EQ_I64(v->m_curHits, 1);
    XQ_EQ_I64(v->m_curCurRow, 0);
    XQ_EQ_I64(v->m_curPrevRow, 2);

    /* ⑥ 扩展模式选区裁剪/平移：6 行，选 (1,0)(2,1)(4,0)(5,1)，
     *    删 [1,2] ⇒ 块内两格剔除、块后两格上移：(4,0)→(2,0)、
     *    (5,1)→(3,1)。current 放块前 0（不迁移）。 */
    XAbstractItemModel_setDimension(m, 6, 2);
    XAbstractItemView_setCurrentIndex_2(
        (XAbstractItemView*)v, 0, 0,
        (int)XItemSelectionModelSelectionFlag_NoUpdate);
    XItemSelectionModel_clearSelection(sm);
    XQ_REQUIRE(XItemSelectionModel_select(
        sm, 1, 0, (int)XItemSelectionModelSelectionFlag_Select));
    XQ_REQUIRE(XItemSelectionModel_select(
        sm, 2, 1, (int)XItemSelectionModelSelectionFlag_Select));
    XQ_REQUIRE(XItemSelectionModel_select(
        sm, 4, 0, (int)XItemSelectionModelSelectionFlag_Select));
    XQ_REQUIRE(XItemSelectionModel_select(
        sm, 5, 1, (int)XItemSelectionModelSelectionFlag_Select));
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 4);
    XQ_REQUIRE(XAbstractItemModel_removeRows(m, 1, 2));
    XQ_EQ_I64(XItemSelectionModel_selectedCount(sm), 2);
    XQ_CHECK(!XItemSelectionModel_isSelected(sm, 1, 0)); /* 块内剔除。 */
    XQ_CHECK(!XItemSelectionModel_isSelected(sm, 2, 1)); /* 块内剔除。 */
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 2, 0));   /* 4−2。 */
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 3, 1));   /* 5−2。 */

    /* ⑦ 删除块上的会话编辑器随块收回：编辑行 0 ∈ 块 [0,0]，当前项 2 在
     *    块外 ⇒ currentChanged 不触发、删后行数 2 > 0 ⇒ 既有刷新槽的
     *    「越界收编」也不触发，只有本槽的随块收回生效。 */
    XAbstractItemModel_setDimension(m, 3, 2);
    XAbstractItemView_setItemsEditable((XAbstractItemView*)v, true);
    XAbstractItemView_setCurrentIndex((XAbstractItemView*)v, 2, 0);
    XQ_REQUIRE(XAbstractItemView_edit((XAbstractItemView*)v, 0, 0));
    XQ_REQUIRE(v->m_base.m_editor != NULL);
    v->m_curHits = 0;
    XQ_REQUIRE(XAbstractItemModel_removeRows(m, 0, 1));
    XQ_CHECK_MSG(v->m_base.m_editor == NULL,
                 "删除块上的会话编辑器应随块收回（Qt :3540-3564 对位）");
    XQ_EQ_I64(v->m_curHits, 0); /* 当前项不在块内 ⇒ 不走 currentChanged。 */
    {
        int smRow = -9;
        int smCol = -9;
        XQ_CHECK(XItemSelectionModel_currentIndex(sm, &smRow, &smCol));
        XQ_EQ_I64(smRow, 1); /* 块后当前行静默上移 2−1=1。 */
    }
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);

    /* ⑧ 选择模型脱离视图同样处理行删除（Qt QItemSelectionModel 自身
     *    接 rowsAboutToBeRemoved，qitemselectionmodel.cpp:578-580/646-707）。 */
    {
        XAbstractItemModel* m2 = XAbstractItemModel_create();
        XItemSelectionModel* sm2 = XItemSelectionModel_create();
        XQ_REQUIRE(m2 != NULL && sm2 != NULL);
        XAbstractItemModel_setDimension(m2, 5, 2);
        XItemSelectionModel_setModel(sm2, m2);
        g_aivCurHits = 0;
        XObject_connect((XObject*)sm2,
                        XSignal(XItemSelectionModel_currentChanged_signal),
                        (XObject*)sm2, xqAiv_currentChangedSlot,
                        XConnectionType_Direct);
        XItemSelectionModel_setCurrentIndex(
            sm2, 2, 1, (int)XItemSelectionModelSelectionFlag_ClearAndSelect);
        XQ_REQUIRE(XItemSelectionModel_select(
            sm2, 1, 0, (int)XItemSelectionModelSelectionFlag_Select));
        XQ_REQUIRE(XItemSelectionModel_select(
            sm2, 3, 0, (int)XItemSelectionModelSelectionFlag_Select));
        XQ_REQUIRE(XItemSelectionModel_select(
            sm2, 4, 1, (int)XItemSelectionModelSelectionFlag_Select));
        XQ_EQ_I64(XItemSelectionModel_selectedCount(sm2), 4);
        g_aivCurHits = 0;
        XQ_REQUIRE(XAbstractItemModel_removeRows(m2, 1, 2));
        {
            int smRow = -9;
            int smCol = -9;
            XQ_CHECK(XItemSelectionModel_currentIndex(sm2, &smRow, &smCol));
            XQ_EQ_I64(smRow, 0); /* start-1 优先（Qt :652-654）。 */
            XQ_EQ_I64(smCol, 1);
        }
        XQ_EQ_I64(g_aivCurHits, 1);
        XQ_EQ_I64(g_aivCurRow, 0);
        XQ_EQ_I64(g_aivCurCol, 1);
        XQ_EQ_I64(g_aivCurPrevRow, 2);
        XQ_EQ_I64(g_aivCurPrevCol, 1);
        XQ_EQ_I64(XItemSelectionModel_selectedCount(sm2), 2);
        XQ_CHECK(XItemSelectionModel_isSelected(sm2, 1, 0)); /* 3−2。 */
        XQ_CHECK(XItemSelectionModel_isSelected(sm2, 2, 1)); /* 4−2。 */
        XQ_CHECK(!XItemSelectionModel_isSelected(sm2, 0, 1)); /* 迁移不选。 */
        XClassDelete((XClass*)sm2);
        XClassDelete((XClass*)m2);
    }

    XClassDelete((XClass*)v);
    XClassDelete((XClass*)m);
}

/* ============ B3：滚动条动作槽（2026-11-25） ============ */

/**
 * @brief      B3 两个滚动条动作槽（verticalScrollbarAction /
 *             horizontalScrollbarAction）**派生覆写生效 + 缺省空实现**双锁。
 * @details    对标 Qt 6.8：
 *             - `QAbstractItemView::verticalScrollbarAction(int)`
 *               （qabstractitemview.h:226 protected virtual；Qt 缺省
 *               qabstractitemview.cpp:2916-2919 = 空实现）；
 *             - `horizontalScrollbarAction(int)`（:227；缺省 :2924-2927 =
 *               空实现）；
 *             - **接线**：`QScrollBar::actionTriggered` → 上述两槽
 *               （qabstractitemview.cpp:104-110）。
 *             本用例锁：① 槽已注册；② 真信号链（滚动条 triggerAction ⇒
 *             派生覆写命中、动作码原样到达；两轴互不串）；③ 缺省空实现
 *             不动任何视图状态；④ **翻页键不经本槽**（Qt 翻页键走
 *             moveCursor+scrollTo，qabstractitemview.cpp:2415-2437）——
 *             PageDown 改当前行但动作槽命中数不变。
 */
XQ_TEST(XAbstractItemView, scrollbarActionSlots)
{
    XQSlotView* v = XQSlotView_create();
    XAbstractItemModel* m = XAbstractItemModel_create();
    XScrollBar* vbar;
    XScrollBar* hbar;
    XQ_REQUIRE(v != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 20, 3);
    XAbstractItemView_setModel_base((XAbstractItemView*)v, m);
    vbar = XAbstractScrollArea_verticalScrollBar((XAbstractScrollArea*)v);
    hbar = XAbstractScrollArea_horizontalScrollBar((XAbstractScrollArea*)v);
    XQ_REQUIRE(vbar != NULL && hbar != NULL);
    XScrollBar_setRange(vbar, 0, 1000);
    XScrollBar_setRange(hbar, 0, 1000);

    /* ① 槽已注册（真实函数指针类型取槽再与 NULL 比较）。 */
    XQ_CHECK(XClassGetVirtualFunc(
                 v, EXAbstractItemView_VerticalScrollbarAction,
                 void (*)(XAbstractItemView*, int)) != NULL);
    XQ_CHECK(XClassGetVirtualFunc(
                 v, EXAbstractItemView_HorizontalScrollbarAction,
                 void (*)(XAbstractItemView*, int)) != NULL);

    /* ② 真信号链：滚动条 triggerAction ⇒ actionTriggered ⇒ 对应槽。 */
    XAbstractSlider_triggerAction((XAbstractSlider*)vbar,
                                  XAbstractSliderSliderAction_SingleStepAdd);
    XQ_EQ_I64(v->m_vActionHits, 1);
    XQ_EQ_I64(v->m_vActionArg,
              XAbstractSliderSliderAction_SingleStepAdd);
    XQ_EQ_I64(v->m_hActionHits, 0); /* 两轴不串。 */
    XAbstractSlider_triggerAction((XAbstractSlider*)hbar,
                                  XAbstractSliderSliderAction_ToMaximum);
    XQ_EQ_I64(v->m_hActionHits, 1);
    XQ_EQ_I64(v->m_hActionArg, XAbstractSliderSliderAction_ToMaximum);
    XQ_EQ_I64(v->m_vActionHits, 1);

    /* ③ 缺省空实现：裸视图上动作码不改视图状态（当前索引/选择不变）。 */
    {
        XAbstractItemView* bare = XAbstractItemView_create_ex(
            XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
        XAbstractItemModel* bm = XAbstractItemModel_create();
        XScrollBar* bvbar;
        int curRow = -9;
        int curCol = -9;
        int selCount;
        XQ_REQUIRE(bare != NULL && bm != NULL);
        XAbstractItemModel_setDimension(bm, 5, 2);
        XAbstractItemView_setModel_base(bare, bm);
        XAbstractItemView_setCurrentIndex(bare, 2, 1);
        selCount = XItemSelectionModel_selectedCount(bare->m_selectionModel);
        bvbar = XAbstractScrollArea_verticalScrollBar(
            (XAbstractScrollArea*)bare);
        XQ_REQUIRE(bvbar != NULL);
        XScrollBar_setRange(bvbar, 0, 1000);
        XAbstractItemView_verticalScrollbarAction_base(
            bare, XAbstractSliderSliderAction_PageStepAdd);
        XAbstractItemView_horizontalScrollbarAction_base(
            bare, XAbstractSliderSliderAction_PageStepAdd);
        XQ_CHECK(XAbstractItemView_currentIndex(bare, &curRow, &curCol));
        XQ_EQ_I64(curRow, 2);
        XQ_EQ_I64(curCol, 1);
        XQ_EQ_I64(XItemSelectionModel_selectedCount(bare->m_selectionModel),
                  selCount);
        XClassDelete((XClass*)bare);
        XClassDelete((XClass*)bm);
    }

    /* ④ 翻页键不走滚动条动作槽：PageDown 改当前行，动作槽命中数不变
       （Qt 翻页键 = moveCursor(MovePageDown)+scrollTo，
       qabstractitemview.cpp:2415-2437）。 */
    {
        int row0 = -9;
        int col0 = -9;
        int vHits0 = v->m_vActionHits;
        int hHits0 = v->m_hActionHits;
        XAbstractItemView_setCurrentIndex((XAbstractItemView*)v, 0, 0);
        XQ_CHECK(XAbstractItemView_currentIndex((XAbstractItemView*)v, &row0,
                                                &col0));
        xqAiv_pressKey((XAbstractItemView*)v, XKey_PageDown, 0);
        XQ_CHECK(XAbstractItemView_currentIndex((XAbstractItemView*)v, &row0,
                                                &col0));
        XQ_CHECK_MSG(row0 > 0, "PageDown 未移动当前行（row=%d）", row0);
        XQ_EQ_I64(v->m_vActionHits, vHits0);
        XQ_EQ_I64(v->m_hActionHits, hHits0);
    }

    XClassDelete((XClass*)v);
    XClassDelete((XClass*)m); /* 模型为借用（setModel 不接管），测试自删。 */
}

/* ============ C1/C2：几何族六槽（2026-11-25） ============ */

/**
 * @brief      C1/C2 六个几何族虚槽（horizontalOffset / verticalOffset /
 *             isIndexHidden / selectedIndexes / setSelection /
 *             visualRegionForSelection）**派生覆写生效 + 缺省安全值**双锁。
 * @details    Qt 依据：qabstractitemview.h:254/255（两个 offset 纯虚）、
 *             :257（isIndexHidden 纯虚）、:259（setSelection 纯虚）、
 *             :260（visualRegionForSelection 纯虚）、:261（selectedIndexes
 *             基类有缺省：取选中集后用 isIndexHidden 过滤，
 *             qabstractitemview.cpp:2727-2739）。
 *             本用例锁：
 *             ① 六槽已注册；
 *             ② 派生覆写被调到（计数 + 实参）且 `XClass_Parent` 回落**真的
 *                执行**（offset 返回父值 + 常量 ⇒ 父值通道可辨）；
 *             ③ 裸视图上六槽的**缺省安全值**：offset 0、isIndexHidden
 *                false、setSelection 空实现（选区不变）、
 *                visualRegionForSelection false；
 *             ④ **基类 selectedIndexes 缺省经 IsIndexHidden 虚槽过滤**
 *                （Qt :2733-2736 的 removeIf(isHidden)）——探针隐藏第 1 行后，
 *                基类缺省返回的选中集少掉该行。
 */
XQ_TEST(XAbstractItemView, geometryPrimitiveSlots)
{
    XQSlotView* v = XQSlotView_create();
    XAbstractItemModel* m = XAbstractItemModel_create();
    XRect region;
    int rows[32];
    int cols[32];
    int n;
    XQ_REQUIRE(v != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 6, 3);
    XAbstractItemView_setModel_base((XAbstractItemView*)v, m);

    /* ① 六槽已注册（真实函数指针类型取槽再与 NULL 比较）。 */
    XQ_CHECK(XClassGetVirtualFunc(
                 v, EXAbstractItemView_HorizontalOffset,
                 int (*)(const XAbstractItemView*)) != NULL);
    XQ_CHECK(XClassGetVirtualFunc(
                 v, EXAbstractItemView_VerticalOffset,
                 int (*)(const XAbstractItemView*)) != NULL);
    XQ_CHECK(XClassGetVirtualFunc(
                 v, EXAbstractItemView_IsIndexHidden,
                 bool (*)(const XAbstractItemView*, int, int)) != NULL);
    XQ_CHECK(XClassGetVirtualFunc(
                 v, EXAbstractItemView_SelectedIndexes,
                 int (*)(const XAbstractItemView*, int*, int*, int)) != NULL);
    XQ_CHECK(XClassGetVirtualFunc(
                 v, EXAbstractItemView_SetSelection,
                 void (*)(XAbstractItemView*, int, int, int, int, int)) !=
             NULL);
    XQ_CHECK(XClassGetVirtualFunc(
                 v, EXAbstractItemView_VisualRegionForSelection,
                 bool (*)(const XAbstractItemView*, XRect*)) != NULL);

    /* ② 派生覆写被调到 + 父类回落（父值恒 0 ⇒ 返回值 100/200 证明回落通道
       真的执行过）。 */
    XQ_EQ_I64(XAbstractItemView_horizontalOffset_base((XAbstractItemView*)v),
              100);
    XQ_EQ_I64(v->m_hOffHits, 1);
    XQ_EQ_I64(XAbstractItemView_verticalOffset_base((XAbstractItemView*)v),
              200);
    XQ_EQ_I64(v->m_vOffHits, 1);
    XQ_CHECK(!XAbstractItemView_isIndexHidden_base((XAbstractItemView*)v, 0, 0));
    XQ_EQ_I64(v->m_idxHiddenHits, 1);
    XQ_CHECK(!XAbstractItemView_visualRegionForSelection_base(
        (XAbstractItemView*)v, &region)); /* 基类缺省 false ⇒ 回落已执行。 */
    XQ_EQ_I64(v->m_regionHits, 1);
    v->m_setSelX = -1;
    v->m_setSelY = -1;
    XAbstractItemView_setSelection_base((XAbstractItemView*)v, 11, 22, 3, 4,
                                        XItemSelectionModelSelectionFlag_Select);
    XQ_EQ_I64(v->m_setSelHits, 1);
    XQ_EQ_I64(v->m_setSelX, 11);
    XQ_EQ_I64(v->m_setSelY, 22);

    /* ③ 缺省 selectedIndexes（裸视图可达口径先用探针）：先全选 6×3，
       不隐藏 ⇒ 18 格全返回。 */
    XQ_REQUIRE(XItemSelectionModel_selectSelection(
        v->m_base.m_selectionModel, 0, 0, 5, 2,
        XItemSelectionModelSelectionFlag_ClearAndSelect));
    n = XAbstractItemView_selectedIndexes_base((XAbstractItemView*)v, NULL,
                                              NULL, 0);
    XQ_EQ_I64(n, 18);
    XQ_EQ_I64(v->m_selIdxHits, 1); /* 派生覆写被调到。 */
    n = XAbstractItemView_selectedIndexes_base((XAbstractItemView*)v, rows,
                                               cols, 32);
    XQ_EQ_I64(n, 18);

    /* ④ 基类缺省 selectedIndexes 经 IsIndexHidden 虚槽过滤：探针隐藏第 1 行
       ⇒ 18 - 3 = 15（Qt :2733-2736 的 removeIf(isHidden) 同口径）。 */
    v->m_hideRow = 1;
    n = XAbstractItemView_selectedIndexes_base((XAbstractItemView*)v, rows,
                                               cols, 32);
    XQ_EQ_I64(n, 15);
    {
        int i;
        int hits = 0;
        for (i = 0; i < n; ++i)
            if (rows[i] == 1) ++hits;
        XQ_CHECK_MSG(hits == 0, "隐藏行 1 的选中格未被过滤（命中 %d）", hits);
    }
    /* 容量语义：maxCount=4 ⇒ 只写 4 项但返回总数 15（同
       XItemSelectionModel_selectedIndexes 口径）。 */
    XQ_EQ_I64(XAbstractItemView_selectedIndexes_base((XAbstractItemView*)v,
                                                     rows, cols, 4),
              15);
    v->m_hideRow = -1;

    /* ⑤ 裸视图（无覆写）的缺省安全值。 */
    {
        XAbstractItemView* bare = XAbstractItemView_create_ex(
            XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
        XAbstractItemModel* bm = XAbstractItemModel_create();
        XQ_REQUIRE(bare != NULL && bm != NULL);
        XAbstractItemModel_setDimension(bm, 2, 2);
        XAbstractItemView_setModel_base(bare, bm);
        XQ_EQ_I64(XAbstractItemView_horizontalOffset_base(bare), 0);
        XQ_EQ_I64(XAbstractItemView_verticalOffset_base(bare), 0);
        XQ_CHECK(!XAbstractItemView_isIndexHidden_base(bare, 0, 0));
        XQ_CHECK(!XAbstractItemView_visualRegionForSelection_base(bare,
                                                                  &region));
        XQ_CHECK(XItemSelectionModel_select(
            bare->m_selectionModel, 0, 0,
            XItemSelectionModelSelectionFlag_ClearAndSelect));
        XQ_EQ_I64(XItemSelectionModel_selectedCount(bare->m_selectionModel), 1);
        /* setSelection 缺省空实现：选区不变。 */
        XAbstractItemView_setSelection_base(
            bare, 0, 0, 10, 10, XItemSelectionModelSelectionFlag_Select);
        XQ_EQ_I64(XItemSelectionModel_selectedCount(bare->m_selectionModel), 1);
        /* selectedIndexes 缺省（无隐藏）⇒ 选中 1 格。 */
        XQ_EQ_I64(XAbstractItemView_selectedIndexes_base(bare, NULL, NULL, 0),
                  1);
        XClassDelete((XClass*)bare);
        XClassDelete((XClass*)bm);
    }

    XClassDelete((XClass*)v);
    XClassDelete((XClass*)m); /* 模型为借用（setModel 不接管），测试自删。 */
}

/* ============ V2：滚到底触发 canFetchMore/fetchMore（增量取数） ============ */

/* 〔2026-11-25 A2〕探针模型 XQFetchModel 定义已前移到「派生视图」夹具之前
   （同一节头注释保留在此，模型语义未变）。 */

/**
 * @brief 垂直滚动到最大值 ⇒ 对根索引 canFetchMore/fetchMore 一次。
 *
 * Qt 6.8 `QAbstractItemView::verticalScrollbarValueChanged`
 * （qabstractitemview.cpp:2890-2895）原文：
 * `if (verticalScrollBar()->maximum() == value && d->model->canFetchMore(d->root))
 *      d->model->fetchMore(d->root);`
 * ⇒ 只有 value==maximum 才取；未到上限不取；取完 canFetchMore 变 false 后
 * 不再取（本库另有 m_fetchingMore 重入门，此处不直接可见，靠行为断言）。
 *
 * 基础视图不维护滚动范围（范围由派生视图写），故本用例手工置范围模拟
 * 「内容比视口高」；这正好让断言只盯「信号→取数」链，不掺视图布局。
 */
XQ_TEST(XAbstractItemView, scrollToBottomFetchesMore)
{
    XAbstractItemView* v = XAbstractItemView_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XQFetchModel fm;
    XScrollBar* vbar;
    XQ_REQUIRE(v != NULL);
    xqFetchModel_init(&fm, 50, 1, 10, 80);
    XAbstractItemView_setModel_base(v, &fm.m_base);
    vbar = XAbstractScrollArea_verticalScrollBar((XAbstractScrollArea*)v);
    XQ_REQUIRE(vbar != NULL);

    /* 模拟内容高 > 视口高：范围 0..1000。 */
    XScrollBar_setRange(vbar, 0, 1000);
    XQ_EQ_I64(XScrollBar_maximum(vbar), 1000);

    /* ① 未到底：不取。 */
    XScrollBar_setValue(vbar, 500);
    XQ_EQ_I64(fm.m_fetchHits, 0);
    XQ_EQ_I64(XAbstractItemModel_rowCount(&fm.m_base), 50);

    /* ② 滚到底：取一批（+10 行）。 */
    XScrollBar_setValue(vbar, 1000);
    XQ_EQ_I64(fm.m_fetchHits, 1);
    XQ_EQ_I64(XAbstractItemModel_rowCount(&fm.m_base), 60);

    /* ③ 值不变时重复 setValue(max) 不再触发（valueChanged 不发射）；
     *    离开再回到底 ⇒ 第二次取数。 */
    XScrollBar_setValue(vbar, 1000);
    XQ_EQ_I64(fm.m_fetchHits, 1);
    XScrollBar_setValue(vbar, 900);
    XQ_EQ_I64(fm.m_fetchHits, 1);
    XScrollBar_setValue(vbar, 1000);
    XQ_EQ_I64(fm.m_fetchHits, 2);
    XQ_EQ_I64(XAbstractItemModel_rowCount(&fm.m_base), 70);

    /* ④ 取到上限（80 行）后 canFetchMore=false ⇒ 再滚到底不取。 */
    XScrollBar_setValue(vbar, 900);
    XScrollBar_setValue(vbar, 1000);
    XQ_EQ_I64(fm.m_fetchHits, 3);
    XQ_EQ_I64(XAbstractItemModel_rowCount(&fm.m_base), 80);
    XQ_CHECK(!XAbstractItemModel_canFetchMore(&fm.m_base, -1, -1));
    XScrollBar_setValue(vbar, 900);
    XScrollBar_setValue(vbar, 1000);
    XQ_EQ_I64(fm.m_fetchHits, 3);
    XQ_EQ_I64(XAbstractItemModel_rowCount(&fm.m_base), 80);

    /* ⑤ 无模型 ⇒ 滚动到底不崩溃、不取。 */
    XAbstractItemView_setModel_base(v, NULL);
    XScrollBar_setValue(vbar, 0);
    XScrollBar_setValue(vbar, 1000);
    XQ_EQ_I64(fm.m_fetchHits, 3);

    XClassDelete((XClass*)v);
    XClassDeinit((XClass*)&fm);
}

/* ============ V4：buddy 在编辑器打开路径被消费 ============ */

XCLASS_DEFINE_BEGING(XQBuddyModel)
XCLASS_DEFINE_EXTEND_END(XQBuddyModel, XAbstractItemModel)

/** @brief buddy 探针模型：把 (0,0) 的伙伴映射到 (0,1)，其余行自身；
 *         m_bad=1 时全部返回越界伙伴（测视图回落）。 */
typedef struct XQBuddyModel
{
    XAbstractItemModel m_base;
    int m_bad;
} XQBuddyModel;

/** @brief buddy 虚槽覆写：仅 (0,0) → (0,1)（其余走基类=自身）。 */
static bool xqBuddyModel_buddy(const XAbstractItemModel* self, int row, int col,
                               int* outRow, int* outCol)
{
    const XQBuddyModel* m = (const XQBuddyModel*)self;
    if (m && m->m_bad) {
        if (outRow) *outRow = 99;
        if (outCol) *outCol = 99;
        return true;
    }
    if (row == 0 && col == 0) {
        if (outRow) *outRow = 0;
        if (outCol) *outCol = 1;
        return true;
    }
    return XClass_Parent(XAbstractItemModel, EXAbstractItemModel_Buddy,
                         bool (*)(const XAbstractItemModel*, int, int,
                                  int*, int*))(self, row, col, outRow,
                                               outCol);
}

static void xqBuddyModel_deinit(XQBuddyModel* self)
{
    if (!self) return;
    XClass_Parent(XAbstractItemModel, EXClass_Deinit,
                  void (*)(XAbstractItemModel*))(&self->m_base);
}

static XVtable* XQBuddyModel_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQBuddyModel)
    XVTABLE_INHERIT_XCLASS(XAbstractItemModel);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, xqBuddyModel_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_Buddy, xqBuddyModel_buddy);
    return XVTABLE_DEFAULT;
}

static void xqBuddyModel_init(XQBuddyModel* self)
{
    if (!self) return;
    XAbstractItemModel_init(&self->m_base);
    XClassSetVtable(self, XQBuddyModel);
    self->m_bad = 0;   /* 派生字段必须显式初始化（基类 init 只清基类字节；
                        * 栈垃圾会让 buddy 走"越界伙伴"分支）。 */
    XAbstractItemModel_setDimension(&self->m_base, 2, 2);
}

/**
 * @brief 编辑器打开路径按 **buddy** 取数/摆放/回写（即 Qt 的真实消费点）。
 *
 * Qt 6.8 依据（`QAbstractItemView::edit` → `QAbstractItemViewPrivate::openEditor`）：
 *  - `if (!d->shouldEdit(trigger, d->model->buddy(safeIndex))) return false;`
 *    （qabstractitemview.cpp:2794）；
 *  - `QModelIndex buddy = model->buddy(index); options.rect =
 *     q->visualRect(buddy); QWidget *w = editor(buddy, options);`
 *    （qabstractitemview.cpp:4657-4663）——createEditor/setEditorData/
 *    updateEditorGeometry 的 index 全是 buddy；
 *  - 缺省 buddy 是条目自身（qabstractitemmodel.cpp:2487-2490 `return index;`）。
 *
 * **与任务书前提的订正**：`QAbstractItemView::dropEvent`
 * （qabstractitemview.cpp:2177-2202）**不读 buddy**（全函数无 buddy 调用），
 * 拖放落点由 `dropOn` 的 (row,col,parent) 决定 ⇒ 本库把 buddy 接到
 * **编辑器打开路径**（Qt 的真实消费点），不往 drop 里硬塞。
 */
XQ_TEST(XAbstractItemView, editUsesModelBuddy)
{
    XAbstractItemView* v = XAbstractItemView_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XQBuddyModel bm;
    XQ_REQUIRE(v != NULL);
    xqBuddyModel_init(&bm);
    XAbstractItemModel_setData_2(&bm.m_base, 0, 0, "origin");
    XAbstractItemModel_setData_2(&bm.m_base, 0, 1, "buddy");
    XAbstractItemView_setModel_base(v, &bm.m_base);
    XAbstractItemView_setItemsEditable(v, true);
    {
        int br = -9;
        int bc = -9;
        XQ_CHECK_MSG(XAbstractItemModel_buddy(&bm.m_base, 0, 0, &br, &bc),
                     "探针模型 buddy 虚槽应可分派（返回 true）");
        XQ_CHECK_MSG(br == 0 && bc == 1,
                     "探针模型 buddy 映射应为 (0,1)（实得 %d,%d）", br, bc);
    }

    /* 开 (0,0) 的编辑器：会话/初值/几何全部落在 buddy (0,1)。 */
    XQ_CHECK(XAbstractItemView_edit(v, 0, 0));
    XQ_REQUIRE(v->m_editor != NULL);
    XQ_EQ_I64(v->m_editRow, 0);
    XQ_EQ_I64(v->m_editCol, 1);
    XQ_EQ_STR(XLineEdit_text((XLineEdit*)v->m_editor), "buddy");
    /* 基础视图视觉矩形是固定网格 80×24：buddy 在 (0,1) ⇒ x=80,y=0。 */
    XQ_EQ_I64(XWidget_x(v->m_editor), 80);
    XQ_EQ_I64(XWidget_y(v->m_editor), 0);
    XQ_EQ_I64(XWidget_width(v->m_editor), 80);
    XQ_EQ_I64(XWidget_height(v->m_editor), 24);

    /* 回写也落 buddy 格：原格不动。 */
    XLineEdit_setText((XLineEdit*)v->m_editor, "changed");
    XAbstractItemView_commitData(v, v->m_editor);
    XQ_EQ_STR(XAbstractItemModel_data_2(&bm.m_base, 0, 1), "changed");
    XQ_EQ_STR(XAbstractItemModel_data_2(&bm.m_base, 0, 0), "origin");
    XAbstractItemView_closeEditor(v, v->m_editor,
                                  XItemDelegateEndEditHint_NoHint);
    XQ_CHECK(!XAbstractItemView_isEditing(v));

    /* 非映射格（1,0）：buddy 回落基类=自身 ⇒ 会话坐标不变。 */
    XQ_CHECK(XAbstractItemView_edit(v, 1, 0));
    XQ_REQUIRE(v->m_editor != NULL);
    XQ_EQ_I64(v->m_editRow, 1);
    XQ_EQ_I64(v->m_editCol, 0);
    XAbstractItemView_closeEditor(v, v->m_editor,
                                  XItemDelegateEndEditHint_RevertModelCache);

    /* 伙伴越界（覆写成出界坐标）⇒ 回落原索引，不让畸形伙伴断编辑。 */
    bm.m_bad = 1;
    XQ_CHECK(XAbstractItemView_edit(v, 0, 0));
    XQ_REQUIRE(v->m_editor != NULL);
    XQ_EQ_I64(v->m_editRow, 0);
    XQ_EQ_I64(v->m_editCol, 0);
    XAbstractItemView_closeEditor(v, v->m_editor,
                                  XItemDelegateEndEditHint_RevertModelCache);

    XClassDelete((XClass*)v);
    XClassDeinit((XClass*)&bm);
}

/* ============ V5：持久编辑器本体（真控件 + 生命周期） ============ */

/** @brief 找当前**可见**的持久编辑器（关闭中的旧控件已 hide，判据排除）。 */
static XLineEdit* xqAiv_findShownEditor(const XWidget* root)
{
    XObjectList* list;
    XLineEdit* found = NULL;
    size_t i;
    size_t n;
    if (!root) return NULL;
    list = XObject_findChildren_class((const XObject*)root, NULL,
                                      XLineEdit_class_init(),
                                      XFindChildOption_ChildrenRecursively);
    if (!list) return NULL;
    n = XContainer_size_base((const XContainer*)list);
    for (i = 0; i < n; ++i) {
        XWidget* w = *(XWidget**)XVector_at_base((const XVector*)list,
                                                  (int64_t)i);
        if (w && !XWidget_isHidden(w)) {
            found = (XLineEdit*)w;
            break;
        }
    }
    XClassDelete((XClass*)list);
    return found;
}

/**
 * @brief 持久编辑器是**真控件**：打开建编辑器/装初值/摆几何/显示，
 *        关闭提交写回并收回，换模型/reset 全部收回。
 *
 * Qt 6.8 依据：`QAbstractItemView::openPersistentEditor`
 * （qabstractitemview.cpp:3237-3250：`QWidget *editor = d->editor(index,
 * options); if (editor) { editor->show(); d->persistent.insert(editor); }`）、
 * `closePersistentEditor`（:3257-3267：摘除 + releaseEditor）、
 * `isPersistentEditorOpen`（:3276-3280：`return d->editorForIndex(index).widget;`）、
 * `updateEditorGeometries`（:2828-2872：**三分支**——索引不存在 ⇒ 收回
 * （editorsToRelease：indexEditorHash.remove + releaseEditor，:2858-2866）；
 * 索引仍在但 visualRect 无效 ⇒ 只 hide（editorsToHide，:2864）；有效 ⇒
 * show + updateEditorGeometry）。
 * 改前本库只维护「打开标记」bool 表、**编辑器本体不存在**（open 不建控件）；
 * 本用例把它锁成真控件语义。
 */
XQ_TEST(XAbstractItemView, persistentEditorLifecycle)
{
    XAbstractItemView* v = XAbstractItemView_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XAbstractItemModel* m2 = XAbstractItemModel_create();
    XLineEdit* e;
    XObjectList* list;
    XQ_REQUIRE(v != NULL && m != NULL && m2 != NULL);
    XAbstractItemModel_setDimension(m, 3, 2);
    XAbstractItemModel_setData_2(m, 1, 1, "cell11");
    XAbstractItemModel_setDimension(m2, 2, 2);
    XAbstractItemView_setModel_base(v, m);
    XAbstractItemView_setItemsEditable(v, true);

    /* ① 打开：真控件出现（缺省委托 = 内嵌行编辑器），初值 = EditRole 文本。 */
    XQ_CHECK(!XAbstractItemView_isPersistentEditorOpen(v, 1, 1));
    XAbstractItemView_openPersistentEditor(v, 1, 1);
    XQ_CHECK(XAbstractItemView_isPersistentEditorOpen(v, 1, 1));
    XQ_CHECK(!XAbstractItemView_isPersistentEditorOpen(v, 1, 0));
    e = xqAiv_findShownEditor((const XWidget*)v);
    XQ_REQUIRE(e != NULL);
    XQ_EQ_STR(XLineEdit_text(e), "cell11");
    /* 几何 = visualRect(1,1)（基础视图固定网格 80×24 ⇒ x=80,y=24）。 */
    XQ_EQ_I64(XWidget_x((XWidget*)e), 80);
    XQ_EQ_I64(XWidget_y((XWidget*)e), 24);
    XQ_EQ_I64(XWidget_width((XWidget*)e), 80);
    XQ_EQ_I64(XWidget_height((XWidget*)e), 24);
    /* 视图本身未 show ⇒ isVisible 受父链影响；判"显式未隐藏"（Qt
     * isHidden 口径：show/hide 只翻本控件的隐藏位）。 */
    XQ_CHECK(!XWidget_isHidden((XWidget*)e));

    /* ② 重复打开幂等：仍只有一个编辑器控件。 */
    XAbstractItemView_openPersistentEditor(v, 1, 1);
    list = XObject_findChildren_class((const XObject*)v, NULL,
                                      XLineEdit_class_init(),
                                      XFindChildOption_ChildrenRecursively);
    XQ_REQUIRE(list != NULL);
    XQ_EQ_SIZE(XContainer_size_base((const XContainer*)list), 1);
    XClassDelete((XClass*)list);

    /* ③ 提交与关闭分离（Qt 口径，2026-11-24 V5 收口）：
     *    · 用户输入由 commitData 提交（Return/Tab 键路径的同一槽）；
     *    · closeEditor(NoHint) 对持久编辑器**不销毁**（Qt isPersistent
     *      分支只交焦点，qabstractitemview.cpp:2938-2978）；
     *    · closePersistentEditor 只 release **不写回模型**——此前无条件
     *      setModelData 会把打开期间模型侧的新值用编辑器旧文本回滚
     *      （终审 high 发现：数据丢失）。 */
    XLineEdit_setText(e, "edited11");
    XAbstractItemView_commitData(v, (XWidget*)e);
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 1, 1), "edited11");
    XAbstractItemView_closeEditor(v, (XWidget*)e,
                                  XItemDelegateEndEditHint_NoHint);
    XQ_CHECK(XAbstractItemView_isPersistentEditorOpen(v, 1, 1));
    XQ_CHECK(!XWidget_isHidden((XWidget*)e));
    /* 外部 setData ⇒ 编辑器文本跟随刷新（Qt updateEditorData 口径）。 */
    XAbstractItemModel_setData_2(m, 1, 1, "ext11");
    XQ_EQ_STR(XLineEdit_text(e), "ext11");
    /* 关闭不写回 ⇒ 模型新值不被回滚。 */
    XAbstractItemView_closePersistentEditor(v, 1, 1);
    XQ_CHECK(!XAbstractItemView_isPersistentEditorOpen(v, 1, 1));
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 1, 1), "ext11");
    /* 排空延迟删除（destroyEditor = deleteLater）后再找下一个编辑器，
     * 否则 findChild 可能命中尚未销毁的旧控件。 */
    (void)XCoreApplication_processEvents(XEventLoop_AllEvents);

    /* ④ 结构变化 ⇒ 几何重摆/显隐/收回三分支（Qt updateEditorGeometries：
     *    索引不存在 ⇒ 收回；索引在但 visualRect 无效 ⇒ hide；有效 ⇒ show
     *    + updateEditorGeometry）。 */
    XAbstractItemView_openPersistentEditor(v, 2, 0);
    e = xqAiv_findShownEditor((const XWidget*)v);
    XQ_REQUIRE(e != NULL);
    XQ_EQ_I64(XWidget_y((XWidget*)e), 48);
    /* ④a 索引**不存在**（行已删）⇒ 收回：Qt updateEditorGeometries 的
     *    editorsToRelease 分支（indexEditorHash.remove +
     *    editorIndexHash.erase + releaseEditor，qabstractitemview.cpp:
     *    2858-2866）⇒ isPersistentEditorOpen 立刻 false、编辑器销毁、
     *    **恢复维度不复活**（条目已从 editorIndexHash 摘除）。
     *    旧本库只 hide ⇒ isPersistentEditorOpen 恒 true、恢复维度又显示
     *    （与 Qt 不符）。 */
    {
        XObject* probe = XObject_create();
        XQ_REQUIRE(probe != NULL);
        g_aivEditorDestroyed = 0;
        XObject_connect((XObject*)e, XSignal(XObject_destroyed_signal),
                        probe, xqAiv_editorDestroyedSlot,
                        XConnectionType_Direct);
        XAbstractItemModel_setDimension(m, 2, 2);   /* 行 2 越界 ⇒ 收回 */
        XQ_CHECK(!XAbstractItemView_isPersistentEditorOpen(v, 2, 0));
        /* destroyEditor = deleteLater ⇒ 必须显式投递 DeferredDelete 才会
         * 真正销毁（Qt 同：processEvents(AllEvents) 不处理延迟删除，
         * 无运行中事件循环时 shouldDeliver 也不放行；sendPostedEvents
         * 才是明确请求）。 */
        XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
        XQ_EQ_I64(g_aivEditorDestroyed, 1);
        XAbstractItemModel_setDimension(m, 3, 2);   /* 恢复维度 ⇒ 不复活 */
        XQ_CHECK(!XAbstractItemView_isPersistentEditorOpen(v, 2, 0));
        XQ_CHECK(xqAiv_findShownEditor((const XWidget*)v) == NULL);
        XClassDelete((XClass*)probe);
    }

    /* ④b 索引**仍在**但 visualRect 无效（条目被隐藏）⇒ 只 hide，打开态
     *    保持；可见性恢复后重新 show（Qt editorsToHide 分支，:2864 —
     *    编辑器不销毁、仍在 editorIndexHash 里）。 */
    {
        XListView* lv = XListView_create(NULL, 0);
        XAbstractItemModel* lm = XAbstractItemModel_create();
        XLineEdit* le;
        XQ_REQUIRE(lv != NULL && lm != NULL);
        XAbstractItemModel_setDimension(lm, 3, 1);
        XAbstractItemView_setModel_base((XAbstractItemView*)lv, lm);
        XAbstractItemView_openPersistentEditor((XAbstractItemView*)lv, 1, 0);
        XQ_CHECK(XAbstractItemView_isPersistentEditorOpen(
            (XAbstractItemView*)lv, 1, 0));
        le = xqAiv_findShownEditor((const XWidget*)lv);
        XQ_REQUIRE(le != NULL);
        XListView_setRowHidden(lv, 1, true);   /* visualRect ⇒ 零矩形 */
        XAbstractItemView_updateEditorGeometries((XAbstractItemView*)lv);
        XQ_CHECK(XWidget_isHidden((XWidget*)le));
        XQ_CHECK(XAbstractItemView_isPersistentEditorOpen(
            (XAbstractItemView*)lv, 1, 0));
        XListView_setRowHidden(lv, 1, false);
        XAbstractItemView_updateEditorGeometries((XAbstractItemView*)lv);
        XQ_CHECK(!XWidget_isHidden((XWidget*)le));
        XQ_CHECK(XAbstractItemView_isPersistentEditorOpen(
            (XAbstractItemView*)lv, 1, 0));
        XAbstractItemView_closePersistentEditor((XAbstractItemView*)lv, 1, 0);
        (void)XCoreApplication_processEvents(XEventLoop_AllEvents);
        XClassDelete((XClass*)lv);
        XClassDelete((XClass*)lm);
    }

    /* ⑤ 换模型：全部持久编辑器收回（放弃提交），表维度复位。 */
    XAbstractItemView_setModel_base(v, m2);
    XQ_CHECK(!XAbstractItemView_isPersistentEditorOpen(v, 2, 0));
    XQ_EQ_I64(v->m_persistentRows, 0);
    XQ_EQ_I64(v->m_persistentCols, 0);

    /* ⑥ reset 路径同样收回。 */
    XAbstractItemView_setModel_base(v, m);
    XAbstractItemView_openPersistentEditor(v, 0, 0);
    XQ_CHECK(XAbstractItemView_isPersistentEditorOpen(v, 0, 0));
    XAbstractItemView_reset(v);
    XQ_CHECK(!XAbstractItemView_isPersistentEditorOpen(v, 0, 0));

    /* ⑦ 越界打开：安全拒绝（不建表项）。 */
    XAbstractItemView_openPersistentEditor(v, -1, 0);
    XAbstractItemView_openPersistentEditor(v, 0, -1);
    XQ_CHECK(!XAbstractItemView_isPersistentEditorOpen(v, 9, 9));

    /* ⑧ 派生视图滚动 ⇒ 持久编辑器随视口重摆（Qt 由滚动路径驱动
     *    updateEditorGeometries；本库挂在垂直滚动条 valueChanged 上 ⇒
     *    三派生视图各自覆写的 scrollContentsBy 不链基类也生效）。 */
    {
        XTableView* tv = XTableView_create(NULL, 0);
        XAbstractItemModel* tm = XAbstractItemModel_create();
        XRect rect;
        int y0;
        int i;
        XQ_REQUIRE(tv != NULL && tm != NULL);
        XWidget_resize((XWidget*)tv, 200, 96);
        XAbstractItemModel_setDimension(tm, 30, 1);
        for (i = 0; i < 30; ++i)
            XAbstractItemModel_setData_2(tm, i, 0, "r");
        XAbstractItemView_setModel_base(&tv->m_base, tm);
        /* 先收口布局（裸表视图的滚动范围由 doItemsLayout 重算；未 show
         * 时没有 resize/paint 驱动，显式调一次）。 */
        XAbstractItemView_doItemsLayout(&tv->m_base);
        XAbstractItemView_openPersistentEditor(&tv->m_base, 10, 0);
        e = xqAiv_findShownEditor((const XWidget*)tv);
        XQ_REQUIRE(e != NULL);
        XQ_REQUIRE(XAbstractItemView_visualRect_base(&tv->m_base, 10, 0,
                                                    &rect));
        XQ_EQ_I64(XWidget_y((XWidget*)e), rect.y);
        y0 = rect.y;
        /* 滚动到第 20 行 ⇒ 第 10 行的视口 y 变小 ⇒ 编辑器跟随。 */
        XAbstractItemView_scrollTo(&tv->m_base, 20, 0);
        XQ_REQUIRE(XAbstractItemView_visualRect_base(&tv->m_base, 10, 0,
                                                    &rect));
        XQ_CHECK_MSG(rect.y != y0, "滚动后目标行视口 y 应变化（%d→%d）",
                     y0, rect.y);
        XQ_EQ_I64(XWidget_y((XWidget*)e), rect.y);
        XClassDelete((XClass*)tv);
        XClassDelete((XClass*)tm);
    }

    XClassDelete((XClass*)v);
    XClassDelete((XClass*)m);
    XClassDelete((XClass*)m2);
}

/**
 * @brief closePersistentEditor 关**当前索引**先走 closeEditor(RevertModelCache)
 *        => 派生模型 revert 被调（2026-12-10 L4636 对齐）。
 * @details Qt 6.8.3 closePersistentEditor（qabstractitemview.cpp:3257-3267）：
 *          `if (index == selectionModel()->currentIndex())
 *               closeEditor(editor, QAbstractItemDelegate::RevertModelCache);`
 *          随后才 persistent.remove + removeEditor + releaseEditor
 *          （:3263-3265）；closeEditor 的 EndEditHint 处理在 isPersistent
 *          判定之外（:2990-3023）=> 持久编辑器同样落 `d->model->revert()`
 *          （:3018-3019）。此前 X 直接 hide+destroy，绕过 closeEditor 虚槽
 *          与模型 revert。
 *          锁三件事：
 *          ① 当前索引：派生模型 revert 恰 1 次（旧行为 0 次，必红）；
 *            编辑器仍销毁、模型值不被写回（RevertModelCache 是放弃，
 *            close 只 release 不 setModelData）；
 *          ② 非当前索引：一次都不调（Qt 的 currentIndex 门）；
 *          ③ setIndexWidget 静态条目控件占格且为当前索引：不走 closeEditor
 *            （不灌 setEditorData），revert 仍 0、控件照常收回。
 */
XQ_TEST(XAbstractItemView, closePersistentEditorRevertsCurrentIndex)
{
    XAbstractItemView* v = XAbstractItemView_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XQRevertCountModel fm;
    XWidget* w;
    XLineEdit* e;
    XQ_REQUIRE(v != NULL);
    xqRevertCountModel_init(&fm);
    XAbstractItemModel_setData_2(&fm.m_base, 1, 1, "cell11");
    XAbstractItemView_setModel_base(v, &fm.m_base);
    XAbstractItemView_setItemsEditable(v, true);

    /* ---- ① 关当前索引 (1,1)：closeEditor(RevertModelCache) => revert 计 1
     *      （旧行为直接 hide+destroy 绕过 closeEditor => 0，必红）。 ---- */
    XAbstractItemView_setCurrentIndex(v, 1, 1);
    XAbstractItemView_openPersistentEditor(v, 1, 1);
    XQ_REQUIRE(XAbstractItemView_isPersistentEditorOpen(v, 1, 1));
    e = xqAiv_findShownEditor((const XWidget*)v);
    XQ_REQUIRE(e != NULL);
    XLineEdit_setText(e, "edited11");             /* 未提交输入。 */
    fm.m_revertCalls = 0;
    XAbstractItemView_closePersistentEditor(v, 1, 1);
    XQ_EQ_I64(fm.m_revertCalls, 1);               /* revert 链生效。 */
    XQ_CHECK(!XAbstractItemView_isPersistentEditorOpen(v, 1, 1));
    /* 不写回：RevertModelCache 是放弃（只有 delegate commitData 才落模型）。 */
    XQ_EQ_STR(XAbstractItemModel_data_2(&fm.m_base, 1, 1), "cell11");

    /* ---- ② 非当前索引 (0,0)：不调 closeEditor（Qt 的 currentIndex 门），
     *      revert 计 0，编辑器照常销毁。 ---- */
    XAbstractItemView_openPersistentEditor(v, 0, 0);
    XQ_REQUIRE(XAbstractItemView_isPersistentEditorOpen(v, 0, 0));
    fm.m_revertCalls = 0;
    XAbstractItemView_closePersistentEditor(v, 0, 0);
    XQ_EQ_I64(fm.m_revertCalls, 0);
    XQ_CHECK(!XAbstractItemView_isPersistentEditorOpen(v, 0, 0));

    /* ---- ③ setIndexWidget 静态条目控件为当前索引：不是委托编辑器 =>
     *      不走 closeEditor（不灌 setEditorData），revert 计 0，控件收回。 */
    XAbstractItemView_setCurrentIndex(v, 2, 0);
    w = XWidget_create(NULL, 0);
    XQ_REQUIRE(w != NULL);
    XAbstractItemView_setIndexWidget(v, 2, 0, w);
    XQ_CHECK(XAbstractItemView_indexWidget(v, 2, 0) == (void*)w);
    fm.m_revertCalls = 0;
    XAbstractItemView_closePersistentEditor(v, 2, 0);
    XQ_EQ_I64(fm.m_revertCalls, 0);
    XQ_CHECK(XAbstractItemView_indexWidget(v, 2, 0) == NULL);
    XQ_CHECK(!XAbstractItemView_isPersistentEditorOpen(v, 2, 0));

    /* 模型是栈对象（视图借用）=> 先销视图再反初始化模型。 */
    XClassDelete((XClass*)v);
    XClassDeinit((XClass*)&fm);
}

/** @brief setIndexWidget 的所有权/摆位/替换/清空/滚动重摆（2026-11-26 补齐）。
 *
 *  对齐依据：Qt 6.8.3 `QAbstractItemView::setIndexWidget`
 *  （qabstractitemview.cpp:3309-3334）与 `indexWidget`（:3341-3349）：
 *   ① `if (!d->isIndexValid(index)) return;`（:3312）—— 无效索引整调用空操作；
 *   ② `if (indexWidget(index) == widget) return;`（:3314）—— 同指针空操作；
 *   ③ 替换：`d->removeEditor(oldWidget); oldWidget->removeEventFilter(this);
 *      oldWidget->deleteLater();`（:3316-3321；文档原话 "if index widget A is
 *      replaced with index widget B, index widget A will be deleted"）；
 *   ④ `widget->setParent(viewport()); d->addEditor(index, widget, true);`
 *      （:3323-3325，isStatic=true ⇒ 进**同一张** editorIndexHash，
 *      该表也是持久编辑器的家）；
 *   ⑤ `widget->show(); widget->setGeometry(visualRect(index));`（:3327-3330）；
 *   ⑥ NULL ⇒ 只走 ③、不 addEditor（清除该格）；
 *   ⑦ `updateEditorGeometries`（:2828-2872）对同表 widget 三分支重摆：
 *      索引失效 ⇒ release（hide + deleteLater）；visualRect 无效 ⇒ 只 hide；
 *      有效 ⇒ show + 委托 updateEditorGeometry（缺省 = setGeometry(option.rect)）。
 *
 *  本用例逐条锁：parent==viewport、几何==visualRect、同指针幂等、替换
 *  deleteLater（旧件 destroyed 计数）、NULL 清空、无效索引门（不接管/不扩表）、
 *  索引失效收回、同表互斥（同格 openPersistentEditor 不叠件、indexWidget
 *  返回持久编辑器、closePersistentEditor 收回条目控件）、isStatic 门
 *  （updateEditorData 不把模型文本灌进条目控件）、visualRect 无效只藏不收回、
 *  滚动重摆（真派生视图 XTableView 的 scrollTo 驱动）。
 */
XQ_TEST(XAbstractItemView, indexWidgetOwnershipGeometry)
{
    XAbstractItemView* v = XAbstractItemView_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XWidget* viewport;
    XWidget* w1;
    XWidget* w2;
    XWidget* w3;
    XObject* probe;
    XRect rect;
    int rowsAfterFirst;
    XQ_REQUIRE(v != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 5, 3);
    XAbstractItemView_setModel_base(v, m);
    viewport = XAbstractScrollArea_viewport((XAbstractScrollArea*)v);
    XQ_REQUIRE(viewport != NULL);
    probe = XObject_create();
    XQ_REQUIRE(probe != NULL);
    g_aivIndexWidgetDestroyed = 0;

    /* ① 设件：接管所有权（reparent 到视口）+ 几何 == visualRect + 显示。
     * 基础视图 visualRect 为固定网格（列宽 80、行高 24）⇒ (2,1)=(80,48)。 */
    w1 = XWidget_create(NULL, 0);
    XQ_REQUIRE(w1 != NULL);
    XQ_CHECK(XWidget_parentWidget(w1) == NULL);   /* 挂前是独立顶层件。 */
    XAbstractItemView_setIndexWidget(v, 2, 1, w1);
    XQ_CHECK(XAbstractItemView_indexWidget(v, 2, 1) == (void*)w1);
    XQ_CHECK_MSG(XWidget_parentWidget(w1) == viewport,
                 "setIndexWidget 接管所有权：parent 应为 viewport");
    XQ_REQUIRE(XAbstractItemView_visualRect_base(v, 2, 1, &rect));
    XQ_EQ_I64(XWidget_x(w1), rect.x);
    XQ_EQ_I64(XWidget_y(w1), rect.y);
    XQ_EQ_I64(XWidget_width(w1), rect.width);
    XQ_EQ_I64(XWidget_height(w1), rect.height);
    XQ_CHECK(!XWidget_isHidden(w1));
    XQ_EQ_I64(XWidget_x(w1), 80);
    XQ_EQ_I64(XWidget_y(w1), 48);
    /* 同表：条目控件占格 ⇒ isPersistentEditorOpen 亦为真（Qt :3276-3280 的
     * editorForIndex 不区分静态/持久）。 */
    XQ_CHECK(XAbstractItemView_isPersistentEditorOpen(v, 2, 1));
    rowsAfterFirst = v->m_persistentRows;

    /* ② 同指针幂等（Qt :3314）：不重建、不销毁。 */
    XObject_connect((XObject*)w1, XSignal(XObject_destroyed_signal), probe,
                    xqAiv_indexWidgetDestroyedSlot, XConnectionType_Direct);
    XAbstractItemView_setIndexWidget(v, 2, 1, w1);
    XQ_CHECK(XAbstractItemView_indexWidget(v, 2, 1) == (void*)w1);
    XQ_EQ_I64(g_aivIndexWidgetDestroyed, 0);

    /* ③ 替换：旧件 deleteLater（Qt :3317-3320），新件接管并摆位。 */
    w2 = XWidget_create(NULL, 0);
    XQ_REQUIRE(w2 != NULL);
    XAbstractItemView_setIndexWidget(v, 2, 1, w2);
    XQ_CHECK(XAbstractItemView_indexWidget(v, 2, 1) == (void*)w2);
    XQ_CHECK(XWidget_parentWidget(w2) == viewport);
    XQ_EQ_I64(XWidget_x(w2), 80);
    XQ_EQ_I64(XWidget_y(w2), 48);
    /* deleteLater 未兑现前旧件仍活（Qt 同：延迟删除）。 */
    XQ_EQ_I64(g_aivIndexWidgetDestroyed, 0);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
    XQ_EQ_I64(g_aivIndexWidgetDestroyed, 1);   /* 旧件已销毁（w1 此后不可用）。 */
    XQ_CHECK(XWidget_parentWidget(w2) == viewport); /* 新件仍在。 */

    /* ④ NULL 清空：槽置空 + 旧件 deleteLater（Qt ③ 之后不 addEditor）。 */
    XObject_connect((XObject*)w2, XSignal(XObject_destroyed_signal), probe,
                    xqAiv_indexWidgetDestroyedSlot, XConnectionType_Direct);
    XAbstractItemView_setIndexWidget(v, 2, 1, NULL);
    XQ_CHECK(XAbstractItemView_indexWidget(v, 2, 1) == NULL);
    XQ_CHECK(!XAbstractItemView_isPersistentEditorOpen(v, 2, 1));
    XQ_EQ_I64(g_aivIndexWidgetDestroyed, 1);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
    XQ_EQ_I64(g_aivIndexWidgetDestroyed, 2);

    /* ⑤ 无效索引门（Qt :3312）：越界整调用空操作 —— 不接管、不扩表。 */
    w3 = XWidget_create(NULL, 0);
    XQ_REQUIRE(w3 != NULL);
    XAbstractItemView_setIndexWidget(v, 9, 9, w3);   /* 模型 5×3 ⇒ 越界。 */
    XQ_CHECK(XAbstractItemView_indexWidget(v, 9, 9) == NULL);
    XQ_CHECK_MSG(XWidget_parentWidget(w3) == NULL,
                 "无效索引不得接管控件（Qt isIndexValid 门）");
    XQ_EQ_I64(v->m_persistentRows, rowsAfterFirst);
    /* 越界/负向查询同样 NULL（Qt :3344 同门）。 */
    XQ_CHECK(XAbstractItemView_indexWidget(v, 5, 0) == NULL);
    XQ_CHECK(XAbstractItemView_indexWidget(v, -1, 0) == NULL);
    XClassDelete((XClass*)w3);   /* 未被接管 ⇒ 仍归调用方。 */

    /* ⑥ 索引失效 ⇒ 与持久编辑器**同一条**收回路径（updateEditorGeometries
     * 的 editorsToRelease 分支，Qt :2858-2866）：控件销毁 + 槽置空。 */
    w1 = XWidget_create(NULL, 0);
    XQ_REQUIRE(w1 != NULL);
    XAbstractItemView_setIndexWidget(v, 4, 2, w1);
    XQ_CHECK(XAbstractItemView_indexWidget(v, 4, 2) == (void*)w1);
    XObject_connect((XObject*)w1, XSignal(XObject_destroyed_signal), probe,
                    xqAiv_indexWidgetDestroyedSlot, XConnectionType_Direct);
    XAbstractItemModel_setDimension(m, 4, 2);   /* 行 4 / 列 2 越界 ⇒ 收回。 */
    XAbstractItemView_updateEditorGeometries(v);
    XQ_CHECK(XAbstractItemView_indexWidget(v, 4, 2) == NULL);
    XQ_EQ_I64(g_aivIndexWidgetDestroyed, 2);    /* 仍是延迟删除（未兑现）。 */
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
    XQ_EQ_I64(g_aivIndexWidgetDestroyed, 3);
    /* 恢复维度不复活（Qt 已把条目从 editorIndexHash 摘除）。 */
    XAbstractItemModel_setDimension(m, 5, 3);
    XAbstractItemView_updateEditorGeometries(v);
    XQ_CHECK(XAbstractItemView_indexWidget(v, 4, 2) == NULL);

    /* ⑦ 同表互斥（Qt 同一 editorIndexHash）：
     *    a) 已开持久编辑器 ⇒ indexWidget 返回它（:3341-3348）；
     *    b) setIndexWidget 同格 ⇒ 旧编辑器被替换（:3316-3321）；
     *    c) closePersistentEditor 同格 ⇒ 条目控件一并收回（:3257-3267）。 */
    {
        XWidget* editor;
        w1 = XWidget_create(NULL, 0);
        XQ_REQUIRE(w1 != NULL);
        XAbstractItemView_openPersistentEditor(v, 0, 0);
        editor = (XWidget*)XAbstractItemView_indexWidget(v, 0, 0);
        XQ_CHECK_MSG(editor != NULL,
                     "indexWidget 与持久编辑器同表（Qt editorForIndex）");
        XQ_CHECK(editor != w1);
        XAbstractItemView_setIndexWidget(v, 0, 0, w1);
        XQ_CHECK(XAbstractItemView_indexWidget(v, 0, 0) == (void*)w1);
        XQ_CHECK(XWidget_parentWidget(w1) == viewport);
        XQ_EQ_I64(g_aivIndexWidgetDestroyed, 3);
        XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
        XAbstractItemView_closePersistentEditor(v, 0, 0);
        XQ_CHECK(XAbstractItemView_indexWidget(v, 0, 0) == NULL);
        XQ_CHECK(!XAbstractItemView_isPersistentEditorOpen(v, 0, 0));
    }

    /* ⑧ 同表但 isStatic：条目控件**不参与** setEditorData 刷新
     *    （Qt `QAbstractItemViewPrivate::updateEditorData` 首道
     *    `if (it.value().isStatic || !editor || …) continue;`，
     *    qabstractitemview.cpp:4516）。挂行编辑系控件当条目控件时，
     *    dataChanged / updateEditorData 不得把模型文本灌进它的文本
     *    （同表后若不判 isStatic，模型一变就把用户控件改掉）。 */
    {
        XLineEdit* le = XLineEdit_create(NULL, 0);
        XQ_REQUIRE(le != NULL);
        XLineEdit_setText(le, "用户输入");
        XAbstractItemView_setIndexWidget(v, 1, 2, (XWidget*)le);
        XQ_CHECK(XAbstractItemView_indexWidget(v, 1, 2) == (void*)le);
        XAbstractItemModel_setData_2(m, 1, 2, "模型值"); /* dataChanged 区间路径。 */
        XAbstractItemView_updateEditorData_base(v);      /* 全量刷新路径。 */
        XQ_EQ_STR(XLineEdit_text(le), "用户输入");        /* 未被覆盖。 */
        XAbstractItemView_setIndexWidget(v, 1, 2, NULL);
        XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
    }

    XClassDelete((XClass*)probe);
    XClassDelete((XClass*)v);
    XClassDelete((XClass*)m);

    /* ⑨ 滚动重摆（真派生视图）：几何随 visualRect 跟随。Qt 滚动路径
     * verticalScrollbarValueChanged → updateEditorGeometries（:2890-2892）；
     * 本库同款挂在垂直滚动条 valueChanged 上（三派生视图共用基类入口）。 */
    {
        XTableView* tv = XTableView_create(NULL, 0);
        XAbstractItemModel* tm = XAbstractItemModel_create();
        XWidget* w;
        XWidget* tvViewport;
        int y0;
        int i;
        XQ_REQUIRE(tv != NULL && tm != NULL);
        XWidget_resize((XWidget*)tv, 200, 96);
        XAbstractItemModel_setDimension(tm, 30, 1);
        for (i = 0; i < 30; ++i)
            XAbstractItemModel_setData_2(tm, i, 0, "r");
        XAbstractItemView_setModel_base(&tv->m_base, tm);
        /* 先收口布局（裸表视图的滚动范围由 doItemsLayout 重算；未 show 时
         * 没有 resize/paint 驱动，显式调一次）。 */
        XAbstractItemView_doItemsLayout(&tv->m_base);
        tvViewport = XAbstractScrollArea_viewport((XAbstractScrollArea*)tv);
        XQ_REQUIRE(tvViewport != NULL);
        w = XWidget_create(NULL, 0);
        XQ_REQUIRE(w != NULL);
        XAbstractItemView_setIndexWidget(&tv->m_base, 10, 0, w);
        XQ_CHECK(XWidget_parentWidget(w) == tvViewport);
        XQ_REQUIRE(XAbstractItemView_visualRect_base(&tv->m_base, 10, 0, &rect));
        XQ_EQ_I64(XWidget_y(w), rect.y);
        y0 = rect.y;
        /* 滚动到第 20 行 ⇒ 第 10 行的视口 y 变小 ⇒ 条目控件跟随。 */
        XAbstractItemView_scrollTo(&tv->m_base, 20, 0);
        XQ_REQUIRE(XAbstractItemView_visualRect_base(&tv->m_base, 10, 0, &rect));
        XQ_CHECK_MSG(rect.y != y0, "滚动后目标行视口 y 应变化（%d→%d）",
                     y0, rect.y);
        XQ_EQ_I64(XWidget_y(w), rect.y);
        XQ_EQ_I64(XWidget_x(w), rect.x);
        /* 再显式重摆一次：幂等（几何不抖）。 */
        XAbstractItemView_updateEditorGeometries(&tv->m_base);
        XQ_EQ_I64(XWidget_y(w), rect.y);
        XClassDelete((XClass*)tv);
        XClassDelete((XClass*)tm);
    }

    /* ⑩ visualRect 无效 ⇒ **只 hide**（不收回、槽位仍在）；恢复后重新 show
     *    （Qt editorsToHide 分支：hide/release 都在循环外收口，:2853-2871）。 */
    {
        XListView* lv = XListView_create(NULL, 0);
        XAbstractItemModel* lm = XAbstractItemModel_create();
        XWidget* w;
        XQ_REQUIRE(lv != NULL && lm != NULL);
        XAbstractItemModel_setDimension(lm, 3, 1);
        XAbstractItemView_setModel_base((XAbstractItemView*)lv, lm);
        w = XWidget_create(NULL, 0);
        XQ_REQUIRE(w != NULL);
        XAbstractItemView_setIndexWidget((XAbstractItemView*)lv, 1, 0, w);
        XQ_CHECK(XAbstractItemView_indexWidget((XAbstractItemView*)lv, 1, 0) ==
                 (void*)w);
        XListView_setRowHidden(lv, 1, true);   /* visualRect ⇒ 零矩形。 */
        XAbstractItemView_updateEditorGeometries((XAbstractItemView*)lv);
        XQ_CHECK_MSG(XWidget_isHidden(w), "visualRect 无效 ⇒ 条目控件只藏不收回");
        XQ_CHECK(XAbstractItemView_indexWidget((XAbstractItemView*)lv, 1, 0) ==
                 (void*)w);                    /* 槽位仍在（未收回）。 */
        XListView_setRowHidden(lv, 1, false);
        XAbstractItemView_updateEditorGeometries((XAbstractItemView*)lv);
        XQ_CHECK(!XWidget_isHidden(w));        /* 恢复显示。 */
        XClassDelete((XClass*)lv);
        XClassDelete((XClass*)lm);
    }
    XQ_EQ_I64(g_aivIndexWidgetDestroyed, 3);
}

/**
 * @brief      〔2026-11-27 view-base A；2026-12-03 Qt 6.8 对齐修订〕
 *             setSelectionModel 的**所有权**与 NULL/模型门语义（对齐
 *             Qt 6.8 qabstractitemview.cpp:759-762 / 790-828）。
 * @details    对齐依据 `QAbstractItemView::setModel`/`setSelectionModel`
 *             与文档 :776-789：
 *             ① init 缺省模型：视图**自建**且**以视图为 QObject 父**
 *                （qabstractitemview.cpp:759-762 `new QItemSelectionModel(
 *                d->model, this)`，第二参 this 即父）⇒ 随视图析构回收；
 *                `m_selModelOwned` 只是「来源=视图自建」的语义标注，**不驱动
 *                释放**（释放走父子关系）。
 *             ② NULL 入参 = 无效入参（Qt :793 Q_ASSERT / :792 `###` 意图
 *                「if the given model is null, we should use the original
 *                selection model」）⇒ 原模型与全部状态原样保留。旧实现
 *                「NULL ⇒ 懒创建新空模型」不是 Qt 语义，本用例锁其作废。
 *             ③ `selectionModel->model() != d->model` ⇒ qWarning + return
 *                （:796-801）⇒ **拒收**，状态零变化（视图模型、选区、当前
 *                项、入参模型绑定全不变）。**未绑定模型（model()==NULL）
 *                同样拒收**（Qt 的选择模型恒带模型，nullptr != d->model）；
 *                2026-11-27 的「补绑接受」有界差异已作废。
 *             ④ **所有权**：:782-786 文档 "It is up to the application to
 *                delete the old selection model" ⇒ 外部传入的模型**借用**，
 *                视图析构**不删**（本用例在视图析构后继续用该模型证明它还
 *                活着）；**换挂也不删旧模型**（:806-812）——自建缺省模型
 *                换挂后仍存活、视图析构时才随父释放（destroyed 计数 +1）。
 *             每条都用 destroyed 探针计数作证（谁在何时删），不看内部字段。
 */
XQ_TEST(XAbstractItemView, setSelectionModelOwnership)
{
    XAbstractItemView* v;
    XAbstractItemModel* m;
    XAbstractItemModel* other;
    XItemSelectionModel* def;
    XItemSelectionModel* ext;
    XItemSelectionModel* foreign;
    XItemSelectionModel* fresh;
    XObject* probe;
    int keepRow;
    v = XAbstractItemView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    m = XAbstractItemModel_create();
    other = XAbstractItemModel_create();
    XQ_REQUIRE(v != NULL && m != NULL && other != NULL);
    XAbstractItemModel_setDimension(m, 3, 2);
    XAbstractItemModel_setDimension(other, 2, 2);
    XAbstractItemView_setModel_base(v, m);
    probe = XObject_create();
    XQ_REQUIRE(probe != NULL);
    g_aivSelModelDestroyed = 0;

    /* ① init 的缺省选择模型 = **视图自建**，且以视图为 QObject 父
     *    （qabstractitemview.cpp:759-762 `new QItemSelectionModel(model, this)`）。 */
    def = XAbstractItemView_selectionModel(v);
    XQ_REQUIRE(def != NULL);
    XQ_CHECK_MSG(v->m_selModelOwned, "init 的缺省选择模型由视图自建");
    XQ_CHECK_MSG(XObject_parent((XObject*)def) == (XObject*)v,
                 "缺省选择模型以视图为 QObject 父（随视图析构，qt :759-762）");
    XObject_connect((XObject*)def, XSignal(XObject_destroyed_signal), probe,
                    xqAiv_selModelDestroyedSlot, XConnectionType_Direct);

    /* ② NULL = 无效入参（Qt :793 Q_ASSERT / :792 意图）⇒ 原模型原样保留。 */
    XAbstractItemView_setSelectionModel(v, NULL);
    XQ_CHECK_MSG(XAbstractItemView_selectionModel(v) == def,
                 "setSelectionModel(NULL) 保持原模型（不再懒创建）");
    XQ_CHECK_MSG(v->m_selModelOwned, "NULL 入参不改变权属标注");
    XQ_EQ_I64(g_aivSelModelDestroyed, 0);      /* 什么都没被删。 */

    /* ③ 外部（已绑视图模型）入参 ⇒ 采纳 + 借用；**旧的自建模型不删**
     *    （Qt :806-812）：它作为视图子对象继续存活，视图析构时才释放。 */
    ext = XItemSelectionModel_create();
    XQ_REQUIRE(ext != NULL);
    XItemSelectionModel_setModel(ext, m);
    XQ_CHECK(XItemSelectionModel_select(
        ext, 1, 0, XItemSelectionModelSelectionFlag_ClearAndSelect));
    XAbstractItemView_setSelectionModel(v, ext);
    XQ_CHECK(XAbstractItemView_selectionModel(v) == ext);
    XQ_CHECK_MSG(!v->m_selModelOwned, "外部选择模型只借用（视图不删）");
    XQ_EQ_I64(g_aivSelModelDestroyed, 0);      /* ★换挂不再析构旧的自建模型。 */
    XQ_CHECK_MSG(XItemSelectionModel_model(def) == m,
                 "换挂后旧的自建模型仍存活（未被 XClassDelete）");
    XQ_CHECK_MSG(XObject_parent((XObject*)def) == (XObject*)v,
                 "旧的自建模型仍挂在视图子树上");
    /* 旧模型已不再驱动本视图：换挂后改它的当前项不得改写视图当前项
     * （Qt setSelectionModel 的 disconnect 半段，:813-823）。 */
    keepRow = XAbstractItemView_currentRow(v);
    XItemSelectionModel_setCurrentIndex(
        def, 2, 1, XItemSelectionModelSelectionFlag_NoUpdate);
    XQ_EQ_I64(XAbstractItemView_currentRow(v), keepRow);

    /* ④ 模型不符拒收（Qt :796-801）：入参绑在别的模型 ⇒ 视图保持原模型， */
    /*    入参模型的绑定与选区也不被碰（拒收是纯 no-op）。 */
    foreign = XItemSelectionModel_create();
    XQ_REQUIRE(foreign != NULL);
    XItemSelectionModel_setModel(foreign, other);
    XQ_REQUIRE(XItemSelectionModel_select(
        foreign, 0, 0, XItemSelectionModelSelectionFlag_ClearAndSelect));
    XAbstractItemView_setSelectionModel(v, foreign);
    XQ_CHECK_MSG(XAbstractItemView_selectionModel(v) == ext,
                 "选择模型绑在别的模型上 ⇒ 拒收（Qt :796-801）");
    XQ_CHECK_MSG(XItemSelectionModel_model(foreign) == other,
                 "拒收不改变入参模型的绑定");
    XQ_EQ_I64(XItemSelectionModel_selectedCount(foreign), 1);
    XQ_CHECK_MSG(XItemSelectionModel_isSelected(ext, 1, 0),
                 "拒收不改变视图原选择模型的选区");
    XQ_EQ_I64(g_aivSelModelDestroyed, 0);      /* 拒收也是纯 no-op。 */

    /* ⑤ 视图析构：自建缺省模型**随父释放**（destroyed +1，Qt :759-762）；
     *    外部借用模型不删，析构后仍可正常读写（权属在调用方）。 */
    XClassDelete((XClass*)v);
    v = NULL;
    XQ_EQ_I64(g_aivSelModelDestroyed, 1);      /* ★旧自建模型在视图析构时释放。 */
    XQ_CHECK_MSG(XItemSelectionModel_model(ext) == m,
                 "视图析构不解绑外部选择模型");
    XQ_CHECK(XItemSelectionModel_select(
        ext, 2, 1, XItemSelectionModelSelectionFlag_ClearAndSelect));
    XQ_CHECK_MSG(XItemSelectionModel_isSelected(ext, 2, 1),
                 "视图析构后外部选择模型仍可用（未被视图删除）");
    XQ_EQ_I64(g_aivSelModelDestroyed, 1);      /* 借用模型没被视图删。 */
    XClassDelete((XClass*)ext);                /* 调用方自删（Qt :782-786）。 */
    XClassDelete((XClass*)foreign);

    /* ⑥ 只有自建缺省模型的新视图 ⇒ 视图析构释放它（父释放另一侧对照）。 */
    v = XAbstractItemView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XQ_REQUIRE(v != NULL);
    XAbstractItemView_setModel_base(v, m);
    def = XAbstractItemView_selectionModel(v);
    XQ_REQUIRE(def != NULL);
    XQ_REQUIRE(v->m_selModelOwned);
    XObject_connect((XObject*)def, XSignal(XObject_destroyed_signal), probe,
                    xqAiv_selModelDestroyedSlot, XConnectionType_Direct);
    XClassDelete((XClass*)v);
    v = NULL;
    XQ_EQ_I64(g_aivSelModelDestroyed, 2);      /* 自建缺省模型随视图回收。 */

    /* ⑦ 未绑定模型的入参（X 的 create() 形态）⇒ **拒收**（Qt :796-801：
     *    nullptr != d->model；2026-11-27「补绑接受」有界差异已作废）：
     *    视图保持自己的缺省模型、入参不被绑定、无任何对象被删。 */
    v = XAbstractItemView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XQ_REQUIRE(v != NULL);
    XAbstractItemView_setModel_base(v, m);
    def = XAbstractItemView_selectionModel(v);
    XQ_REQUIRE(def != NULL);
    XObject_connect((XObject*)def, XSignal(XObject_destroyed_signal), probe,
                    xqAiv_selModelDestroyedSlot, XConnectionType_Direct);
    fresh = XItemSelectionModel_create();
    XQ_REQUIRE(fresh != NULL);
    XAbstractItemView_setSelectionModel(v, fresh);
    XQ_CHECK_MSG(XAbstractItemView_selectionModel(v) == def,
                 "未绑定模型的入参被拒收（视图保持原模型，Qt :796-801）");
    XQ_CHECK_MSG(XItemSelectionModel_model(fresh) == NULL,
                 "拒收不把入参绑定到视图模型（纯 no-op）");
    XQ_CHECK_MSG(v->m_selModelOwned,
                 "拒收不改变视图模型的权属标注");
    XQ_EQ_I64(g_aivSelModelDestroyed, 2);      /* 拒收没删任何模型。 */
    XClassDelete((XClass*)v);
    v = NULL;
    XQ_EQ_I64(g_aivSelModelDestroyed, 3);      /* 视图缺省模型随父释放。 */
    XQ_CHECK_MSG(XItemSelectionModel_model(fresh) == NULL,
                 "被拒收的游离模型在视图析构后仍存活");
    XClassDelete((XClass*)fresh);

    XClassDelete((XClass*)probe);
    XClassDelete((XClass*)m);
    XClassDelete((XClass*)other);
}

/**
 * @brief      〔2026-11-27 view-base B〕indexWidget 覆盖**活动瞬时编辑器**，
 *             且 setIndexWidget 命中活动编辑器时按 Qt 同指针空操作 / 换件
 *             时收回会话。
 * @details    对齐依据：Qt `editorForIndex` 读 `editorIndexHash`，而瞬时编辑器
 *             **也进这张表**——`QAbstractItemViewPrivate::editor` 收尾
 *             `addEditor(index, w, false)`（qabstractitemview.cpp:4491，
 *             isPersistent=false 只是标记位）⇒
 *             ① `indexWidget(index)`（:3341-3349）在编辑期间返回**正在用的
 *                编辑器**（`d->editorForIndex(index).widget.data()`）；
 *             ② `setIndexWidget` 的同指针门 `if (indexWidget(index) == widget)
 *                return;`（:3314）对活动编辑器同样成立 ⇒ 空操作；
 *             ③ 换成别的控件时走 `d->removeEditor(oldWidget);
 *                oldWidget->removeEventFilter(this); oldWidget->deleteLater();`
 *                （:3316-3321）⇒ 活动会话被收回（本库：m_editor/m_editRow/
 *                m_editCol/m_editCommitted/m_editClosing 清零）、旧编辑器
 *                **延迟删除**（冲刷前未销毁、冲刷后恰一次），新件接管所有权
 *                并摆到 visualRect（:3323-3330）。
 *             〔本库承载差异〕瞬时会话独占 m_editor（不入持久平行表）⇒
 *             `isPersistentEditorOpen` 对活动编辑器恒 false（用例锁定该事实，
 *             免得日后误把两者混为一谈）。
 */
XQ_TEST(XAbstractItemView, indexWidgetSeesActiveEditor)
{
    XAbstractItemView* v = XAbstractItemView_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XQFlagsModel fm;
    XWidget* viewport;
    XWidget* old;
    XWidget* w;
    XObject* probe;
    XRect rect;
    XQ_REQUIRE(v != NULL);
    xqFlagsModel_init(&fm, 0);                  /* Selectable|Enabled|Editable */
    XAbstractItemModel_setDimension(&fm.m_base, 4, 2);
    XAbstractItemView_setModel_base(v, &fm.m_base);
    viewport = XAbstractScrollArea_viewport((XAbstractScrollArea*)v);
    XQ_REQUIRE(viewport != NULL);
    probe = XObject_create();
    XQ_REQUIRE(probe != NULL);
    g_aivIndexWidgetDestroyed = 0;

    /* ① edit() 成功 ⇒ indexWidget 返回**活动瞬时编辑器**（Qt :4491/:3345）。 */
    XQ_CHECK(XAbstractItemView_edit(v, 1, 0));
    old = (XWidget*)v->m_editor;
    XQ_REQUIRE(old != NULL);
    XQ_CHECK_MSG(XAbstractItemView_indexWidget(v, 1, 0) == (void*)old,
                 "编辑期间 indexWidget 应返回活动编辑器（Qt editorForIndex）");
    XQ_CHECK_MSG(XAbstractItemView_indexWidget(v, 1, 1) == NULL,
                 "别的格不受影响（会话坐标精确匹配）");
    XQ_CHECK_MSG(!XAbstractItemView_isPersistentEditorOpen(v, 1, 0),
                 "活动瞬时编辑器不在持久表里（本库承载差异）");

    /* ② 同指针门（Qt :3314）：传活动编辑器本身 = 空操作，会话不被打断。 */
    XAbstractItemView_setIndexWidget(v, 1, 0, old);
    XQ_CHECK(XAbstractItemView_indexWidget(v, 1, 0) == (void*)old);
    XQ_CHECK_MSG(v->m_editor == old, "同指针空操作不得清会话");
    XQ_CHECK(XAbstractItemView_isEditing(v));

    /* ③ 换件：活动编辑器按 Qt :3316-3321 收回（会话清零 + deleteLater），
     *    新件接管所有权并摆到 visualRect（:3323-3330）。 */
    XObject_connect((XObject*)old, XSignal(XObject_destroyed_signal), probe,
                    xqAiv_indexWidgetDestroyedSlot, XConnectionType_Direct);
    w = XWidget_create(NULL, 0);
    XQ_REQUIRE(w != NULL);
    XAbstractItemView_setIndexWidget(v, 1, 0, w);
    XQ_CHECK_MSG(v->m_editor == NULL, "替换后活动会话清空（m_editor）");
    XQ_EQ_I64(v->m_editRow, -1);
    XQ_EQ_I64(v->m_editCol, -1);
    XQ_CHECK_MSG(!v->m_editCommitted, "替换后提交标记复位");
    XQ_CHECK(!XAbstractItemView_isEditing(v));
    XQ_CHECK(XAbstractItemView_indexWidget(v, 1, 0) == (void*)w);
    XQ_CHECK_MSG(XWidget_parentWidget(w) == viewport,
                 "新件接管所有权：parent 应为 viewport");
    XQ_REQUIRE(XAbstractItemView_visualRect_base(v, 1, 0, &rect));
    XQ_EQ_I64(XWidget_x(w), rect.x);
    XQ_EQ_I64(XWidget_y(w), rect.y);
    XQ_EQ_I64(XWidget_width(w), rect.width);
    XQ_EQ_I64(XWidget_height(w), rect.height);
    /* 新件同样挂销毁探针（下面 NULL 清空要数它）。 */
    XObject_connect((XObject*)w, XSignal(XObject_destroyed_signal), probe,
                    xqAiv_indexWidgetDestroyedSlot, XConnectionType_Direct);
    /* deleteLater 语义：冲刷前旧编辑器仍活（计 0），冲刷后恰销毁一次。 */
    XQ_EQ_I64(g_aivIndexWidgetDestroyed, 0);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
    XQ_EQ_I64(g_aivIndexWidgetDestroyed, 1);
    XQ_CHECK_MSG(XWidget_parentWidget(w) == viewport, "新件不随旧件销毁");

    /* ④ NULL 清空既有语义不变（槽位置空 + 旧件 deleteLater）。 */
    XAbstractItemView_setIndexWidget(v, 1, 0, NULL);
    XQ_CHECK(XAbstractItemView_indexWidget(v, 1, 0) == NULL);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
    XQ_EQ_I64(g_aivIndexWidgetDestroyed, 2);

    XClassDelete((XClass*)probe);
    /* 模型是栈对象（视图借用）⇒ 先销视图再反初始化模型。 */
    XClassDelete((XClass*)v);
    XClassDeinit((XClass*)&fm);
}

/** @brief 持久编辑器的 edit 复用与尺寸计入（2026-11-24 V5 收口批）：
 *         ① 对已开持久编辑器的格子再 edit() ⇒ **不新建瞬时编辑器**、返回
 *         true、焦点落在持久编辑器上（Qt qabstractitemview.cpp:2754-2769
 *         持久短路先于 shouldEdit；此前 X 会叠一个瞬时编辑器，终审
 *         medium 发现 · 探针实证 lineedits 1→2）；
 *         ② sizeHintForRow/Column 计入持久编辑器（Qt editorForIndex 含
 *         indexEditorHash ⇒ :3192/:3223；此前只查瞬时 m_editor，终审
 *         medium 发现 · 探针实证 sizeHint 不随持久编辑器增长）。 */
XQ_TEST(XAbstractItemView, persistentEditorEditReuseAndSizeHint)
{
    XAbstractItemView* v = XAbstractItemView_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XWidget* e;
    int wNoEditor;
    int hNoEditor;
    int wWith;
    int hWith;
    XQ_REQUIRE(v != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 2, 2);
    XAbstractItemView_setModel_base(v, m);
    XAbstractItemView_setItemsEditable(v, true);

    /* 基线尺寸（无编辑器）。 */
    wNoEditor = XAbstractItemView_sizeHintForColumn(v, 0);
    hNoEditor = XAbstractItemView_sizeHintForRow(v, 0);
    XQ_CHECK(wNoEditor >= 0 && hNoEditor >= 0);

    XAbstractItemView_openPersistentEditor(v, 0, 0);
    XQ_CHECK(XAbstractItemView_isPersistentEditorOpen(v, 0, 0));
    e = (XWidget*)xqAiv_findShownEditor((const XWidget*)v);
    XQ_REQUIRE(e != NULL);

    /* ① edit() 复用：不新建瞬时会话，返回 true，持久编辑器仍在。 */
    XQ_CHECK(XAbstractItemView_edit(v, 0, 0));
    XQ_CHECK(v->m_editor == NULL);            /* 无瞬时叠加 */
    XQ_CHECK(XAbstractItemView_isPersistentEditorOpen(v, 0, 0));
    XQ_CHECK(!XWidget_isHidden(e));
    /* 只有一个行编辑器控件（未叠加第二个）。 */
    {
        XObjectList* list = XObject_findChildren_class(
            (const XObject*)v, NULL, XLineEdit_class_init(),
            XFindChildOption_ChildrenRecursively);
        XQ_REQUIRE(list != NULL);
        XQ_EQ_SIZE(XContainer_size_base((const XContainer*)list), 1);
        XClassDelete((XClass*)list);
    }

    /* ② 尺寸计入：持久编辑器存在时行/列尺寸提示不小于其自身尺寸。 */
    wWith = XAbstractItemView_sizeHintForColumn(v, 0);
    hWith = XAbstractItemView_sizeHintForRow(v, 0);
    XQ_CHECK(wWith >= XWidget_sizeHint_base(e).width);
    XQ_CHECK(hWith >= XWidget_height(e));
    XQ_CHECK(wWith >= wNoEditor);
    XQ_CHECK(hWith >= hNoEditor);

    XAbstractItemView_closePersistentEditor(v, 0, 0);
    (void)XCoreApplication_processEvents(XEventLoop_AllEvents);
    XClassDelete((XClass*)v);
    XClassDelete((XClass*)m);
}

/**
 * @brief iconSize 真消费（2026-11-22）：setIconSize 写进委托选项的
 *        m_decorationSize，负轴回落样式 PM_SmallIconSize。
 * @details Qt 事实源 qabstractitemview.cpp:3903-3930（initViewItemOption：
 *          iconSize 有效→decorationSize=iconSize，否则取样式
 *          PM_SmallIconSize）与 :1622-1629（setIconSize 发
 *          iconSizeChanged）。X 侧落点为
 *          XAbstractItemView_initViewItemOption_base；**只断言选项被写入
 *          这一层**，不断言图标被缩放（主绘制仍走派生视图 XImage 原尺寸
 *          自绘，属有界差异）。
 */
#if XSTYLE_ON
XQ_TEST(XAbstractItemView, iconSizeFeedsDecorationSize)
{
    XAbstractItemView* v = XAbstractItemView_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XStyleOptionViewItem opt;
    int pm;
    XQ_REQUIRE(v != NULL);

    /* ① 缺省 (-1,-1)（Qt QSize() 无效哨兵）→ decorationSize 写样式
     * PM_SmallIconSize（不写死 16：DPI/样式可不同，同 Qt :3914-3918）。
     * [按值返回 2026-11-25] iconSize() 改按值返回 XSize（Qt 同形）。 */
    {
        XSize icon = XAbstractItemView_iconSize(v);
        XQ_CHECK(icon.width == -1 && icon.height == -1);
    }
    pm = XStyle_pixelMetric_base(XWidget_style((const XWidget*)v),
                                 XStylePM_SmallIconSize, NULL);
    XQ_CHECK(pm > 0);
    XStyleOptionViewItem_init(&opt, XStyleCE_ItemViewItem);
    XAbstractItemView_initViewItemOption_base(v, &opt);
    XQ_EQ_I64(opt.m_decorationSize.width, pm);
    XQ_EQ_I64(opt.m_decorationSize.height, pm);
    /* 同入口按 Qt 原文填齐装饰位置/对齐/显示对齐/省略模式。 */
    XQ_EQ_I64(opt.m_decorationPosition, XStyleOptionViewItemPosition_Left);
    XQ_EQ_I64(opt.m_decorationAlignment, XPAINTER_TEXT_ALIGN_CENTER);
    XQ_EQ_I64(opt.m_displayAlignment,
              XPAINTER_TEXT_ALIGN_LEFT | XPAINTER_TEXT_ALIGN_VCENTER);
    XQ_EQ_I64(opt.m_textElideMode, v->m_textElideMode);

    /* ② setIconSize 往返 → 下一帧 option 拿到新尺寸（真消费一步）。 */
    XAbstractItemView_setIconSize(v, 24, 28);
    XStyleOptionViewItem_init(&opt, XStyleCE_ItemViewItem);
    XAbstractItemView_initViewItemOption_base(v, &opt);
    XQ_EQ_I64(opt.m_decorationSize.width, 24);
    XQ_EQ_I64(opt.m_decorationSize.height, 28);

    /* ③ 负轴 = Qt QSize 无效尺寸哨兵 → 整组回落样式 PM_SmallIconSize。
     *    Qt 按整个 QSize 判 isValid（两轴均 >=0，qsize.h:127）：任一轴负
     *    即整组取样式 PM 方形（不是逐轴回落）。样式度量真值由
     *    XStyle_pixelMetric_base 取，不写死 16（DPI 缩放下可能不是 16）。*/
    pm = XStyle_pixelMetric_base(XWidget_style((const XWidget*)v),
                                 XStylePM_SmallIconSize, NULL);
    XQ_CHECK(pm > 0);
    XAbstractItemView_setIconSize(v, -1, 20);
    {
        XSize icon = XAbstractItemView_iconSize(v);
        /* 负轴被存为哨兵（Qt QSize 口径）。 */
        XQ_CHECK(icon.width == -1 && icon.height == 20);
    }
    XStyleOptionViewItem_init(&opt, XStyleCE_ItemViewItem);
    XAbstractItemView_initViewItemOption_base(v, &opt);
    XQ_EQ_I64(opt.m_decorationSize.width, pm);  /* 整组无效 → 两轴回落 PM。 */
    XQ_EQ_I64(opt.m_decorationSize.height, pm); /* 含正轴 20 也一起回落。 */
    /* (-1,-1) 同口径，两轴都回落。 */
    XAbstractItemView_setIconSize(v, -1, -1);
    XStyleOptionViewItem_init(&opt, XStyleCE_ItemViewItem);
    XAbstractItemView_initViewItemOption_base(v, &opt);
    XQ_EQ_I64(opt.m_decorationSize.width, pm);
    XQ_EQ_I64(opt.m_decorationSize.height, pm);

    /* ④ 负尺寸变化也发 iconSizeChanged（Qt setIconSize 单入口语义）。 */
    g_aivIconSizeHits = 0;
    XObject_connect((XObject*)v,
                    XSignal(XAbstractItemView_iconSizeChanged_signal),
                    (XObject*)v, xqAiv_iconSizeSlot,
                    XConnectionType_Direct);
    XAbstractItemView_setIconSize(v, 32, 32);
    XQ_EQ_I64(g_aivIconSizeHits, 1);
    XQ_CHECK(g_aivIconW == 32 && g_aivIconH == 32);
    XAbstractItemView_setIconSize(v, 0, 32);
    XQ_EQ_I64(g_aivIconSizeHits, 2);
    XAbstractItemView_setIconSize(v, 32, 32);
    XQ_EQ_I64(g_aivIconSizeHits, 3); /* 0 轴合法（Qt QSize 语义）；同值早退。 */

    XClassDelete((XClass*)v);
}
#endif /* XSTYLE_ON */

/* ============ 尺寸提示三入口：委托 sizeHint 口径（2026-11-22 Qt 对齐） ============ */

/* 〔2026-11-22〕对齐依据：
 * - `QAbstractItemView::sizeHintForIndex`（qabstractitemview.cpp:3150-3158）
 *   = `isIndexValid(index)` → `itemDelegateForIndex(index)->sizeHint(option,
 *   index)`（无委托返回无效 QSize()）；
 * - `sizeHintForRow`（:3177-3198）与 `sizeHintForColumn`（:3208-3228）=
 *   逐格问**生效委托** sizeHint 取最大（行方向另计 editor->height()、
 *   列方向另计 editor->sizeHint().width()）；
 * - `QAbstractItemViewPrivate::isIndexValid`（qabstractitemview_p.h:252-254）
 *   只要求 row/column >= 0 且索引属于本模型；`delegateForIndex`
 *   （qabstractitemview_p.h:437-449）解析顺序为 行级 → 列级 → 视图委托。
 * ⇒ 三入口**都不读 visualRect**。本组用例锁三件事：
 *   ① 自定义委托覆写 SizeHint 后三入口返回委托值（不是基类 80×24 网格）；
 *   ② 无委托时回落内建默认委托（文本自然宽 × 字体行高）；
 *   ③ 边界值：无模型/负号/越界 → -1（行/列）与 false+0（索引）；
 *      0 行/0 列的 -1/0 差异照 Qt 原文；负尺寸不占最大（qMax 初值 0）。
 */

#if XSTYLE_ON
XCLASS_DEFINE_BEGING(XQAivHintDelegate)
XCLASS_DEFINE_EXTEND_END(XQAivHintDelegate, XItemDelegate)

/** @brief 受控尺寸探针委托：固定返回 m_hint，并记录收到的选项字段。 */
typedef struct XQAivHintDelegate
{
    XItemDelegate m_base;   /**< 基类；必须是第一个。 */
    XSize m_hint;           /**< SizeHint 覆写槽固定返回的尺寸。 */
    int m_calls;            /**< 覆写槽被调次数。 */
    int m_seenDecoW;        /**< 最近一次 option->m_decorationSize.width。 */
    int m_seenDecoH;        /**< 最近一次 option->m_decorationSize.height。 */
    int m_seenFont;         /**< 最近一次 option->m_font 非空。 */
    int m_seenWidget;       /**< 最近一次 option->m_widget == 发起视图。 */
} XQAivHintDelegate;

/** @brief 探针 SizeHint：记录调用/选项字段并返回预设尺寸。 */
static XSize xqAiv_hintSizeHint(XItemDelegate* self,
                                XStyleOptionViewItem* option,
                                XAbstractItemView* view, int row, int col)
{
    XQAivHintDelegate* probe = (XQAivHintDelegate*)self;
    (void)row;
    (void)col;
    if (!probe) return (XSize){ 0, 0 };
    ++probe->m_calls;
    if (option) {
        probe->m_seenDecoW = option->m_decorationSize.width;
        probe->m_seenDecoH = option->m_decorationSize.height;
        probe->m_seenFont = option->m_font != NULL;
        probe->m_seenWidget = option->m_widget == (const XObject*)view;
    }
    return probe->m_hint;
}

static XVtable* XQAivHintDelegate_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQAivHintDelegate)
    XVTABLE_INHERIT_XCLASS(XItemDelegate);
    XVTABLE_OVERLOAD_DEFAULT(EXItemDelegate_SizeHint, xqAiv_hintSizeHint);
    return XVTABLE_DEFAULT;
}

/** @brief 初始化栈上探针委托（固定尺寸 w×h）。 */
static void xqAiv_hintDelegateInit(XQAivHintDelegate* probe, int w, int h)
{
    if (!probe) return;
    XItemDelegate_init(&probe->m_base);
    XClassSetVtable(probe, XQAivHintDelegate);
    probe->m_hint = (XSize){ w, h };
    probe->m_calls = 0;
    probe->m_seenDecoW = 0;
    probe->m_seenDecoH = 0;
    probe->m_seenFont = 0;
    probe->m_seenWidget = 0;
}

/**
 * @brief 三入口返回**生效委托**的 sizeHint（不是 visualRect 网格），
 *        且解析优先级同 Qt：行级 → 列级 → 视图级。
 */
XQ_TEST(XAbstractItemView, sizeHintUsesDelegateNotVisualRect)
{
    XAbstractItemView* v = XAbstractItemView_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XQAivHintDelegate viewD;
    XQAivHintDelegate rowD;
    XQAivHintDelegate colD;
    XRect rect;
    XFont vf;
    int w = -9;
    int h = -9;
    int textW;
    int lineH;

    XQ_REQUIRE(v != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 2, 3);
    XAbstractItemModel_setData_2(m, 0, 0, "AAAA");
    XAbstractItemModel_setData_2(m, 0, 1, "BBBBBBBBBB");
    XAbstractItemModel_setData_2(m, 1, 0, "CC");
    XAbstractItemModel_setData_2(m, 1, 1, "DDDD");
    XAbstractItemView_setModel_base(v, m);
    xqAiv_hintDelegateInit(&viewD, 61, 47);
    xqAiv_hintDelegateInit(&rowD, 33, 19);
    xqAiv_hintDelegateInit(&colD, 25, 13);

    /* 基线：基类 visualRect 是固定 80×24 网格（证明下面的值不来自它）。 */
    XQ_CHECK(XAbstractItemView_visualRect_base(v, 0, 0, &rect));
    XQ_EQ_I64(rect.width, 80);
    XQ_EQ_I64(rect.height, 24);

    /* ① 无委托 → 内建默认委托：宽 = 该列最宽文本自然宽、高 = 字体行高。 */
    XWidget_ensurePolished((XWidget*)v); /* 与 sizeHintForRow/Column 同序取字体。 */
    vf = XWidget_font((const XWidget*)v);
    textW = XPainter_textWidth(&vf, "BBBBBBBBBB");
    lineH = XPainter_textAscent(&vf) + XPainter_textDescent(&vf);
    XQ_CHECK_MSG(textW > 0 && lineH > 0,
                 "测试前提：字体度量应非零（w=%d h=%d）", textW, lineH);
    XQ_CHECK(XAbstractItemView_sizeHintForIndex(v, 0, 1, &w, &h));
    XQ_EQ_I64(w, textW);
    XQ_EQ_I64(h, lineH);
    XQ_EQ_I64(XAbstractItemView_sizeHintForColumn(v, 1), textW);
    XQ_EQ_I64(XAbstractItemView_sizeHintForRow(v, 0), lineH);
    XClassDeinit((XClass*)&vf);

    /* ② 视图级委托 (61,47)：三入口都返回委托值，不是 visualRect 的 80/24。 */
    XAbstractItemView_setItemDelegate(v, &viewD.m_base);
    XQ_CHECK(XAbstractItemView_sizeHintForIndex(v, 0, 0, &w, &h));
    XQ_EQ_I64(w, 61);
    XQ_EQ_I64(h, 47);
    XQ_EQ_I64(XAbstractItemView_sizeHintForColumn(v, 0), 61);
    XQ_EQ_I64(XAbstractItemView_sizeHintForRow(v, 0), 47);
    XQ_CHECK(viewD.m_calls >= 3);

    /* ③ 选项经 initViewItemOption 构造：iconSize 24×28 进入 decorationSize，
       字体与 widget 已填（同 Qt initViewItemOption 的 font()/widget=this）。 */
    XAbstractItemView_setIconSize(v, 24, 28);
    XQ_CHECK(XAbstractItemView_sizeHintForIndex(v, 0, 0, &w, &h));
    XQ_EQ_I64(viewD.m_seenDecoW, 24);
    XQ_EQ_I64(viewD.m_seenDecoH, 28);
    XQ_EQ_I64(viewD.m_seenFont, 1);
    XQ_EQ_I64(viewD.m_seenWidget, 1);

    /* ④ 解析优先级：行级 > 列级 > 视图级（Qt delegateForIndex）。 */
    XAbstractItemView_setItemDelegateForColumn(v, 0, &colD.m_base);
    XAbstractItemView_setItemDelegateForRow(v, 1, &rowD.m_base);
    XQ_CHECK(XAbstractItemView_sizeHintForIndex(v, 1, 0, &w, &h));
    XQ_CHECK(w == 33 && h == 19);           /* 行级优先于列级/视图级。 */
    XQ_CHECK(XAbstractItemView_sizeHintForIndex(v, 0, 0, &w, &h));
    XQ_CHECK(w == 25 && h == 13);           /* 列级优先于视图级。 */
    XQ_CHECK(XAbstractItemView_sizeHintForIndex(v, 0, 1, &w, &h));
    XQ_CHECK(w == 61 && h == 47);           /* 无覆盖 → 视图级。 */
    /* Row/Column 逐格取最大（每格生效委托可以不同）：
       row0 = 列0→colD(高13)、列1/2→viewD(高47) ⇒ 47；
       row1 = 行级 rowD(高19) 覆盖整行 ⇒ 19；
       col0 = 行0→colD(宽25)、行1→rowD(宽33) ⇒ 33；
       col1 = 行0→viewD(宽61)、行1→rowD(宽33) ⇒ 61。 */
    XQ_EQ_I64(XAbstractItemView_sizeHintForRow(v, 0), 47);
    XQ_EQ_I64(XAbstractItemView_sizeHintForRow(v, 1), 19);
    XQ_EQ_I64(XAbstractItemView_sizeHintForColumn(v, 0), 33);
    XQ_EQ_I64(XAbstractItemView_sizeHintForColumn(v, 1), 61);

    /* 委托为借用承载：先销视图（连带懒创建的内建默认委托），再销模型/探针。 */
    XClassDelete((XClass*)v);
    XClassDelete((XClass*)m);
    XClassDeinit((XClass*)&viewD);
    XClassDeinit((XClass*)&rowD);
    XClassDeinit((XClass*)&colD);
}

/**
 * @brief 边界值按 Qt 原文：无模型/越界 -1、索引 false+0；0 行/0 列的
 *        -1 与 0 差异；负尺寸委托不占最大。
 */
XQ_TEST(XAbstractItemView, sizeHintBoundariesFollowQt)
{
    XAbstractItemView* v = XAbstractItemView_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XQAivHintDelegate neg;
    int w = -9;
    int h = -9;

    XQ_REQUIRE(v != NULL && m != NULL);

    /* ① 无模型：行/列 -1（Qt 文档「no model ⇒ -1」）、索引 false。 */
    XQ_EQ_I64(XAbstractItemView_sizeHintForColumn(v, 0), -1);
    XQ_EQ_I64(XAbstractItemView_sizeHintForRow(v, 0), -1);
    XQ_CHECK(!XAbstractItemView_sizeHintForIndex(v, 0, 0, &w, &h));
    XQ_CHECK(w == 0 && h == 0);

    XAbstractItemModel_setDimension(m, 2, 3);
    XAbstractItemView_setModel_base(v, m);
    /* ② 负号/越界：-1；索引 false 且输出置 0（对应 Qt 无效 QSize()）。 */
    XQ_EQ_I64(XAbstractItemView_sizeHintForColumn(v, -1), -1);
    XQ_EQ_I64(XAbstractItemView_sizeHintForColumn(v, 3), -1);
    XQ_EQ_I64(XAbstractItemView_sizeHintForRow(v, -1), -1);
    XQ_EQ_I64(XAbstractItemView_sizeHintForRow(v, 2), -1);
    w = -9;
    h = -9;
    XQ_CHECK(!XAbstractItemView_sizeHintForIndex(v, -1, 0, &w, &h));
    XQ_CHECK(w == 0 && h == 0);
    XQ_CHECK(!XAbstractItemView_sizeHintForIndex(v, 0, -1, &w, &h));
    XQ_CHECK(!XAbstractItemView_sizeHintForIndex(v, 2, 0, &w, &h));
    XQ_CHECK(!XAbstractItemView_sizeHintForIndex(v, 0, 3, &w, &h));

    /* ③ 0 行/0 列：Qt 原文的 -1 与 0 差异——
       sizeHintForRow(0) 先判 `row >= rowCount` ⇒ 0 行模型返回 -1；
       sizeHintForColumn(0) 列有效、循环不执行 ⇒ 返回初值 0。
       0 列模型对称（列 -1、行 0）。 */
    XAbstractItemModel_setDimension(m, 0, 3);
    XQ_EQ_I64(XAbstractItemView_sizeHintForRow(v, 0), -1);
    XQ_EQ_I64(XAbstractItemView_sizeHintForColumn(v, 0), 0);
    XQ_CHECK(!XAbstractItemView_sizeHintForIndex(v, 0, 0, &w, &h));
    XAbstractItemModel_setDimension(m, 2, 0);
    XQ_EQ_I64(XAbstractItemView_sizeHintForColumn(v, 0), -1);
    XQ_EQ_I64(XAbstractItemView_sizeHintForRow(v, 0), 0);
    XQ_CHECK(!XAbstractItemView_sizeHintForIndex(v, 0, 0, &w, &h));

    /* ④ 委托返回负值不占最大：行/列以 0 为初值 qMax ⇒ 0；
       索引按 Qt 原样返回委托结果（bool 只表达「索引有效」）。 */
    xqAiv_hintDelegateInit(&neg, -5, -7);
    XAbstractItemModel_setDimension(m, 1, 1);
    XAbstractItemView_setItemDelegate(v, &neg.m_base);
    XQ_EQ_I64(XAbstractItemView_sizeHintForColumn(v, 0), 0);
    XQ_EQ_I64(XAbstractItemView_sizeHintForRow(v, 0), 0);
    XQ_CHECK(XAbstractItemView_sizeHintForIndex(v, 0, 0, &w, &h));
    XQ_EQ_I64(w, -5);
    XQ_EQ_I64(h, -7);

    XClassDelete((XClass*)v);
    XClassDelete((XClass*)m);
    XClassDeinit((XClass*)&neg);
}

/**
 * @brief 行/列尺寸提示计入打开编辑器的贡献（Qt sizeHintForRow 的
 *        `editor->height()` 与 sizeHintForColumn 的
 *        `editor->sizeHint().width()` 两条分支，qabstractitemview.cpp:
 *        3192-3193 / 3223-3224）。
 */
XQ_TEST(XAbstractItemView, sizeHintIncludesOpenEditor)
{
    XAbstractItemView* v = XAbstractItemView_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XQAivHintDelegate small;
    int h;
    int editorW;

    XQ_REQUIRE(v != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 2, 2);
    XAbstractItemModel_setData_2(m, 0, 0, "a");
    XAbstractItemModel_setData_2(m, 0, 1, "b");
    XAbstractItemView_setModel_base(v, m);
    XAbstractItemView_setItemsEditable(v, true);
    /* 委托只给 1×1（远小于编辑器贡献）⇒ 下面测到的差值只可能来自编辑器
       分支（探针沿用基类缺省 createEditor，仍造 XLineEdit）。 */
    xqAiv_hintDelegateInit(&small, 1, 1);
    XAbstractItemView_setItemDelegate(v, &small.m_base);

    XQ_CHECK(XAbstractItemView_edit(v, 0, 0));
    XQ_CHECK(v->m_editor != NULL);
    /* 行方向：Qt 取 editor->height()（实际高）⇒ 拉高到 55 应进入行高。 */
    XWidget_resize(v->m_editor, 120, 55);
    h = XAbstractItemView_sizeHintForRow(v, 0);
    XQ_CHECK_MSG(h >= 55,
                 "行尺寸提示应计入编辑器实际高（Qt editor->height() 分支），"
                 "h=%d", h);
    /* 无编辑器的行只剩委托给出的 1。 */
    XQ_EQ_I64(XAbstractItemView_sizeHintForRow(v, 1), 1);
    /* 列方向：Qt 取 editor->sizeHint().width()（不是实际宽）⇒ 结果等于
       编辑器自身 sizeHint 宽（≥40）而不是 resize 后的 120，也不是委托的 1。 */
    editorW = XWidget_sizeHint_base(v->m_editor).width;
    XQ_CHECK_MSG(editorW > 1, "测试前提：XLineEdit sizeHint 宽应 >1，w=%d",
                 editorW);
    XQ_EQ_I64(XAbstractItemView_sizeHintForColumn(v, 0), editorW);
    XQ_EQ_I64(XAbstractItemView_sizeHintForColumn(v, 1), 1);

    XAbstractItemView_reset(v);
    XQ_CHECK(!XAbstractItemView_isEditing(v));
    XClassDelete((XClass*)v);
    XClassDelete((XClass*)m);
    XClassDeinit((XClass*)&small);
}
#endif /* XSTYLE_ON */

/* ==================== ⑪ currentChanged 重置选择锚点（2026-11-25） ========== */

/** @brief 程序化 setCurrentIndex 后锚点跟到新当前项（Qt
 *         qabstractitemview.cpp:3832-3835：命令不含 Current 时重置
 *         currentSelectionStartIndex）。旧实现不重置 ⇒ 后续 Shift 扩选
 *         从 -1/旧锚出发。 */
XQ_TEST(XAbstractItemView, currentChangedResetsSelectionAnchor)
{
    XAbstractItemView* v = XAbstractItemView_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XQ_REQUIRE(v != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 10, 2);
    XAbstractItemView_setModel_base(v, m);
    XAbstractItemView_setSelectionMode(
        v, XAbstractItemViewSelectionMode_ExtendedSelection);
    /* 基线：锚未设置。 */
    XQ_EQ_I64(v->m_selectionAnchorRow, -1);
    XAbstractItemView_setCurrentIndex(v, 5, 0);
    XQ_EQ_I64(v->m_selectionAnchorRow, 5);
    XQ_EQ_I64(v->m_selectionAnchorCol, 0);
    /* 再换一格 ⇒ 锚跟随（同 Qt）。 */
    XAbstractItemView_setCurrentIndex(v, 2, 1);
    XQ_EQ_I64(v->m_selectionAnchorRow, 2);
    XQ_EQ_I64(v->m_selectionAnchorCol, 1);
    XClassDelete((XClass*)v);
    XClassDelete((XClass*)m);
}

/* ============ G1a/G1b/G1c：提槽回归（2026-11-25） ============ */

/* 〔2026-11-25 G1a/G1b/G1c 回归〕本组锁五件事（Qt 6.8.3 依据）：
   ① `itemDelegateForIndex` virtual const（qabstractitemview.h:198；缺省
      qabstractitemview.cpp:1034-1038）——派生覆写生效 + 行级→列级→默认
      回落；
   ② `selectAll` public slot virtual（:208；缺省 :1199-1217）——覆写替换
      与按模式分支缺省；
   ③ `horizontalScrollbarValueChanged` protected virtual（:229；缺省
      :2903-2910）——**此前连实现都没有**；本批补槽 + 缺省 + 水平滚动条
      valueChanged 接线，锁「滚到最右取增量」与派生覆写；
   ④ `startDrag` protected virtual（:269；缺省 :3856-3888）——mouseMove 的
      拖出分支改经虚槽分派，派生覆写可定制拖取；
   ⑤ `edit(index, trigger, event)` protected virtual（:263；缺省
      :2754-2811）——两参公开入口以 (AllEditTriggers,NULL) 转调（同 Qt
      公共槽 :1231-1238），交互路径传真实 trigger/事件。

   夹具 `XQG1View` 对五槽各记「命中次数 + 实参 + 是否回落父类」，另用
   `XQDragFlagModel`（flags 含 ItemIsDragEnabled）驱动 mouseMove 的拖出
   分支；`XQFlagsModel`（含 Editable）驱动编辑路径。 */

/* ---- 派生视图夹具（五槽覆写，全部可配「是否回落父类」） ---- */

XCLASS_DEFINE_BEGING(XQG1View)
XCLASS_DEFINE_EXTEND_END(XQG1View, XAbstractItemView)

/** @brief G1a/G1b/G1c 提槽回归夹具视图。 */
typedef struct XQG1View
{
    XAbstractItemView m_base;      /**< 基类成员；必须是第一个。 */
    int m_delegateHits;            /**< itemDelegateForIndex 覆写命中次数。 */
    int m_delegateRow;             /**< 最近一次 row 实参。 */
    int m_delegateCol;             /**< 最近一次 col 实参。 */
    void* m_delegateReturn;        /**< 非 NULL：覆写直接返回它（哨兵）。 */
    void* m_delegateParentOut;     /**< 回落父类时的返回值（观测父解析）。 */
    int m_selectAllHits;           /**< selectAll 覆写命中次数。 */
    int m_selectAllCallParent;     /**< 1=覆写内回落父类。 */
    int m_hScrollHits;             /**< horizontalScrollbarValueChanged 命中。 */
    int m_hScrollValue;            /**< 最近一次 value 实参。 */
    int m_hScrollCallParent;       /**< 1=覆写内回落父类。 */
    int m_startDragHits;           /**< startDrag 覆写命中次数。 */
    int m_startDragActions;        /**< 最近一次 supportedActions 实参。 */
    int m_editHits;                /**< edit 覆写命中次数。 */
    int m_editRow;                 /**< 最近一次 row 实参。 */
    int m_editCol;                 /**< 最近一次 col 实参。 */
    int m_editTrigger;             /**< 最近一次 trigger 实参。 */
    XEvent* m_editEvent;           /**< 最近一次 event 实参（借用）。 */
    int m_editCallParent;          /**< 1=覆写内回落父类。 */
} XQG1View;

/** @brief itemDelegateForIndex 覆写（:198，const）：记命中/坐标 + 可选哨兵/回落。 */
static void* xqG1View_itemDelegateForIndex(const XQG1View* self, int row,
                                           int col)
{
    XQG1View* probe = (XQG1View*)self; /* 测试夹具惯用：内部可写（不改公共签名）。 */
    if (!probe) return NULL;
    ++probe->m_delegateHits;
    probe->m_delegateRow = row;
    probe->m_delegateCol = col;
    if (probe->m_delegateReturn) return probe->m_delegateReturn;
    probe->m_delegateParentOut = XClass_Parent(
        XAbstractItemView, EXAbstractItemView_ItemDelegateForIndex,
        void* (*)(const XAbstractItemView*, int, int))(&self->m_base, row,
                                                       col);
    return probe->m_delegateParentOut;
}

/** @brief selectAll 覆写（:208）：记命中 + 可选回落。 */
static void xqG1View_selectAll(XQG1View* self)
{
    if (!self) return;
    ++self->m_selectAllHits;
    if (self->m_selectAllCallParent)
        XClass_Parent(XAbstractItemView, EXAbstractItemView_SelectAll,
                      void (*)(XAbstractItemView*))(&self->m_base);
}

/** @brief horizontalScrollbarValueChanged 覆写（:229）：记命中/实参 + 可选回落。 */
static void xqG1View_horizontalScrollbarValueChanged(XQG1View* self, int value)
{
    if (!self) return;
    ++self->m_hScrollHits;
    self->m_hScrollValue = value;
    if (self->m_hScrollCallParent)
        XClass_Parent(
            XAbstractItemView,
            EXAbstractItemView_HorizontalScrollbarValueChanged,
            void (*)(XAbstractItemView*, int))(&self->m_base, value);
}

#if XWINDOWEVENT_ON
/** @brief startDrag 覆写（:269）：只记命中/动作位（**不回落**——父类会真起
 *         拖放引擎，测试环境不得拉起平台拖出）。 */
static void xqG1View_startDrag(XQG1View* self, int supportedActions)
{
    if (!self) return;
    ++self->m_startDragHits;
    self->m_startDragActions = supportedActions;
}
#endif /* XWINDOWEVENT_ON */

/** @brief edit 覆写（:263 三参）：记命中/四参 + 可选回落（真开编辑器）。 */
static bool xqG1View_edit(XQG1View* self, int row, int col, int trigger,
                          XEvent* event)
{
    if (!self) return false;
    ++self->m_editHits;
    self->m_editRow = row;
    self->m_editCol = col;
    self->m_editTrigger = trigger;
    self->m_editEvent = event;
    if (!self->m_editCallParent) return true;
    return XClass_Parent(XAbstractItemView, EXAbstractItemView_Edit,
                         bool (*)(XAbstractItemView*, int, int, int,
                                  XEvent*))(&self->m_base, row, col, trigger,
                                            event);
}

static XVtable* XQG1View_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQG1View)
    XVTABLE_INHERIT_XCLASS(XAbstractItemView);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_ItemDelegateForIndex,
                             xqG1View_itemDelegateForIndex);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_SelectAll,
                             xqG1View_selectAll);
    XVTABLE_OVERLOAD_DEFAULT(
        EXAbstractItemView_HorizontalScrollbarValueChanged,
        xqG1View_horizontalScrollbarValueChanged);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_Edit, xqG1View_edit);
#if XWINDOWEVENT_ON
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemView_StartDrag,
                             xqG1View_startDrag);
#endif /* XWINDOWEVENT_ON */
    return XVTABLE_DEFAULT;
}

/** @brief 创建夹具视图（堆对象；派生字段逐个点名赋值）。 */
static XQG1View* XQG1View_create(void)
{
    XQG1View* v = (XQG1View*)XMemory_malloc(sizeof(XQG1View),
                                            XCLASS_DEFAULT_MEMORY_TYPE);
    if (!v) return NULL;
    XAbstractItemView_init(&v->m_base, NULL, 0);
    XClassSetVtable(v, XQG1View);
    v->m_delegateHits = 0;
    v->m_delegateRow = -1;
    v->m_delegateCol = -1;
    v->m_delegateReturn = NULL;
    v->m_delegateParentOut = NULL;
    v->m_selectAllHits = 0;
    v->m_selectAllCallParent = 0;
    v->m_hScrollHits = 0;
    v->m_hScrollValue = -1;
    v->m_hScrollCallParent = 0;
    v->m_startDragHits = 0;
    v->m_startDragActions = 0;
    v->m_editHits = 0;
    v->m_editRow = -1;
    v->m_editCol = -1;
    v->m_editTrigger = -1;
    v->m_editEvent = NULL;
    v->m_editCallParent = 1;
    Set_Class_Memory(v, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(v, true);
    return v;
}

/* ---- 拖出探针模型（flags 含 ItemIsDragEnabled） ---- */

XCLASS_DEFINE_BEGING(XQDragFlagModel)
XCLASS_DEFINE_EXTEND_END(XQDragFlagModel, XAbstractItemModel)

/** @brief flags 含 ItemIsDragEnabled 的最小派生模型（驱动 mouseMove 拖出分支）。 */
typedef struct XQDragFlagModel
{
    XAbstractItemModel m_base;
} XQDragFlagModel;

static int xqDragFlagModel_flags(const XAbstractItemModel* self, int row,
                                 int col)
{
    int base = XClass_Parent(XAbstractItemModel, EXAbstractItemModel_Flags,
                             int (*)(const XAbstractItemModel*, int, int))(
        self, row, col);
    if (base == XItemFlag_NoItemFlags) return base;
    return base | XItemFlag_ItemIsDragEnabled;
}

static void xqDragFlagModel_deinit(XQDragFlagModel* self)
{
    if (!self) return;
    XClass_Parent(XAbstractItemModel, EXClass_Deinit,
                  void (*)(XAbstractItemModel*))(&self->m_base);
}

static XVtable* XQDragFlagModel_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQDragFlagModel)
    XVTABLE_INHERIT_XCLASS(XAbstractItemModel);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, xqDragFlagModel_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_Flags,
                             xqDragFlagModel_flags);
    return XVTABLE_DEFAULT;
}

static void xqDragFlagModel_init(XQDragFlagModel* self, int rows, int cols)
{
    if (!self) return;
    XAbstractItemModel_init(&self->m_base);
    XClassSetVtable(self, XQDragFlagModel);
    XAbstractItemModel_setDimension(&self->m_base, rows, cols);
}

/* ---- ① itemDelegateForIndex（:198） ---- */

/**
 * @brief G1a①：`itemDelegateForIndex` 已提槽且派生覆写生效，缺省解析链
 *        （行级 → 列级 → 视图默认）逐层可辨。
 * @details Qt 依据：qabstractitemview.h:198
 *          `virtual QAbstractItemDelegate *itemDelegateForIndex(const
 *          QModelIndex &index) const;`；Qt 缺省 qabstractitemview.cpp:
 *          1034-1038 取 itemDelegateForRow → itemDelegateForColumn →
 *          itemDelegate（私有解析 qabstractitemview_p.h:437-449）。本库此前是
 *          普通函数（.c 原 :1448），本批提槽。
 */
XQ_TEST(XAbstractItemView, itemDelegateForIndexIsVirtual)
{
    XQG1View* v = XQG1View_create();
    XAbstractItemModel* m = XAbstractItemModel_create();
    XItemDelegate* rowD = XItemDelegate_create();
    XItemDelegate* colD = XItemDelegate_create();
    XItemDelegate* defD = XItemDelegate_create();
    void* got;
    XQ_REQUIRE(v != NULL && m != NULL && rowD != NULL && colD != NULL &&
               defD != NULL);
    XAbstractItemModel_setDimension(m, 3, 3);
    XAbstractItemView_setModel_base((XAbstractItemView*)v, m);

    /* ① 槽已注册（能力面）。 */
    XQ_CHECK(XClassGetVirtualFunc(v, EXAbstractItemView_ItemDelegateForIndex,
                                  void* (*)(const XAbstractItemView*, int,
                                            int)) != NULL);

    /* ② 派生覆写生效：返回值被采用（哨兵），实参如实。 */
    v->m_delegateReturn = (void*)m; /* 任意非 NULL 哨兵（不是委托，别消费）。 */
    got = XAbstractItemView_itemDelegateForIndex((XAbstractItemView*)v, 1, 2);
    XQ_CHECK_MSG(got == (void*)m, "派生覆写的返回值未被采用 got=%p", got);
    XQ_EQ_I64(v->m_delegateHits, 1);
    XQ_EQ_I64(v->m_delegateRow, 1);
    XQ_EQ_I64(v->m_delegateCol, 2);

    /* ③ 回落父类（XClass_Parent）：行级 → 列级 → 默认。 */
    v->m_delegateReturn = NULL;
    XAbstractItemView_setItemDelegateForRow((XAbstractItemView*)v, 0, rowD);
    XAbstractItemView_setItemDelegateForColumn((XAbstractItemView*)v, 1, colD);
    XAbstractItemView_setItemDelegate((XAbstractItemView*)v, defD);
    got = XAbstractItemView_itemDelegateForIndex((XAbstractItemView*)v, 0, 1);
    XQ_CHECK_MSG(got == (void*)rowD, "行级优先未生效 got=%p", got);
    XQ_CHECK(v->m_delegateParentOut == (void*)rowD);
    got = XAbstractItemView_itemDelegateForIndex((XAbstractItemView*)v, 1, 1);
    XQ_CHECK_MSG(got == (void*)colD, "列级回落未生效 got=%p", got);
    got = XAbstractItemView_itemDelegateForIndex((XAbstractItemView*)v, 2, 2);
    XQ_CHECK_MSG(got == (void*)defD, "视图默认回落未生效 got=%p", got);
    XQ_EQ_I64(v->m_delegateHits, 4); /* 4 次都过了覆写（每次都回落父类）。 */

    /* ④ 裸视图（无覆写）= 基类缺省：全未设置 ⇒ NULL；列级命中 ⇒ 列级。 */
    {
        XAbstractItemView* bare = XAbstractItemView_create_ex(
            XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
        XQ_REQUIRE(bare != NULL);
        XAbstractItemModel_setDimension(m, 3, 3);
        XAbstractItemView_setModel_base(bare, m);
        XQ_CHECK(XAbstractItemView_itemDelegateForIndex(bare, 0, 0) == NULL);
        XAbstractItemView_setItemDelegateForColumn(bare, 2, colD);
        XQ_CHECK(XAbstractItemView_itemDelegateForIndex(bare, 0, 2) ==
                 (void*)colD);
        XClassDelete((XClass*)bare);
    }

    XClassDelete((XClass*)v);
    XClassDelete((XClass*)m); /* 模型为借用（setModel 不接管），测试自删。 */
    XClassDelete((XClass*)rowD);
    XClassDelete((XClass*)colD);
    XClassDelete((XClass*)defD);
}

/* ---- ② selectAll（:208） ---- */

/**
 * @brief G1a②：`selectAll` 已提槽——覆写可**替换**语义、回落父类得按模式
 *        分支的 Qt 缺省。
 * @details Qt 依据：qabstractitemview.h:208
 *          `virtual void selectAll();`（public slot）；Qt 缺省
 *          qabstractitemview.cpp:1199-1217（No/Single 空操作，其余模式
 *          一次 ClearAndSelect|behaviorFlags）。本库此前是普通函数
 *          （.c 原 :4004），本批提槽。
 */
XQ_TEST(XAbstractItemView, selectAllIsVirtual)
{
    XQG1View* v = XQG1View_create();
    XAbstractItemModel* m = XAbstractItemModel_create();
    XQ_REQUIRE(v != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 3, 2);
    XAbstractItemView_setModel_base((XAbstractItemView*)v, m);
    XAbstractItemView_setSelectionMode(
        (XAbstractItemView*)v,
        XAbstractItemViewSelectionMode_ExtendedSelection);

    XQ_CHECK(XClassGetVirtualFunc(v, EXAbstractItemView_SelectAll,
                                  void (*)(XAbstractItemView*)) != NULL);

    /* ① 覆写不回落 ⇒ 语义被替换（选择集合不动），命中 1。 */
    v->m_selectAllCallParent = 0;
    XAbstractItemView_selectAll((XAbstractItemView*)v);
    XQ_EQ_I64(v->m_selectAllHits, 1);
    XQ_EQ_I64(XItemSelectionModel_selectedCount(
                  ((XAbstractItemView*)v)->m_selectionModel),
              0);

    /* ② 覆写回落父类 ⇒ Qt 缺省全选（3×2 = 6 格）。 */
    v->m_selectAllCallParent = 1;
    XAbstractItemView_selectAll((XAbstractItemView*)v);
    XQ_EQ_I64(v->m_selectAllHits, 2);
    XQ_EQ_I64(XItemSelectionModel_selectedCount(
                  ((XAbstractItemView*)v)->m_selectionModel),
              6);

    /* ③ 裸视图缺省按模式分支：Extended 全选；Single/NoSelection 空操作。 */
    {
        XAbstractItemView* bare = XAbstractItemView_create_ex(
            XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
        XQ_REQUIRE(bare != NULL);
        XAbstractItemView_setModel_base(bare, m);
        XAbstractItemView_setSelectionMode(
            bare, XAbstractItemViewSelectionMode_ExtendedSelection);
        XAbstractItemView_selectAll(bare);
        XQ_EQ_I64(XItemSelectionModel_selectedCount(bare->m_selectionModel), 6);
        XAbstractItemView_setSelectionMode(
            bare, XAbstractItemViewSelectionMode_SingleSelection);
        XAbstractItemView_selectAll(bare); /* 空操作：不选中任何项。 */
        XQ_EQ_I64(XItemSelectionModel_selectedCount(bare->m_selectionModel), 6);
        XAbstractItemView_setSelectionMode(
            bare, XAbstractItemViewSelectionMode_NoSelection);
        XAbstractItemView_clearSelection(bare);
        XAbstractItemView_selectAll(bare);
        XQ_EQ_I64(XItemSelectionModel_selectedCount(bare->m_selectionModel), 0);
        XClassDelete((XClass*)bare);
    }

    XClassDelete((XClass*)v);
    XClassDelete((XClass*)m);
}

/* ---- ③ horizontalScrollbarValueChanged（:229） ---- */

/**
 * @brief G1a③：水平滚动条 `valueChanged` **真的接进了**新虚槽——滚到最右
 *        触发 canFetchMore/fetchMore（Qt qabstractitemview.cpp:2903-2910），
 *        派生覆写生效且回落父类得同一缺省。
 * @details 本库此前水平侧**连实现都没有**（只有垂直侧前批槽）；本批补
 *          槽 + 缺省 + 接线。缺省还做与垂直侧对称的持久编辑器几何重摆
 *          （库内适配，见 .c 注）。
 */
XQ_TEST(XAbstractItemView, horizontalScrollbarValueChangedSlot)
{
    XQG1View* v = XQG1View_create();
    XQFetchModel fm;
    XScrollBar* hbar;
    XQ_REQUIRE(v != NULL);
    xqFetchModel_init(&fm, 50, 1, 10, 80);
    XAbstractItemView_setModel_base((XAbstractItemView*)v, &fm.m_base);
    hbar = XAbstractScrollArea_horizontalScrollBar((XAbstractScrollArea*)v);
    XQ_REQUIRE(hbar != NULL);

    XQ_CHECK(XClassGetVirtualFunc(
                 v, EXAbstractItemView_HorizontalScrollbarValueChanged,
                 void (*)(XAbstractItemView*, int)) != NULL);

    /* 派生覆写不回落 ⇒ 取数不发生（证明覆写替换了默认）。 */
    v->m_hScrollCallParent = 0;
    XScrollBar_setRange(hbar, 0, 1000);
    XScrollBar_setValue(hbar, 1000);
    XQ_EQ_I64(v->m_hScrollHits, 1);
    XQ_EQ_I64(v->m_hScrollValue, 1000);
    XQ_EQ_I64(fm.m_fetchHits, 0);

    /* 派生覆写回落父类 ⇒ 缺省判定：恰在最右 + canFetchMore ⇒ 取一批。 */
    v->m_hScrollCallParent = 1;
    XScrollBar_setValue(hbar, 900);
    XQ_EQ_I64(fm.m_fetchHits, 0); /* 未到最右不取。 */
    XScrollBar_setValue(hbar, 1000);
    XQ_EQ_I64(fm.m_fetchHits, 1);
    XQ_EQ_I64(XAbstractItemModel_rowCount(&fm.m_base), 60);
    XQ_EQ_I64(v->m_hScrollHits, 3);
    XQ_EQ_I64(v->m_hScrollValue, 1000);

    /* 值不变重复 setValue(max) 不发射 ⇒ 不再取；离开再回 ⇒ 第二次取。 */
    XScrollBar_setValue(hbar, 1000);
    XQ_EQ_I64(fm.m_fetchHits, 1);
    XScrollBar_setValue(hbar, 900);
    XScrollBar_setValue(hbar, 1000);
    XQ_EQ_I64(fm.m_fetchHits, 2);
    XQ_EQ_I64(XAbstractItemModel_rowCount(&fm.m_base), 70);

    /* 裸视图缺省（无覆写）：同一信号链直达缺省实现。 */
    {
        XAbstractItemView* bare = XAbstractItemView_create_ex(
            XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
        XQFetchModel bfm;
        XScrollBar* bbar;
        XQ_REQUIRE(bare != NULL);
        xqFetchModel_init(&bfm, 10, 1, 5, 20);
        XAbstractItemView_setModel_base(bare, &bfm.m_base);
        bbar = XAbstractScrollArea_horizontalScrollBar(
            (XAbstractScrollArea*)bare);
        XQ_REQUIRE(bbar != NULL);
        XScrollBar_setRange(bbar, 0, 500);
        XScrollBar_setValue(bbar, 500);
        XQ_EQ_I64(bfm.m_fetchHits, 1);
        XQ_EQ_I64(XAbstractItemModel_rowCount(&bfm.m_base), 15);
        /* 垂直轴未动 ⇒ 其缺省不参与（两轴各自接线、互不串）。 */
        XQ_EQ_I64(fm.m_fetchHits, 2);
        XClassDelete((XClass*)bare);
        XClassDeinit((XClass*)&bfm);
    }

    XClassDelete((XClass*)v);
    XClassDeinit((XClass*)&fm);
}

/* ---- ④ startDrag（:269） ---- */

#if XWINDOWEVENT_ON
/**
 * @brief G1b：mouseMove 的拖出分支改经 `startDrag` **虚槽**分派——派生覆写
 *        被调到且拿到 supportedActions 实参（Qt qabstractitemview.cpp:
 *        4762-4773 maybeStartDrag → startDrag virtual）。
 * @details 派生覆写**刻意不回落父类**：父类会真起 XPlatformDrag 引擎，
 *          测试环境不得拉起平台拖出。缺省面只锁「槽已注册 + 无可拖选中时
 *          安全空转」。
 */
XQ_TEST(XAbstractItemView, startDragIsVirtual)
{
    XQG1View* v = XQG1View_create();
    XQDragFlagModel dm;
    XMouseEvent me;
    XPoint pos;
    int expected;
    XQ_REQUIRE(v != NULL);
    xqDragFlagModel_init(&dm, 3, 2);
    XAbstractItemView_setModel_base((XAbstractItemView*)v, &dm.m_base);
    XAbstractItemView_setDragEnabled((XAbstractItemView*)v, true);
    XQ_REQUIRE(((XAbstractItemView*)v)->m_selectionModel != NULL);
    XQ_CHECK(XItemSelectionModel_selectSelection(
        ((XAbstractItemView*)v)->m_selectionModel, 0, 0, 0, 0,
        XItemSelectionModelSelectionFlag_ClearAndSelect));

    XQ_CHECK(XClassGetVirtualFunc(v, EXAbstractItemView_StartDrag,
                                  void (*)(XAbstractItemView*, int)) != NULL);

    /* 播种拖出起点（mousePress 同款字段）后合成一次左键 mouseMove，
       位移远超 startDragDistance（缺省 10）。 */
    v->m_base.m_dragPressX = 0;
    v->m_base.m_dragPressY = 0;
    pos.x = 100;
    pos.y = 100;
    XMouseEvent_init(&me, XEVENT_TYPE_MOUSE_MOVE, XMouseButton_LeftButton,
                     XKeyboardModifier_NoModifier, pos);
    expected = XAbstractItemView_supportedDragActions((XAbstractItemView*)v);
    XWidget_mouseMoveEvent_base((XWidget*)v, (XEvent*)&me);
    XQ_EQ_I64(v->m_startDragHits, 1);
    XQ_EQ_I64(v->m_startDragActions, expected);
    /* startDrag 返回即拖放结束（Qt :4769-4770）：状态回 NoState。 */
    XQ_EQ_I64(v->m_base.m_state,
              XAbstractItemViewDragState_NoState);

    /* 未越过阈值（位移 0）⇒ 不调 startDrag。 */
    pos.x = 0;
    pos.y = 0;
    XMouseEvent_init(&me, XEVENT_TYPE_MOUSE_MOVE, XMouseButton_LeftButton,
                     XKeyboardModifier_NoModifier, pos);
    XWidget_mouseMoveEvent_base((XWidget*)v, (XEvent*)&me);
    XQ_EQ_I64(v->m_startDragHits, 1);

    /* 裸视图缺省面：无可拖选中 ⇒ 安全空转（不崩、无副作用）。 */
    {
        XAbstractItemView* bare = XAbstractItemView_create_ex(
            XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
        XQ_REQUIRE(bare != NULL);
        XAbstractItemView_startDrag(bare, XDropAction_CopyAction);
        XQ_EQ_I64(bare->m_state, XAbstractItemViewDragState_NoState);
        XClassDelete((XClass*)bare);
    }

    XClassDelete((XClass*)v);
    XClassDeinit((XClass*)&dm);
}
#endif /* XWINDOWEVENT_ON */

/* ---- ⑤ edit(index, trigger, event)（:263） ---- */

/**
 * @brief G1c：`edit` 三参虚槽已补——两参公开入口以
 *        `(AllEditTriggers, NULL)` 转调（同 Qt 公共槽
 *        qabstractitemview.cpp:1231-1238），交互路径（F2）把**真实触发位
 *        与事件**送进同一虚槽；派生覆写可观测，回落父类照旧开编辑器。
 * @details Qt 依据：qabstractitemview.h:263
 *          `virtual bool edit(const QModelIndex &index, EditTrigger trigger,
 *          QEvent *event);`；Qt 缺省 qabstractitemview.cpp:2754-2811。
 *          **评估结论（可行）**：本库交互点本就在调用前按
 *          m_editTriggers 位门过滤（与 Qt 把门放在 shouldEdit 里是落点差异），
 *          把真实 trigger/event 追加传进虚槽**不改变任何交互行为**，
 *          故本批一并接线，不做「参数常空」的半截能力。
 */
XQ_TEST(XAbstractItemView, editThreeArgVirtual)
{
    XQG1View* v = XQG1View_create();
    XQFlagsModel fm;
    XWidget* editor;
    XQ_REQUIRE(v != NULL);
    xqFlagsModel_init(&fm, 0); /* flags = Selectable|Enabled|Editable。 */
    XAbstractItemView_setModel_base((XAbstractItemView*)v, &fm.m_base);
    XAbstractItemView_setItemsEditable((XAbstractItemView*)v, true);
    XAbstractItemView_setEditTriggers(
        (XAbstractItemView*)v,
        (int)XAbstractItemViewEditTrigger_DoubleClicked |
            (int)XAbstractItemViewEditTrigger_EditKeyPressed);

    XQ_CHECK(XClassGetVirtualFunc(v, EXAbstractItemView_Edit,
                                  bool (*)(XAbstractItemView*, int, int, int,
                                           XEvent*)) != NULL);

    /* ① 程序化两参入口 ⇒ trigger=AllEditTriggers、event=NULL，编辑器开启。 */
    XQ_CHECK(XAbstractItemView_edit((XAbstractItemView*)v, 0, 0));
    XQ_EQ_I64(v->m_editHits, 1);
    XQ_EQ_I64(v->m_editRow, 0);
    XQ_EQ_I64(v->m_editCol, 0);
    XQ_EQ_I64(v->m_editTrigger,
              XAbstractItemViewEditTrigger_AllEditTriggers);
    XQ_CHECK_MSG(v->m_editEvent == NULL,
                 "程序化 edit(index) 的事件实参应为 NULL（Qt :1231-1238）");
    XQ_CHECK(XAbstractItemView_isEditing((XAbstractItemView*)v));
    editor = ((XAbstractItemView*)v)->m_editor;
    XQ_REQUIRE(editor != NULL);
    XAbstractItemView_closeEditor((XAbstractItemView*)v, editor,
                                  XItemDelegateEndEditHint_NoHint);
    XQ_CHECK(!XAbstractItemView_isEditing((XAbstractItemView*)v));

    /* ② 交互路径（F2）⇒ trigger=EditKeyPressed、event=真实键事件。 */
    XAbstractItemView_setCurrentIndex((XAbstractItemView*)v, 1, 1);
    xqAiv_pressKey((XAbstractItemView*)v, XKey_F2,
                   XKeyboardModifier_NoModifier);
    XQ_EQ_I64(v->m_editHits, 2);
    XQ_EQ_I64(v->m_editRow, 1);
    XQ_EQ_I64(v->m_editCol, 1);
    XQ_EQ_I64(v->m_editTrigger,
              XAbstractItemViewEditTrigger_EditKeyPressed);
    XQ_CHECK_MSG(v->m_editEvent != NULL,
                 "交互路径应把真实 XEvent* 传进三参虚槽");
    XQ_CHECK(XAbstractItemView_isEditing((XAbstractItemView*)v));
    editor = ((XAbstractItemView*)v)->m_editor;
    XQ_REQUIRE(editor != NULL);
    XAbstractItemView_closeEditor((XAbstractItemView*)v, editor,
                                  XItemDelegateEndEditHint_NoHint);

    /* ③ 裸视图基类缺省：总闸开 → true；总闸关但模型 flags 含 Editable →
     *    true；总闸关 + 只读模型（基类缺省 flags 无 ItemIsEditable）→ false。 */
    {
        XAbstractItemView* bare = XAbstractItemView_create_ex(
            XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
        XQFlagsModel bfm;
        XAbstractItemModel* ro = XAbstractItemModel_create();
        XWidget* be;
        XQ_REQUIRE(bare != NULL && ro != NULL);
        xqFlagsModel_init(&bfm, 0);
        XAbstractItemView_setModel_base(bare, &bfm.m_base);
        XAbstractItemView_setItemsEditable(bare, true);
        XQ_CHECK(XAbstractItemView_edit(bare, 0, 0));
        be = bare->m_editor;
        XQ_REQUIRE(be != NULL);
        XAbstractItemView_closeEditor(bare, be,
                                      XItemDelegateEndEditHint_NoHint);
        /* 总闸关：XQFlagsModel 的 flags 含 ItemIsEditable ⇒ 仍可编辑
           （shouldEdit 的 `itemsEditable || flags&Editable` 口径）。 */
        XAbstractItemView_setItemsEditable(bare, false);
        XQ_CHECK(XAbstractItemView_edit(bare, 0, 0));
        be = bare->m_editor;
        XQ_REQUIRE(be != NULL);
        XAbstractItemView_closeEditor(bare, be,
                                      XItemDelegateEndEditHint_NoHint);
        /* 只读模型（基类缺省 flags 不含 ItemIsEditable）+ 总闸关 ⇒ 不可编辑。 */
        XAbstractItemView_setModel_base(bare, ro);
        XAbstractItemModel_setDimension(ro, 2, 2);
        XQ_CHECK(!XAbstractItemView_edit(bare, 0, 0));
        XClassDelete((XClass*)bare);
        XClassDelete((XClass*)ro);
        XClassDeinit((XClass*)&bfm);
    }

    XClassDelete((XClass*)v);
    XClassDeinit((XClass*)&fm);
}

/* ============ G2：sibling 虚槽 × 键盘搜索禁用命中跳过（2026-11-25） ============ */

/* 〔2026-11-25 G2 回归〕Qt 依据：`QAbstractItemView::keyboardSearch`
   （qabstractitemview.cpp:3074-3135）在「命中但禁用」时
   `current = firstMatch.sibling(row, firstMatch.column());`（:3133）继续
   匹配；`isIndexEnabled` = `flags & ItemIsEnabled`
   （qabstractitemview_p.h:258-260）。本库该跳过步骤经
   `XAbstractItemModel_sibling` 虚槽（XAbstractItemView.c 的
   `xaiv_searchHitIndex`）。本用例锁：① sibling 槽已注册 + 公开入口缺省 =
   平面 index(row,col)；② 派生覆写 sibling **改变搜索扫描去向**（禁用命中
   后的下一行被重定向到别的行）；③ 撤掉覆写后缺省 sibling 生效；
   ④ 覆写返回 false ⇒ 搜索不再继续（有效性门）；⑤ 无禁用行时搜索照常
   命中下一行。 */

XCLASS_DEFINE_BEGING(XQSiblingModel)
XCLASS_DEFINE_EXTEND_END(XQSiblingModel, XAbstractItemModel)

/** @brief flags/sibling 可控的派生模型（驱键盘搜索断言）。 */
typedef struct XQSiblingModel
{
    XAbstractItemModel m_base;
    int m_disabledRow;   /**< >=0：该行 flags 去掉 ItemIsEnabled。 */
    int m_siblingHits;   /**< sibling 覆写命中次数。 */
    int m_lastRow;       /**< 最近一次 sibling 的 row 实参。 */
    int m_lastCol;       /**< 最近一次 sibling 的 column 实参。 */
    int m_lastFromRow;   /**< 最近一次 sibling 的 fromRow 实参。 */
    int m_lastFromCol;   /**< 最近一次 sibling 的 fromCol 实参。 */
    int m_redirect;      /**< 1=把 (m_fromRow,m_fromCol) 重定向到 m_to。 */
    int m_fromRow;       /**< 重定向源行。 */
    int m_fromCol;       /**< 重定向源列。 */
    int m_toRow;         /**< 重定向目标行。 */
    int m_toCol;         /**< 重定向目标列。 */
    int m_failSibling;   /**< 1=覆写返回 false（有效性门断言）。 */
} XQSiblingModel;

static int xqSiblingModel_flags(const XAbstractItemModel* self, int row,
                                int col)
{
    const XQSiblingModel* m = (const XQSiblingModel*)self;
    int flags = XClass_Parent(XAbstractItemModel, EXAbstractItemModel_Flags,
                              int (*)(const XAbstractItemModel*, int, int))(
        self, row, col);
    if (flags == XItemFlag_NoItemFlags) return flags;
    if (m && m->m_disabledRow >= 0 && row == m->m_disabledRow)
        flags &= ~XItemFlag_ItemIsEnabled;
    return flags;
}

static bool xqSiblingModel_sibling(const XAbstractItemModel* self, int row,
                                   int column, int fromRow, int fromCol,
                                   int* outRow, int* outCol)
{
    XQSiblingModel* m = (XQSiblingModel*)self;
    if (!m) return false;
    ++m->m_siblingHits;
    m->m_lastRow = row;
    m->m_lastCol = column;
    m->m_lastFromRow = fromRow;
    m->m_lastFromCol = fromCol;
    if (m->m_failSibling) {
        if (outRow) *outRow = -1;
        if (outCol) *outCol = -1;
        return false;
    }
    if (m->m_redirect && row == m->m_fromRow && column == m->m_fromCol) {
        if (outRow) *outRow = m->m_toRow;
        if (outCol) *outCol = m->m_toCol;
        return true;
    }
    return XClass_Parent(XAbstractItemModel, EXAbstractItemModel_Sibling,
                         bool (*)(const XAbstractItemModel*, int, int, int,
                                  int, int*, int*))(self, row, column,
                                                     fromRow, fromCol, outRow,
                                                     outCol);
}

static void xqSiblingModel_deinit(XQSiblingModel* self)
{
    if (!self) return;
    XClass_Parent(XAbstractItemModel, EXClass_Deinit,
                  void (*)(XAbstractItemModel*))(&self->m_base);
}

static XVtable* XQSiblingModel_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQSiblingModel)
    XVTABLE_INHERIT_XCLASS(XAbstractItemModel);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, xqSiblingModel_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_Flags,
                             xqSiblingModel_flags);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractItemModel_Sibling,
                             xqSiblingModel_sibling);
    return XVTABLE_DEFAULT;
}

static void xqSiblingModel_init(XQSiblingModel* self, int rows, int cols)
{
    if (!self) return;
    XAbstractItemModel_init(&self->m_base);
    XClassSetVtable(self, XQSiblingModel);
    self->m_disabledRow = -1;
    self->m_siblingHits = 0;
    self->m_lastRow = -1;
    self->m_lastCol = -1;
    self->m_lastFromRow = -1;
    self->m_lastFromCol = -1;
    self->m_redirect = 0;
    self->m_fromRow = -1;
    self->m_fromCol = -1;
    self->m_toRow = -1;
    self->m_toCol = -1;
    self->m_failSibling = 0;
    XAbstractItemModel_setDimension(&self->m_base, rows, cols);
}

/** @brief 用同一文本填满某列（键盘搜索前缀匹配素材）。 */
static void xqSiblingModel_fill(XQSiblingModel* self, int col, int rows,
                                const char* text)
{
    int r;
    for (r = 0; r < rows; ++r)
        (void)XAbstractItemModel_setData_2(&self->m_base, r, col, text);
}

/** @brief 读当前项助手。 */
static void xqAiv_currentG2(const XAbstractItemView* v, int* row, int* col)
{
    int r = -1;
    int c = -1;
    (void)XAbstractItemView_currentIndex(v, &r, &c);
    if (row) *row = r;
    if (col) *col = c;
}

XQ_TEST(XAbstractItemView, siblingSlotDrivesKeyboardSearch)
{
    XQG1View* v = XQG1View_create(); /* 复用本文件既有派生视图夹具。 */
    XQSiblingModel sm;
    int r = -9;
    int c = -9;
    int hits0;
    XQ_REQUIRE(v != NULL);
    xqSiblingModel_init(&sm, 6, 1);
    xqSiblingModel_fill(&sm, 0, 6, "abc");
    /* 行 0 与匹配无关（当前项起点）；行 1 命中但禁用（触发 sibling 跳过）。 */
    (void)XAbstractItemModel_setData_2(&sm.m_base, 0, 0, "zzz");
    XAbstractItemView_setModel_base((XAbstractItemView*)v, &sm.m_base);

    /* ① 槽已注册 + 公开入口缺省 = index(row,col)（平面模型）。 */
    XQ_CHECK(XClassGetVirtualFunc(&sm, EXAbstractItemModel_Sibling,
                                  bool (*)(const XAbstractItemModel*, int,
                                           int, int, int, int*, int*)) != NULL);
    XQ_CHECK(XAbstractItemModel_sibling(&sm.m_base, 3, 0, 5, 4, &r, &c));
    XQ_EQ_I64(r, 3);
    XQ_EQ_I64(c, 0);

    /* ② 禁用命中后的前进经 sibling：覆写把请求 (2,0) 重定向到 (4,0)
       ⇒ 搜索命中行 4（缺省 sibling 会给行 2）。 */
    XAbstractItemView_setCurrentIndex((XAbstractItemView*)v, 0, 0);
    sm.m_disabledRow = 1;
    sm.m_redirect = 1;
    sm.m_fromRow = 2;
    sm.m_fromCol = 0;
    sm.m_toRow = 4;
    sm.m_toCol = 0;
    hits0 = sm.m_siblingHits;
    (void)XAbstractItemView_keyboardSearch((XAbstractItemView*)v, ""); /* 清前缀。 */
    XQ_CHECK(XAbstractItemView_keyboardSearch((XAbstractItemView*)v, "abc"));
    xqAiv_currentG2((XAbstractItemView*)v, &r, &c);
    XQ_EQ_I64(r, 4);
    XQ_EQ_I64(c, 0);
    XQ_EQ_I64(sm.m_siblingHits, hits0 + 1);
    XQ_EQ_I64(sm.m_lastRow, 2);    /* 前进目标 = 禁用命中行 1 + 1。 */
    XQ_EQ_I64(sm.m_lastCol, 0);
    XQ_EQ_I64(sm.m_lastFromRow, 1); /* 来源 = 禁用命中行。 */
    XQ_EQ_I64(sm.m_lastFromCol, 0);

    /* ③ 撤掉重定向 ⇒ 缺省 sibling：命中行 2。 */
    sm.m_redirect = 0;
    XAbstractItemView_setCurrentIndex((XAbstractItemView*)v, 0, 0);
    (void)XAbstractItemView_keyboardSearch((XAbstractItemView*)v, "");
    XQ_CHECK(XAbstractItemView_keyboardSearch((XAbstractItemView*)v, "abc"));
    xqAiv_currentG2((XAbstractItemView*)v, &r, &c);
    XQ_EQ_I64(r, 2);
    XQ_EQ_I64(c, 0);

    /* ④ 覆写 sibling 返回 false ⇒ 不再继续（有效性门；虽有行 2 匹配）。 */
    sm.m_failSibling = 1;
    XAbstractItemView_setCurrentIndex((XAbstractItemView*)v, 0, 0);
    (void)XAbstractItemView_keyboardSearch((XAbstractItemView*)v, "");
    XQ_CHECK(!XAbstractItemView_keyboardSearch((XAbstractItemView*)v, "abc"));
    sm.m_failSibling = 0;

    /* ⑤ 无禁用行 ⇒ 缺省搜索从当前下一行正常命中。 */
    sm.m_disabledRow = -1;
    XAbstractItemView_setCurrentIndex((XAbstractItemView*)v, 0, 0);
    (void)XAbstractItemView_keyboardSearch((XAbstractItemView*)v, "");
    XQ_CHECK(XAbstractItemView_keyboardSearch((XAbstractItemView*)v, "abc"));
    xqAiv_currentG2((XAbstractItemView*)v, &r, &c);
    XQ_EQ_I64(r, 1);
    XQ_EQ_I64(c, 0);

    XClassDelete((XClass*)v);
    XClassDeinit((XClass*)&sm);
}

/* ==================== 〔SP-03 2026-12-05〕根下子节点数据通道 ====================
 * Qt 依据：视图的 itemText/data 取数一律以 d->root 为父
 * （`model->index(row, col, d->root)` → `model->data(index, role)`，
 * qabstractitemview.cpp:3077+/3181+）。根下子节点的 row 是**父内行号**，
 * 不能当顶层平面行号。本用例用「根下子行从 (5,0) 起」的子树锁：可见行
 * 0/1 → 子节点 (5,0)/(6,0) 的数据；旧平面实现会读顶层 "r0"/"r1"。
 */
XQ_TEST(XAbstractItemView, setRootIndexChildDataFollowsRoot)
{
    XWidget* host = XWidget_create(NULL, 0);
    XAbstractItemView* v;
    XAbstractItemModel* m;
    XModelIndex rootIdx;
    XModelIndex c5;
    XModelIndex c6;
    XString* s;
    XQ_REQUIRE(host != NULL);
    v = XAbstractItemView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, host, 0);
    m = XAbstractItemModel_create();
    XQ_REQUIRE(v != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 4, 2);
    XAbstractItemModel_setData_2(m, 0, 0, "r0");
    XAbstractItemModel_setData_2(m, 1, 0, "r1");
    XAbstractItemModel_setData_2(m, 2, 0, "r2");
    XAbstractItemModel_setData_2(m, 3, 0, "r3");
    XAbstractItemView_setModel_base(v, m);

    XQ_REQUIRE(XAbstractItemModel_appendTreeNode(m, NULL, 2, 0) >= 0);
    rootIdx = XAbstractItemModel_indexTree(m, 2, 0, NULL);
    XQ_REQUIRE(XModelIndex_isValid(&rootIdx));
    XQ_REQUIRE(XAbstractItemModel_appendTreeNode(m, &rootIdx, 5, 0) >= 0);
    XQ_REQUIRE(XAbstractItemModel_appendTreeNode(m, &rootIdx, 6, 0) >= 0);
    c5 = XAbstractItemModel_indexTree(m, 5, 0, &rootIdx);
    c6 = XAbstractItemModel_indexTree(m, 6, 0, &rootIdx);
    XQ_REQUIRE(XModelIndex_isValid(&c5) && XModelIndex_isValid(&c6));
    s = XString_create_utf8("c5");
    XQ_REQUIRE(s != NULL);
    XQ_CHECK(XAbstractItemModel_setDataRoleIndex(
        m, &c5, XItemDataRole_DisplayRole, s));
    XClassDelete((XClass*)s);
    s = XString_create_utf8("c6");
    XQ_REQUIRE(s != NULL);
    XQ_CHECK(XAbstractItemModel_setDataRoleIndex(
        m, &c6, XItemDataRole_DisplayRole, s));
    XClassDelete((XClass*)s);

    XAbstractItemView_setRootIndex(v, 2, 0);
    XQ_EQ_I64(XAbstractItemView_rootRowCount(v), 2);
    XQ_EQ_I64(XAbstractItemView_rootColumnCount(v), 1);
    XQ_EQ_STR(XAbstractItemView_itemText(v, 0, 0, XItemDataRole_DisplayRole),
              "c5");
    XQ_EQ_STR(XAbstractItemView_itemText(v, 1, 0, XItemDataRole_DisplayRole),
              "c6");
    /* 写回按索引（internalId）落子节点；顶层同号行不动。 */
    XQ_CHECK(XAbstractItemView_setItemText(
        v, 1, 0, XItemDataRole_DisplayRole, "c6x"));
    XQ_EQ_STR(XString_toUtf8(XModelIndex_data(
                  &c6, XItemDataRole_DisplayRole)), "c6x");
    XQ_EQ_STR(XAbstractItemModel_data_2(m, 1, 0), "r1");

    /* 复位后回到顶层：子节点数据不冒充顶层行。 */
    XAbstractItemView_reset(v);
    XQ_EQ_I64(XAbstractItemView_rootRowCount(v), 4);
    XQ_EQ_STR(XAbstractItemView_itemText(v, 0, 0, XItemDataRole_DisplayRole),
              "r0");
    XQ_EQ_STR(XAbstractItemView_itemText(v, 1, 0, XItemDataRole_DisplayRole),
              "r1");

    /* 子行号从 (1,0) 起（与 0..n-1 错位）：indexTree(1,0,root) 会命中
       **第一个**子节点（它的 m_row 恰是 1），但可见行 1 应取父内位置第 2
       个；childPosition 校验必须把它纠回 childIndexAt 的按位取子。 */
    {
        XModelIndex root2;
        XModelIndex s1;
        XModelIndex s2;
        XQ_REQUIRE(XAbstractItemModel_appendTreeNode(m, NULL, 0, 1) >= 0);
        root2 = XAbstractItemModel_indexTree(m, 0, 1, NULL);
        XQ_REQUIRE(XModelIndex_isValid(&root2));
        XQ_REQUIRE(XAbstractItemModel_appendTreeNode(m, &root2, 1, 0) >= 0);
        XQ_REQUIRE(XAbstractItemModel_appendTreeNode(m, &root2, 2, 0) >= 0);
        s1 = XAbstractItemModel_indexTree(m, 1, 0, &root2);
        s2 = XAbstractItemModel_indexTree(m, 2, 0, &root2);
        XQ_REQUIRE(XModelIndex_isValid(&s1) && XModelIndex_isValid(&s2));
        XQ_CHECK(XAbstractItemModel_childPosition(m, &root2, &s1) == 0);
        XQ_CHECK(XAbstractItemModel_childPosition(m, &root2, &s2) == 1);
        s = XString_create_utf8("s1");
        XQ_REQUIRE(s != NULL);
        XQ_CHECK(XAbstractItemModel_setDataRoleIndex(
            m, &s1, XItemDataRole_DisplayRole, s));
        XClassDelete((XClass*)s);
        s = XString_create_utf8("s2");
        XQ_REQUIRE(s != NULL);
        XQ_CHECK(XAbstractItemModel_setDataRoleIndex(
            m, &s2, XItemDataRole_DisplayRole, s));
        XClassDelete((XClass*)s);
        XAbstractItemView_setRootIndex(v, 0, 1);
        XQ_EQ_I64(XAbstractItemView_rootRowCount(v), 2);
        XQ_EQ_STR(XAbstractItemView_itemText(
                      v, 0, 0, XItemDataRole_DisplayRole), "s1");
        XQ_EQ_STR(XAbstractItemView_itemText(
                      v, 1, 0, XItemDataRole_DisplayRole), "s2");
    }

    XClassDelete((XClass*)v);
    XClassDelete((XClass*)host);
    XClassDelete((XClass*)m);
}

/* ==================== [2026-12-11 VIEW 复核批] 三维度 15 条差距回归锁 ==================== */
/* 日志 tag：1=pressed 2=clicked 3=doubleClicked 4=activated
 *          5=viewportEntered 6=entered。 */
static int g_vSigLog[32];
static int g_vSigLogN;
static void xqVSigReset(void) { g_vSigLogN = 0; }
static void xqVSigPush(int tag)
{ if (g_vSigLogN < 32) g_vSigLog[g_vSigLogN++] = tag; }
static int xqVSigCount(int tag)
{
    int i;
    int n = 0;
    for (i = 0; i < g_vSigLogN; ++i)
        if (g_vSigLog[i] == tag) ++n;
    return n;
}
static void xqVSig_pressed(XObject* r, XVarList* a)
{ (void)r; (void)a; xqVSigPush(1); }
static void xqVSig_clicked(XObject* r, XVarList* a)
{ (void)r; (void)a; xqVSigPush(2); }
static void xqVSig_doubleClicked(XObject* r, XVarList* a)
{ (void)r; (void)a; xqVSigPush(3); }
static void xqVSig_activated(XObject* r, XVarList* a)
{ (void)r; (void)a; xqVSigPush(4); }
static void xqVSig_viewportEntered(XObject* r, XVarList* a)
{ (void)r; (void)a; xqVSigPush(5); }
static void xqVSig_entered(XObject* r, XVarList* a)
{ (void)r; (void)a; xqVSigPush(6); }

static void xqVSigWireSignals(XAbstractItemView* v)
{
    XObject_connect((XObject*)v, XSignal(XAbstractItemView_pressed_signal),
                    (XObject*)v, xqVSig_pressed, XConnectionType_Direct);
    XObject_connect((XObject*)v, XSignal(XAbstractItemView_clicked_signal),
                    (XObject*)v, xqVSig_clicked, XConnectionType_Direct);
    XObject_connect((XObject*)v,
                    XSignal(XAbstractItemView_doubleClicked_signal),
                    (XObject*)v, xqVSig_doubleClicked, XConnectionType_Direct);
    XObject_connect((XObject*)v, XSignal(XAbstractItemView_activated_signal),
                    (XObject*)v, xqVSig_activated, XConnectionType_Direct);
    XObject_connect((XObject*)v,
                    XSignal(XAbstractItemView_viewportEntered_signal),
                    (XObject*)v, xqVSig_viewportEntered,
                    XConnectionType_Direct);
    XObject_connect((XObject*)v, XSignal(XAbstractItemView_entered_signal),
                    (XObject*)v, xqVSig_entered, XConnectionType_Direct);
}

/** @brief 合成一次鼠标事件（基类网格：x/80=列，y/24=行）。 */
static void xqVSigSendMouse(XWidget* v, XEventType type, int x, int y)
{
    XMouseEvent me;
    XPoint pos;
    XPoint_init(&pos, x, y);
    XMouseEvent_init(&me, type, XMouseButton_LeftButton,
                     XKeyboardModifier_NoModifier, pos);
    if (type == XEVENT_TYPE_MOUSE_BUTTON_PRESS)
        XWidget_mousePressEvent_base(v, (XEvent*)&me);
    else if (type == XEVENT_TYPE_MOUSE_BUTTON_RELEASE)
        XWidget_mouseReleaseEvent_base(v, (XEvent*)&me);
    else if (type == XEVENT_TYPE_MOUSE_BUTTON_DBL_CLICK)
        XWidget_mouseDoubleClickEvent_base(v, (XEvent*)&me);
}

/** @brief modelReset ⇒ 视图 reset：当前项/选区/根全部复位（Qt
 *         qabstractitemview.cpp:752-753 + :1129-1152）。
 *         旧接线 xaiv_modelRefreshSlot 只夹当前行 ⇒ 选区与根残留，必红。 */
XQ_TEST(XAbstractItemView, modelResetResetsCurrentSelectionAndRoot)
{
    XAbstractItemView* v = XAbstractItemView_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XItemSelectionModel* sm;
    int r = -9;
    int c = -9;
    int rr = -9;
    int cc = -9;
    XQ_REQUIRE(v != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 4, 2);
    XAbstractItemView_setModel_base(v, m);
    sm = XAbstractItemView_selectionModel(v);
    XQ_REQUIRE(sm != NULL);
    XAbstractItemView_setRootIndex(v, 1, 0);
    XAbstractItemView_setCurrentIndex(v, 2, 1);
    /* setCurrentIndex 的缺省 SingleSelection 已发 ClearAndSelect 选中 (2,1)
     * （XAbstractItemView.c:1047-1048）⇒ 此处同格再选是幂等操作，
     * 按 XItemSelectionModel_select 的 @return（集合变化才 true，
     * XItemSelectionModel.h:206-213）应返回 false；选区真落地由下一条
     * isSelected 断言锁住。 */
    XQ_CHECK(!XItemSelectionModel_select(
        sm, 2, 1, XItemSelectionModelSelectionFlag_ClearAndSelect));
    XQ_CHECK(XAbstractItemView_currentIndex(v, &r, &c) && r == 2 && c == 1);
    XQ_CHECK(XItemSelectionModel_isSelected(sm, 2, 1));
    XQ_CHECK(XAbstractItemView_rootIndex(v, &rr, &cc) && rr == 1 && cc == 0);

    XAbstractItemModel_beginResetModel(m);
    XAbstractItemModel_endResetModel(m);

    /* Qt reset 三件套：currentIndexSet=false / setRootIndex(QModelIndex()) /
     * selectionModel->reset()。 */
    XQ_CHECK_MSG(!XAbstractItemView_currentIndex(v, &r, &c),
                 "modelReset 后视图当前索引必须失效（旧只夹行会保留 2,1）");
    XQ_CHECK_MSG(!XItemSelectionModel_isSelected(sm, 2, 1),
                 "modelReset 后选区必须清空（旧只夹行会残留）");
    /* rootIndex 的 bool 只表示 self 非空，根是否有效由 (-1,-1) 承载
     * （XAbstractItemView.h:2725-2730；既有默认态断言见本文件 :443/:815）。 */
    XQ_CHECK_MSG(XAbstractItemView_rootIndex(v, &rr, &cc) &&
                     rr == -1 && cc == -1,
                 "modelReset 后根索引必须回顶层 (-1,-1)（旧完全不改根会留 1,0）");

    XClassDelete((XClass*)v);
    XClassDelete((XClass*)m);
}

/** @brief setCurrentIndex 有效但缺 ItemIsEnabled ⇒ 整条早退（Qt
 *         qabstractitemview.cpp:1098-1104）；无效索引仍收下清当前。 */
XQ_TEST(XAbstractItemView, setCurrentIndexSkipsDisabledIndex)
{
    XAbstractItemView* v = XAbstractItemView_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XQFlagsModel fm;
    int r = -9;
    int c = -9;
    XQ_REQUIRE(v != NULL);
    xqFlagsModel_init(&fm, 0); /* flags = Selectable|Enabled|Editable。 */
    XAbstractItemView_setModel_base(v, &fm.m_base);

    XAbstractItemView_setCurrentIndex(v, 0, 0);
    XQ_CHECK(XAbstractItemView_currentIndex(v, &r, &c) && r == 0 && c == 0);
    fm.m_dropEnabled = 1; /* 行 1 去掉 ItemIsEnabled。 */
    XAbstractItemView_setCurrentIndex(v, 1, 0);
    XQ_CHECK_MSG(XAbstractItemView_currentIndex(v, &r, &c) && r == 0 && c == 0,
                 "禁用索引不得写视图当前项（旧实现无条件写 1,0）");
    XQ_CHECK(!XItemSelectionModel_isSelected(
        XAbstractItemView_selectionModel(v), 1, 0));
    fm.m_dropEnabled = 0;
    XAbstractItemView_setCurrentIndex(v, 1, 0);
    XQ_CHECK(XAbstractItemView_currentIndex(v, &r, &c) && r == 1 && c == 0);
    /* 无效索引：Qt !index.isValid() 恒收 ⇒ 清当前。 */
    XAbstractItemView_setCurrentIndex(v, -1, -1);
    XQ_CHECK(!XAbstractItemView_currentIndex(v, &r, &c));

    XClassDelete((XClass*)v);
    XClassDeinit((XClass*)&fm);
}

/** @brief pressed/clicked/doubleClicked/activated 判据（Qt mousePress/
 *         Release/DoubleClickEvent，qabstractitemview.cpp:1804/1948/2003）。
 *         旧实现任意命中都发 ⇒ 以下四条逐条杀旧。 */
XQ_TEST(XAbstractItemView, mouseSignalsFollowQtCriteria)
{
    XAbstractItemView* v = XAbstractItemView_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XQ_REQUIRE(v != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 3, 2);
    XAbstractItemView_setModel_base(v, m);
    XWidget_setGeometry((XWidget*)v, 0, 0, 240, 120);
    xqVSigWireSignals(v);

    /* ① 同格 press→release：pressed + clicked，无 activated（hint 缺省 0）。 */
    xqVSigReset();
    xqVSigSendMouse((XWidget*)v, XEVENT_TYPE_MOUSE_BUTTON_PRESS, 10, 10);
    xqVSigSendMouse((XWidget*)v, XEVENT_TYPE_MOUSE_BUTTON_RELEASE, 10, 10);
    XQ_EQ_I64(xqVSigCount(1), 1);
    XQ_EQ_I64(xqVSigCount(2), 1);
    XQ_EQ_I64(xqVSigCount(4), 0);

    /* ② 异格 release：index != pressedIndex ⇒ 不发 clicked。 */
    xqVSigReset();
    xqVSigSendMouse((XWidget*)v, XEVENT_TYPE_MOUSE_BUTTON_PRESS, 10, 10);
    xqVSigSendMouse((XWidget*)v, XEVENT_TYPE_MOUSE_BUTTON_RELEASE, 90, 10);
    XQ_EQ_I64(xqVSigCount(2), 0);

    /* ③ 双击（pressedIndex==index、启用）：doubleClicked + activated；
     *    尾随 release 因 releaseFromDoubleClick 不再发 clicked。 */
    xqVSigReset();
    xqVSigSendMouse((XWidget*)v, XEVENT_TYPE_MOUSE_BUTTON_PRESS, 10, 10);
    xqVSigSendMouse((XWidget*)v, XEVENT_TYPE_MOUSE_BUTTON_DBL_CLICK, 10, 10);
    xqVSigSendMouse((XWidget*)v, XEVENT_TYPE_MOUSE_BUTTON_RELEASE, 10, 10);
    XQ_EQ_I64(xqVSigCount(3), 1);
    XQ_EQ_I64(xqVSigCount(4), 1);
    XQ_CHECK_MSG((xqVSigCount(2)) == (0), "双击尾随 release 不得发 clicked（旧实现会发）");

    /* ④ 双击不同格：Qt 合成一次 press 后返回，不发 doubleClicked。 */
    xqVSigReset();
    xqVSigSendMouse((XWidget*)v, XEVENT_TYPE_MOUSE_BUTTON_PRESS, 10, 10);
    xqVSigSendMouse((XWidget*)v, XEVENT_TYPE_MOUSE_BUTTON_DBL_CLICK, 90, 10);
    XQ_EQ_I64(xqVSigCount(1), 2); /* 合成 press。 */
    XQ_EQ_I64(xqVSigCount(3), 0);

    XClassDelete((XClass*)v);
    XClassDelete((XClass*)m);
}

/** @brief viewportEntered：Enter 置待发位 ⇒ 首拍移到空白即发（Qt
 *         qabstractitemview.cpp:143-147/1746-1747）。旧实现要求上次悬停
 *         有效 ⇒ Enter 后首次移到空白被吞，必红。 */
XQ_TEST(XAbstractItemView, viewportEnteredAfterEnterFirstMove)
{
#if XWINDOWEVENT_ON
    XAbstractItemView* v = XAbstractItemView_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    XEnterEvent enter;
    XPoint pos;
    XPoint global;
    XMouseEvent me;
    XQ_REQUIRE(v != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 3, 2);
    XAbstractItemView_setModel_base(v, m);
    XWidget_setGeometry((XWidget*)v, 0, 0, 240, 120);
    xqVSigWireSignals(v);

    /* Enter 视口（尚未悬停任何条目）⇒ 首拍空白必须发 viewportEntered。 */
    XPoint_init(&pos, 300, 100);
    XPoint_init(&global, 300, 100);
    XEnterEvent_init(&enter, XEVENT_TYPE_ENTER, &pos, &global);
    XWidget_enterEvent_base((XWidget*)v, (XEvent*)&enter);
    XMouseEvent_init(&me, XEVENT_TYPE_MOUSE_MOVE, XMouseButton_NoButton,
                     XKeyboardModifier_NoModifier, pos);
    XWidget_mouseMoveEvent_base((XWidget*)v, (XEvent*)&me);
    XQ_CHECK_MSG((xqVSigCount(5)) == (1), "Enter 后首次移到空白必须发 viewportEntered（旧实现吞）");
    /* 同格第二拍不再发。 */
    XWidget_mouseMoveEvent_base((XWidget*)v, (XEvent*)&me);
    XQ_EQ_I64(xqVSigCount(5), 1);

    /* 再 Enter + 首拍命中条目 ⇒ 发 entered，不发 viewportEntered。 */
    XWidget_enterEvent_base((XWidget*)v, (XEvent*)&enter);
    XPoint_init(&pos, 10, 10);
    XMouseEvent_init(&me, XEVENT_TYPE_MOUSE_MOVE, XMouseButton_NoButton,
                     XKeyboardModifier_NoModifier, pos);
    XWidget_mouseMoveEvent_base((XWidget*)v, (XEvent*)&me);
    XQ_EQ_I64(xqVSigCount(6), 1);
    XQ_EQ_I64(xqVSigCount(5), 1);

    XClassDelete((XClass*)v);
    XClassDelete((XClass*)m);
#endif /* XWINDOWEVENT_ON */
}

/** @brief dragDropMode() 按 dragEnabled/acceptDrops 现算三态并保留
 *         InternalMove（Qt qabstractitemview.cpp:1544-1562）。 */
XQ_TEST(XAbstractItemView, dragDropModeGetterRecomputesFromFlags)
{
    XAbstractItemView* v = XAbstractItemView_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XQ_REQUIRE(v != NULL);
    XAbstractItemView_setDragDropMode(v, XAbstractItemViewDragDropMode_InternalMove);
    XQ_EQ_I64(XAbstractItemView_dragDropMode(v),
              XAbstractItemViewDragDropMode_InternalMove);
    XAbstractItemView_setDragEnabled(v, false);
    XQ_CHECK_MSG((XAbstractItemView_dragDropMode(v)) == (XAbstractItemViewDragDropMode_DropOnly), "只收不发 -> DropOnly（旧 getter 恒读存储值 InternalMove）");
    XWidget_setAcceptDrops((XWidget*)v, false);
    XQ_EQ_I64(XAbstractItemView_dragDropMode(v),
              XAbstractItemViewDragDropMode_NoDragDrop);
    XAbstractItemView_setDragEnabled(v, true);
    XQ_EQ_I64(XAbstractItemView_dragDropMode(v),
              XAbstractItemViewDragDropMode_DragOnly);
    XWidget_setAcceptDrops((XWidget*)v, true);
    XQ_EQ_I64(XAbstractItemView_dragDropMode(v),
              XAbstractItemViewDragDropMode_InternalMove);
    XAbstractItemView_setDragDropMode(v, XAbstractItemViewDragDropMode_DragDrop);
    XQ_EQ_I64(XAbstractItemView_dragDropMode(v),
              XAbstractItemViewDragDropMode_DragDrop);
    XClassDelete((XClass*)v);
}

/** @brief keyboardSearch Qt 判据（Qt qabstractitemview.cpp:3074-3135）：
 *        400ms 窗口、起点=当前（非 +1）、无命中不回退、空串可移动。
 *        时间戳直接注入 m_searchLastMs ⇒ 无 sleep，判定确定。 */
XQ_TEST(XAbstractItemView, keyboardSearchFollowsQtCriteria)
{
    XAbstractItemView* v = XAbstractItemView_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, NULL, 0);
    XAbstractItemModel* m = XAbstractItemModel_create();
    int r = -9;
    int c = -9;
    XQ_REQUIRE(v != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 3, 1);
    XQ_CHECK(XAbstractItemModel_setData_2(m, 0, 0, "alpha"));
    XQ_CHECK(XAbstractItemModel_setData_2(m, 1, 0, "alpha"));
    XQ_CHECK(XAbstractItemModel_setData_2(m, 2, 0, "beta"));
    XAbstractItemView_setModel_base(v, m);
    XWidget_setGeometry((XWidget*)v, 0, 0, 240, 120);
    XAbstractItemView_setCurrentIndex(v, -1, -1);

    /* ① 新搜索从 (0,0) 起命中行 0。 */
    XQ_CHECK(XAbstractItemView_keyboardSearch(v, "a"));
    XAbstractItemView_currentIndex(v, &r, &c);
    XQ_EQ_I64(r, 0);
    /* ② 400ms 内追加：前缀 "al"，起点=当前行 0（旧实现从当前+1=行 1
     *    命中 ⇒ 必红）。 */
    XQ_CHECK(XAbstractItemView_keyboardSearch(v, "l"));
    XAbstractItemView_currentIndex(v, &r, &c);
    XQ_CHECK_MSG((r) == (0), "累积搜索起点必须是当前索引而非当前+1");
    /* ③ 无命中不回退：前缀 "alx"/"alxb" 均不命中，当前项不动
     *    （旧实现回退到本次 "b" 命中 beta ⇒ 必红）。 */
    XQ_CHECK(!XAbstractItemView_keyboardSearch(v, "x"));
    XQ_CHECK(!XAbstractItemView_keyboardSearch(v, "b"));
    XAbstractItemView_currentIndex(v, &r, &c);
    XQ_CHECK_MSG((r) == (0), "无命中不得回退为本次文本重搜");
    /* ④ 空串可移动（返回 false 是本库 bool 形状差异，移动照做）。 */
    XQ_CHECK(!XAbstractItemView_keyboardSearch(v, ""));
    XAbstractItemView_currentIndex(v, &r, &c);
    XQ_CHECK_MSG((r) == (1), "空串必须把当前项移到下一格（Qt 空前缀匹配一切）");
    /* ⑤ 400ms 窗口（而非 2000ms）：重建前缀 "a" 后把时间戳拨到 500ms 前，
     *    再搜 "l" ⇒ 新搜索（前缀 "l"）不命中、当前不动；旧 2000ms 会
     *    累积成 "al" 命中行 1（行 1 也是 alpha）⇒ 必红。 */
    XQ_CHECK(XAbstractItemView_keyboardSearch(v, "a"));
    v->m_searchLastMs = XDateTime_currentMSecsSinceEpoch() - 500;
    XQ_CHECK(!XAbstractItemView_keyboardSearch(v, "l"));
    XAbstractItemView_currentIndex(v, &r, &c);
    XQ_CHECK_MSG((r) == (1), "500ms 已超 400ms 窗口：前缀必须重置（旧 2000ms 会累积）");

    XClassDelete((XClass*)v);
    XClassDelete((XClass*)m);
}

/** @brief setItemDelegate/ForRow/ForColumn 连接委托三信号 + 引用计数摘链
 *        （Qt qabstractitemview.cpp:221-246/856-874/935-1005）。
 *        sizeHintChanged→doItemsLayout；commitData/closeEditor→视图槽。 */
XQ_TEST(XAbstractItemView, delegateSignalsWiredAndRefcountedBySetters)
{
    XQSlotView* v = XQSlotView_create();
    XAbstractItemModel* m = XAbstractItemModel_create();
    XItemDelegate* d;
    int hits;
    XQ_REQUIRE(v != NULL && m != NULL);
    XAbstractItemModel_setDimension(m, 2, 2);
    XAbstractItemView_setModel_base((XAbstractItemView*)v, m);
    d = XItemDelegate_create();
    XQ_REQUIRE(d != NULL);

    /* 视图级 setter 接线：sizeHintChanged ⇒ doItemsLayout 覆写命中。
     * 〔2026-12-11 第五波复核修复订正〕Qt connectDelegate 的
     * sizeHintChanged 经 QueuedConnection / doDelayedItemsLayout
     * （qabstractitemview.cpp:212-220/873）⇒ 发射当刻不重排，必须排空
     * 事件队列后才命中；setter 自身也不得同步重排。旧断言按「立即命中」
     * 写，锁的是同步实现。 */
    XAbstractItemView_setItemDelegate((XAbstractItemView*)v, d);
    hits = v->m_layoutHits;
    XItemDelegate_sizeHintChanged_signal(d, 0, 0);
    XQ_CHECK_MSG(v->m_layoutHits == hits,
                 "setter 不得同步重排（Qt doDelayedItemsLayout）");
    (void)XCoreApplication_processEvents(XEventLoop_AllEvents);
    XQ_CHECK_MSG((v->m_layoutHits) == (hits + 1), "setItemDelegate 必须接 sizeHintChanged->doItemsLayout（队列后命中）");
    /* NULL 清除 ⇒ 引用计数归 0 摘链，再发不再重排。 */
    XAbstractItemView_setItemDelegate((XAbstractItemView*)v, NULL);
    hits = v->m_layoutHits;
    XItemDelegate_sizeHintChanged_signal(d, 0, 0);
    (void)XCoreApplication_processEvents(XEventLoop_AllEvents);
    XQ_CHECK_MSG((v->m_layoutHits) == (hits), "旧委托最后一个引用摘除后必须断开 sizeHintChanged");

    /* 行级/列级同委托：引用计数 2 时只挂一次，摘一行仍连，摘两行才断。 */
    XAbstractItemView_setItemDelegateForRow((XAbstractItemView*)v, 0, d);
    XAbstractItemView_setItemDelegateForColumn((XAbstractItemView*)v, 1, d);
    hits = v->m_layoutHits;
    XItemDelegate_sizeHintChanged_signal(d, 0, 0);
    (void)XCoreApplication_processEvents(XEventLoop_AllEvents);
    XQ_EQ_I64(v->m_layoutHits, hits + 1);
    XAbstractItemView_setItemDelegateForRow((XAbstractItemView*)v, 0, NULL);
    hits = v->m_layoutHits;
    XItemDelegate_sizeHintChanged_signal(d, 0, 0);
    (void)XCoreApplication_processEvents(XEventLoop_AllEvents);
    XQ_EQ_I64(v->m_layoutHits, hits + 1);
    XAbstractItemView_setItemDelegateForColumn((XAbstractItemView*)v, 1, NULL);
    hits = v->m_layoutHits;
    XItemDelegate_sizeHintChanged_signal(d, 0, 0);
    (void)XCoreApplication_processEvents(XEventLoop_AllEvents);
    XQ_EQ_I64(v->m_layoutHits, hits);

    /* commitData/closeEditor 同样由 setter 接线（编辑会话真实编辑器）。 */
    XAbstractItemView_setItemDelegate((XAbstractItemView*)v, d);
    XAbstractItemView_setItemsEditable((XAbstractItemView*)v, true);
    XQ_CHECK(XAbstractItemView_edit((XAbstractItemView*)v, 0, 0));
    XQ_REQUIRE(((XAbstractItemView*)v)->m_editor != NULL);
    hits = v->m_commitHits;
    XItemDelegate_commitData_signal(d, ((XAbstractItemView*)v)->m_editor);
    XQ_CHECK_MSG((v->m_commitHits) == (hits + 1), "setItemDelegate 必须接 commitData->视图 commitData");
    hits = v->m_closeHits;
    XItemDelegate_closeEditor_signal(d, ((XAbstractItemView*)v)->m_editor,
                                     XItemDelegateEndEditHint_RevertModelCache);
    XQ_CHECK_MSG((v->m_closeHits) == (hits + 1), "setItemDelegate 必须接 closeEditor->视图 closeEditor");

    XAbstractItemView_setItemDelegate((XAbstractItemView*)v, NULL);
    XClassDelete((XClass*)d);
    XClassDelete((XClass*)v);
    XClassDelete((XClass*)m);
}

#endif /* XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON */
