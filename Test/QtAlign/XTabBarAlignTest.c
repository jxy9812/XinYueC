/**
 * @file       XTabBarAlignTest.c
 * @brief      XTabBar × Qt 6.8 QTabBar 对齐契约测试。
 * @details    对齐依据：
 *             - 头文件 /usr/include/x86_64-linux-gnu/qt6/QtWidgets/qtabbar.h
 *               （shape 8 值、addTab/insertTab/removeTab/moveTab、
 *               isTabEnabled/setTabEnabled、isTabVisible/setTabVisible、
 *               tabText/setTabText、tabTextColor、tabIcon、elideMode、
 *               tabToolTip/tabWhatsThis/setTabData、tabRect/tabAt、
 *               currentIndex/count、sizeHint/**minimumSizeHint override**、
 *               drawBase、iconSize、usesScrollButtons、tabsClosable、
 *               setTabButton/tabButton、selectionBehaviorOnRemove、
 *               expanding、isMovable、documentMode、autoHide、
 *               changeCurrentOnDrag、accessibleTabName、setCurrentIndex、
 *               protected virtual tabSizeHint/minimumTabSizeHint/
 *               tabInserted/tabRemoved/tabLayoutChange（:159-163）、
 *               五个信号）；
 *             - Qt 6.8.3 源码 qtabbar.cpp：
 *               insertTab 在当前项之前插入时静默右移当前索引（:937-1007）、
 *               setCurrentIndex 仅接受有效索引（:1400-1436）、
 *               removeTab 的 selectionBehaviorOnRemove 三分支（:1009-1099）、
 *               isTabVisible 越界返回 false（:1136-1140）、
 *               setTabVisible 隐藏当前页时改选可见页（:1149-1166）、
 *               sizeHint 只并入**可见**页签（:1487-1498）、
 *               minimumSizeHint = usesScrollButtons 关时取最小矩形并集 /
 *               开时取 (2×滚动按钮宽+75, sizeHint 高)（:1502-1516）、
 *               moveTab 发 tabMoved 且当前索引变化时补发 currentChanged
 *               （:2007-2097）、setShape 同值早退（:878-886）、
 *               initStyleOption 按 d->elideMode 省略（:202-210）；
 *             - 本机 Qt 6.8.0 + Fusion + offscreen 探针实测：
 *               新建 tabBar：selectionBehaviorOnRemove=SelectRightTab(1)、
 *               elideMode=ElideNone(3)、iconSize=16×16、
 *               usesScrollButtons=1、expanding=1、autoHide=0、
 *               shape=RoundedNorth(0)；零页签 minimumSizeHint=(123,0)
 *               （=2×24+75 宽、高取 sizeHint 高）；
 *               两个页签后 insertTab(0) 使 currentIndex 0→1（不发信号）；
 *               hide 当前页签后 currentIndex 跳到右邻可见页；全部隐藏时
 *               **不改选也不发 currentChanged(-1)**（cur 保持原值）；
 *               自然宽：空文本 24、"A" 39、"AAAA" 54、长文本 163；带 16px
 *               图标 +14；tabsClosable +24 且 tabButton(RightSide) 返回
 *               CloseButton 子控件（关掉开关后返回空）；
 *               expanding（400 宽，自然 53/163/39）⇒ 119/163/118；
 *               expanding=false ⇒ 自然宽；
 *               访问 0→2→3→2 后 SelectPreviousTab 移除 2 选中原签 3。
 *             - [页签无障碍 2026-11-28] 源码另加：
 *               setAccessibleTabName 无条件发 NameChanged 且 setChild(index)
 *               （qtabbar.cpp:2835-2844，**无同值早退**）、
 *               accessibleTabName 越界返回空（:2849-2855）、
 *               setCurrentIndex 的无障碍块先过 QAccessible::isActive() 闸
 *               （:1428；qplatformaccessibility.cpp:37-40/102-106 旗标口径），
 *               闸开时 hasFocus 先 Focus 后 Selection、两条都
 *               setChild(index)（:1429-1438）、QAccessibleTabBar childCount =
 *               count+2（complexwidgets.cpp:250-254）、QAccessibleTabButton
 *               的 Name/Description/Help/rect/state/press 面（:57-160）、
 *               qt_accStripAmp 助记符剥离（qaccessiblewidget.cpp:66-103）。
 *             - [拖拽切页闸 2026-12-10] 源码另加：
 *               setCurrentIndex 首闸「拖拽换位进行中整体忽略」
 *               （qtabbar.cpp:1400-1404 `if (d->dragInProgress &&
 *               d->pressedIndex != -1) return;`——不切换、不发
 *               currentChanged）、removeTab 先收拖拽态（:1014-1015 →
 *               moveTabFinished :2296-2298）⇒ 删除引发的重选不被闸拦；
 *               本实现 m_dragActive 按下即置（拖拽起手处，兼作 pressed
 *               标记；Qt 的 dragInProgress 在 move 越过 startDragDistance
 *               才置位，:2170-2173）⇒ 按下未起拖的窗口本闸比 Qt 严一档，
 *               偏差登记在 XTabBar_setCurrentIndex 实现注释。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XTABBAR_ON

#include "XTabBar.h"
#include "XAbstractItemView.h" /* XAbstractItemViewTextElideMode 单一编号。 */
#include "XAbstractButton.h"
#include "XPushButton.h"
#include "XBoxLayout.h" /* [2026-11-22] setTabText/Icon 的父布局失效观测。 */
#include "XWidget.h"
#include "XObject.h"
#include "XObject_Protected.h" /* XObject_event_base（事件注入路径）。 */
#include "XVarList.h"
#include "XString.h"
#include "XPainter.h" /* 自然宽口径：文字宽 + 留白。 */
#include "XClass.h"
#include "XCoreApplication.h"
#include "XEvent.h" /* XEVENT_TYPE_DEFERRED_DELETE（deleteLater 拍）。 */
#include "XImage.h"  /* [P3-58/59/60] 离屏像素断言（对齐 XDialAlignTest 口径）。 */
#include "XStyle.h"  /* [2026-11-22] 逐页文本色样式选项捕获。 */
#include "XCommonStyle.h" /* [2026-11-26] 三角页签 10 点多边形：直接驱动公共样式。 */
#include "XStyleOption.h"
#include "XPalette.h"
#include "XColor.h"
#include "XMemory.h"
#include "XThread.h"     /* [P3-61] 提示淡出等待。 */
#include "XToolTip.h"    /* [P3-61] 逐页提示弹出（进程级单例）。 */
#include "XPlatformAccessibility.h" /* [页签无障碍 2026-11-28] 子对象提供者与
                                       per-tab 事件观察者（对标 Qt
                                       QAccessible::installUpdateHandler）。 */

#if XWINDOWEVENT_ON
#include "XWindowEvent.h"   /* XDropEvent：DRAG_ENTER/MOVE/LEAVE 合成。 */
#include "XDateTime.h"      /* currentMSecsSinceEpoch：定时器等待边界。 */
#include "XByteArray.h"     /* XByteArray_create_with_data：拖放载荷。 */
#endif

/** @brief 本库页签高（XTabBar.c 的 XTABBAR_TAB_H）。 */
#define TAB_ALIGN_TAB_H 24
/** @brief 页签自然宽留白（XTabBar.c 的 XTABBAR_TAB_PADDING）。 */
#define TAB_ALIGN_PADDING 24
/** @brief 滚动按钮宽（XTabBar.c 的 XTABBAR_SCROLL_BTN_W）。 */
#define TAB_ALIGN_SCROLL_BTN_W 18

/* ==================== 信号探针 ==================== */

static int tb_currentChanged = 0; /**< currentChanged 次数。 */
static int tb_lastCurrent = -2;   /**< 最近一次 currentChanged 载荷。 */
static int tb_movedCount = 0;     /**< tabMoved 次数。 */
static int tb_closeRequested = 0; /**< tabCloseRequested 次数。 */
static int tb_lastClose = -2;     /**< 最近一次 tabCloseRequested 载荷。 */
static int tb_clicked = 0;        /**< tabBarClicked 次数。 */
static int tb_lastClicked = -2;   /**< 最近一次 tabBarClicked 载荷。 */
static int tb_doubleClicked = 0;  /**< tabBarDoubleClicked 次数。 */
static int tb_lastDouble = -2;    /**< 最近一次 tabBarDoubleClicked 载荷。 */

static void tb_currentChangedSlot(XObject* sender, XVarList* args)
{
    (void)sender;
    XVarList_args_1(args, int, index);
    tb_lastCurrent = index;
    ++tb_currentChanged;
}

static void tb_movedSlot(XObject* sender, XVarList* args)
{
    (void)sender;
    (void)args;
    ++tb_movedCount;
}

static void tb_closeRequestedSlot(XObject* sender, XVarList* args)
{
    (void)sender;
    XVarList_args_1(args, int, index);
    tb_lastClose = index;
    ++tb_closeRequested;
}

static void tb_clickedSlot(XObject* sender, XVarList* args)
{
    XVarList_args_1(args, int, index);
    (void)sender;
    tb_lastClicked = index;
    ++tb_clicked;
}

static void tb_doubleClickedSlot(XObject* sender, XVarList* args)
{
    XVarList_args_1(args, int, index);
    (void)sender;
    tb_lastDouble = index;
    ++tb_doubleClicked;
}

/** @brief 复位信号探针。 */
static void tb_reset(void)
{
    tb_currentChanged = 0;
    tb_lastCurrent = -2;
    tb_movedCount = 0;
    tb_closeRequested = 0;
    tb_lastClose = -2;
    tb_clicked = 0;
    tb_lastClicked = -2;
    tb_doubleClicked = 0;
    tb_lastDouble = -2;
}

/** @brief 挂接全部信号探针（每个用例各自挂接）。 */
static void tb_attach(XTabBar* bar)
{
    if (!bar) return;
    XObject_connect_2((XObject*)bar,
                      (size_t)XTabBar_currentChanged_signal(bar, 0),
                      tb_currentChangedSlot);
    XObject_connect_2((XObject*)bar,
                      (size_t)XTabBar_tabMoved_signal(bar, 0, 0),
                      tb_movedSlot);
    XObject_connect_2((XObject*)bar,
                      (size_t)XTabBar_tabCloseRequested_signal(bar),
                      tb_closeRequestedSlot);
    XObject_connect_2((XObject*)bar,
                      (size_t)XTabBar_tabBarClicked_signal(bar, 0),
                      tb_clickedSlot);
    XObject_connect_2((XObject*)bar,
                      (size_t)XTabBar_tabBarDoubleClicked_signal(bar, 0),
                      tb_doubleClickedSlot);
}

/** @brief 页签无障碍事件记录器（对标 Qt 的 QTestAccessibility 事件表）。 */
typedef struct TbA11yRecord
{
    int count;             /**< 收到的事件数。 */
    int lastEvent;         /**< 最近事件类型（XAccessibleEvent）。 */
    int prevEvent;         /**< 倒数第二条事件类型（顺序断言用）。 */
    int lastChild;         /**< 最近事件的子槽位（-1=对象自身）。 */
    void* lastAccessible;  /**< 最近事件的对象（应为页签条的 m_accessible）。 */
} TbA11yRecord;

static TbA11yRecord tb_a11y;

/** @brief 事件观察者（对标 QAccessible::UpdateHandler）。 */
static void tb_a11yHandler(XAccessibleEvent event, XAccessible* accessible,
                           int childIndex, void* userData)
{
    TbA11yRecord* record = (TbA11yRecord*)userData;
    if (!record) return;
    ++record->count;
    record->prevEvent = record->lastEvent;
    record->lastEvent = (int)event;
    record->lastChild = childIndex;
    record->lastAccessible = (void*)accessible;
}

/** @brief 释放子槽位快照里的三个文本（提供者**新建**、调用方拥有）。
 * @details 一律走本函数收尾：`XAccessibleChildInfo` 的 name/description/help
 *          是三次独立分配，逐处手写 `if (x) XClassDelete(x)` 漏一处就是
 *          泄漏门红（本用例首版在「描述/帮助」段漏掉 name ⇒ 复核遍仍增长）。
 *          幂等：置 NULL 后可重复调用。 */
static void tb_a11yFreeInfo(XAccessibleChildInfo* info)
{
    if (!info) return;
    if (info->name) XClassDelete((XClass*)info->name);
    if (info->description) XClassDelete((XClass*)info->description);
    if (info->help) XClassDelete((XClass*)info->help);
    info->name = NULL;
    info->description = NULL;
    info->help = NULL;
}

/** @brief 页签文字的自然宽（与实现同源：文字宽 + 留白）。 */
static int tb_naturalWidth(const XTabBar* bar, const char* text){
    XFont font = XWidget_font((const XWidget*)bar);
    int w = XPainter_textWidth(&font, text ? text : "") + TAB_ALIGN_PADDING;
    XClassDeinit((XClass*)&font);
    return w;
}

/** @brief 向控件直发一次鼠标事件（同 XGroupBoxAlignTest 的注入口径）。 */
static void tb_mouse(XWidget* target, XEventType type, int x, int y)
{
    XMouseEvent me;
    XPoint pos;
    if (!target) return;
    XPoint_init(&pos, x, y);
    XMouseEvent_init(&me, type, XMouseButton_NoButton,
                     XKeyboardModifier_NoModifier, pos);
    XObject_event_base((XObject*)target, (XEvent*)&me);
}

/** @brief 带按键的鼠标事件注入（右/左/中键语义用例）。 */
static void tb_mouseButton(XWidget* target, XEventType type,
                           XMouseButton button, int x, int y)
{
    XMouseEvent me;
    XPoint pos;
    if (!target) return;
    XPoint_init(&pos, x, y);
    XMouseEvent_init(&me, type, button, XKeyboardModifier_NoModifier, pos);
    XObject_event_base((XObject*)target, (XEvent*)&me);
}

/** @brief 等提示淡出到点（hideText 恒 300ms 延迟隐藏；上限 2s 防呆）。 */
static bool tb_waitToolTipHidden(int maxMs)
{
    int waited = 0;
    while (XToolTip_isVisible() && waited < maxMs) {
        XThread_msleep(10);
        (void)XCoreApplication_processEvents(XEventLoop_AllEvents);
        waited += 10;
    }
    return !XToolTip_isVisible();
}

/** @brief 取 XToolTip_text() 的副本比对后释放。 */
static bool tb_toolTipTextEquals(const char* expect)
{
    XString* text = XToolTip_text();
    const char* utf8;
    bool same;
    if (!text) return expect == NULL;
    utf8 = XString_toUtf8(text);
    same = (utf8 == NULL) ? (expect == NULL)
                          : (expect != NULL && strcmp(utf8, expect) == 0);
    XClassDelete((XClass*)text);
    return same;
}

/** @brief 两张抓图中矩形区的差异像素数（用于「只改了颜色/版式」断言）。 */
static int tb_countDiff(const XImage* a, const XImage* b, const XRect* r)
{
    int x;
    int y;
    int n = 0;
    if (!a || !b || !r) return 0;
    for (y = r->y; y < r->y + r->height; ++y) {
        for (x = r->x; x < r->x + r->width; ++x) {
            if (XImage_pixel(a, x, y) != XImage_pixel(b, x, y)) ++n;
        }
    }
    return n;
}

#if XSTYLE_ON && XPALETTE_ON
/* ============ 逐页文本色样式选项捕获（Qt 6.8 对齐 2026-11-22） ============
 * Qt 口径：QTabBar::initBasicStyleOption 对已设色项执行
 * `option->palette.setColor(q->foregroundRole(), tab.textColor)`
 * （qtabbar.cpp:154-155），foregroundRole() 为 WindowText
 * （qwidget.cpp:4436-4442），QPalette::setColor(role, color) 写全部颜色组
 * （qpalette.cpp:129-137）⇒ 选中/禁用页签的选项调色板同样带该项色。
 * 本探针在样式层入口截获 CE_TabBarTabShape 的选项，按 base.m_tabIndex
 * 记录 m_textColor 与 palette 的 WindowText（Active/Disabled 两组）。 */

XCLASS_DEFINE_BEGING(XtbTextColorCaptureStyle)
XCLASS_DEFINE_EXTEND_END(XtbTextColorCaptureStyle, XStyle)

typedef struct XtbTextColorCaptureStyle
{
    XStyle m_base; /**< 基类；必须第一个。 */
} XtbTextColorCaptureStyle;

#define TB_TEXTCOLOR_MAX_TABS 4

typedef struct TbTextColorCapture
{
    bool seen;                  /**< 本帧该页签形状选项是否被捕获。 */
    bool selected;              /**< 选项 State_Selected。 */
    bool enabled;               /**< 选项 State_Enabled。 */
    uint32_t textColor;         /**< 选项基类 m_textColor。 */
    uint32_t windowTextActive;  /**< palette Active.WindowText。 */
    uint32_t windowTextDisabled;/**< palette Disabled.WindowText。 */
} TbTextColorCapture;

static TbTextColorCapture g_tbTextColorCaptured[TB_TEXTCOLOR_MAX_TABS];

static void tb_captureTabTextColorOption(XStyle* self, int ce,
                                         const XStyleOption* option,
                                         XPainter* painter,
                                         const XWidget* widget)
{
    int index;
    XColor c;
    (void)self;
    (void)painter;
    (void)widget;
    if (ce != XStyleCE_TabBarTabShape || !option ||
        option->m_optionType != XStyleOptionType_Tab)
        return;
    index = (int)option->m_tabIndex;
    if (index < 0 || index >= TB_TEXTCOLOR_MAX_TABS) return;
    g_tbTextColorCaptured[index].seen = true;
    g_tbTextColorCaptured[index].selected =
        (option->m_state & XStyleState_Selected) != 0;
    g_tbTextColorCaptured[index].enabled =
        (option->m_state & XStyleState_Enabled) != 0;
    g_tbTextColorCaptured[index].textColor = option->m_textColor;
    c = XPalette_color(&option->m_palette, XPaletteColorGroup_Active,
                       XPaletteColorRole_WindowText);
    g_tbTextColorCaptured[index].windowTextActive = XColor_rgba(&c);
    c = XPalette_color(&option->m_palette, XPaletteColorGroup_Disabled,
                       XPaletteColorRole_WindowText);
    g_tbTextColorCaptured[index].windowTextDisabled = XColor_rgba(&c);
}

static XVtable* XtbTextColorCaptureStyle_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XtbTextColorCaptureStyle)
    XVTABLE_INHERIT_XCLASS(XStyle);
    XVTABLE_OVERLOAD_DEFAULT(EXStyle_DrawControl,
                             tb_captureTabTextColorOption);
    return XVTABLE_DEFAULT;
}

/** @brief 堆上建捕获样式（调用方 XClassDelete）。 */
static XtbTextColorCaptureStyle* tb_createTextColorCaptureStyle(void)
{
    XtbTextColorCaptureStyle* style = (XtbTextColorCaptureStyle*)
        XMemory_malloc(sizeof(XtbTextColorCaptureStyle),
                       XCLASS_DEFAULT_MEMORY_TYPE);
    if (!style) return NULL;
    XStyle_init(&style->m_base);
    XClassSetVtable(style, XtbTextColorCaptureStyle);
    Set_Class_Memory(style, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(style, true);
    return style;
}
#endif /* XSTYLE_ON && XPALETTE_ON */

/* ==================== ① 缺省值 + 当前索引规则 + 可见性 ============== */

XQ_TEST(XTabBar, defaultsAndCurrentIndexRules)
{
    XTabBar* bar = XTabBar_create(NULL, 0);
    XSize minHint;

    XQ_REQUIRE(bar != NULL);
    XWidget_setGeometry((XWidget*)bar, 0, 0, 400, TAB_ALIGN_TAB_H);

    /* 缺省值（qtabbar_p.h:56-81 + 本机 Qt 6.8 探针）。 */
    XQ_EQ_I64(XTabBar_count(bar), 0);
    XQ_EQ_I64(XTabBar_currentIndex(bar), -1);
    XQ_CHECK(XTabBar_count(bar) == 0); /* [P2-56] isEmpty 已删，改判 count。 */
    XQ_CHECK(XTabBar_drawBase(bar));
    XQ_CHECK(XTabBar_expanding(bar));
    XQ_CHECK(!XTabBar_isMovable(bar));
    XQ_CHECK(!XTabBar_documentMode(bar));
    XQ_CHECK(!XTabBar_autoHide(bar));
    XQ_CHECK(!XTabBar_changeCurrentOnDrag(bar));
    XQ_CHECK(!XTabBar_tabsClosable(bar));
    XQ_EQ_I64(XTabBar_shape(bar), 0);
    XQ_CHECK(XTabBar_usesScrollButtons(bar));
    /* Qt 6.8 探针：elideMode=ElideNone(3)、selBeh=SelectRightTab(1)、
     * iconSize=16（样式 PM_TabBarIconSize）。 */
    XQ_EQ_I64(XTabBar_elideMode(bar),
              XAbstractItemViewTextElideMode_ElideNone);
    XQ_EQ_I64(XTabBar_selectionBehaviorOnRemove(bar), 1);
    XQ_EQ_I64(XTabBar_iconSize(bar), 16);
    /* QSize 面缺省 16×16（两轴同源；int 视图取宽）。 */
    XQ_EQ_I64(XTabBar_iconSize_2(bar).width, 16);
    XQ_EQ_I64(XTabBar_iconSize_2(bar).height, 16);
    XQ_EQ_I64(XTabBar_tabHeight(bar), TAB_ALIGN_TAB_H);
    /* 越界查询：Qt isTabVisible 返回 false（qtabbar.cpp:1136-1140）。 */
    XQ_CHECK(!XTabBar_isTabVisible(bar, 0));
    XQ_CHECK(!XTabBar_isTabEnabled(bar, 0));

    /* minimumSizeHint（qtabbar.cpp:1502-1516）：usesScrollButtons 开 ⇒
     * (2×滚动按钮宽+75, sizeHint 高)；空条 sizeHint 高 0（Qt 探针
     * 零页签 minHint=(123,0)，本库滚动按钮宽 18 ⇒ 111）。 */
    minHint = XWidget_minimumSizeHint_base((XWidget*)bar);
    XQ_EQ_I64(minHint.width, 2 * TAB_ALIGN_SCROLL_BTN_W + 75);
    XQ_EQ_I64(minHint.height, 0);

    tb_reset();
    tb_attach(bar);

    /* 首项插入即成为当前页并发一次 currentChanged（qtabbar.cpp:967-969）。 */
    XQ_EQ_I64(XTabBar_addTab_2(bar, "一"), 0);
    XQ_EQ_I64(XTabBar_currentIndex(bar), 0);
    XQ_EQ_I64(tb_currentChanged, 1);
    XQ_EQ_I64(tb_lastCurrent, 0);

    /* 追加不动当前页。 */
    XQ_EQ_I64(XTabBar_addTab_2(bar, "二"), 1);
    XQ_EQ_I64(XTabBar_count(bar), 2);
    XQ_EQ_I64(XTabBar_currentIndex(bar), 0);
    XQ_EQ_I64(tb_currentChanged, 1);
    XQ_EQ_STR(XTabBar_tabText_2(bar, 1), "二");
    XTabBar_setTabText_2(bar, 1, "二改");
    XQ_EQ_STR(XTabBar_tabText_2(bar, 1), "二改");

    /* 切换/同值/越界/-1：只有真正的变化发信号（Qt 实测 99 与 -1 无操作）。 */
    XTabBar_setCurrentIndex(bar, 1);
    XQ_EQ_I64(tb_currentChanged, 2);
    XQ_EQ_I64(tb_lastCurrent, 1);
    XTabBar_setCurrentIndex(bar, 1);
    XTabBar_setCurrentIndex(bar, 99);
    XTabBar_setCurrentIndex(bar, -1);
    XQ_EQ_I64(XTabBar_currentIndex(bar), 1);
    XQ_EQ_I64(tb_currentChanged, 2);

    /* 在当前项之前插入 ⇒ 当前索引静默右移（qtabbar.cpp:970-971；Qt 探针
     * current 0→1 且无 currentChanged）。 */
    XQ_EQ_I64(XTabBar_insertTab_2(bar, 0, "零"), 0);
    XQ_EQ_I64(XTabBar_count(bar), 3);
    XQ_EQ_I64(XTabBar_currentIndex(bar), 2);
    XQ_EQ_I64(tb_currentChanged, 2);
    /* 末尾插入不动当前项。 */
    XQ_EQ_I64(XTabBar_insertTab_2(bar, XTabBar_count(bar), "尾"), 3);
    XQ_EQ_I64(XTabBar_currentIndex(bar), 2);

    /* 隐藏当前页 ⇒ 改选可见页并发 currentChanged（qtabbar.cpp:1149-1166；
     * Qt 探针：右邻优先，右无则左）。 */
    tb_reset();
    XTabBar_setTabVisible(bar, 2, false);
    XQ_EQ_I64(XTabBar_currentIndex(bar), 3); /* 右邻 */
    XQ_EQ_I64(tb_currentChanged, 1);
    XQ_EQ_I64(tb_lastCurrent, 3);
    XTabBar_setTabVisible(bar, 3, false);
    XQ_EQ_I64(XTabBar_currentIndex(bar), 1); /* 右无 → 左邻 1 */
    /* 全部隐藏：Qt 不改选、也不发 currentChanged(-1)（探针）。 */
    tb_reset();
    XTabBar_setTabVisible(bar, 1, false);
    XQ_EQ_I64(XTabBar_currentIndex(bar), 0); /* 左邻 0 */
    XQ_EQ_I64(tb_currentChanged, 1);
    tb_reset();
    XTabBar_setTabVisible(bar, 0, false);
    XQ_EQ_I64(XTabBar_currentIndex(bar), 0); /* 保持（无可见页可改选） */
    XQ_EQ_I64(tb_currentChanged, 0);
    XQ_CHECK(!XTabBar_isTabVisible(bar, 0));
    /* 仍可查询几何（隐藏页签 = 宽 0、高 > 0 的合法矩形 ⇒ 非零矩形）。
     * [按值返回 2026-11-25] 原 out 形参已删，改为按值取回再判。 */
    {
        XRect hidden = XTabBar_tabRect(bar, 0);
        XQ_CHECK(!XRect_isNull(&hidden));
    }
    XTabBar_setTabVisible(bar, 0, true);
    XQ_CHECK(XTabBar_isTabVisible(bar, 0));

    /* 移除最后一个页签 ⇒ 空、当前 -1、发 currentChanged(-1)。 */
    while (XTabBar_count(bar) > 0) XTabBar_removeTab(bar, 0);
    XQ_EQ_I64(XTabBar_count(bar), 0);
    XQ_EQ_I64(XTabBar_currentIndex(bar), -1);
    XQ_EQ_I64(tb_lastCurrent, -1);

    XClassDelete((XClass*)bar);
}

/* ==================== ② removeTab 三种选择行为（含 per-tab lastTab） == */

XQ_TEST(XTabBar, removeTabSelectionBehaviors)
{
    XTabBar* bar = XTabBar_create(NULL, 0);

    XQ_REQUIRE(bar != NULL);
    XWidget_setGeometry((XWidget*)bar, 0, 0, 400, TAB_ALIGN_TAB_H);
    XTabBar_addTab_2(bar, "0");
    XTabBar_addTab_2(bar, "1");
    XTabBar_addTab_2(bar, "2");
    XTabBar_addTab_2(bar, "3");
    XQ_EQ_I64(XTabBar_count(bar), 4);

    /* SelectLeftTab：移除当前页（2）⇒ 左邻（原下标 1 的页签）。 */
    XTabBar_setSelectionBehaviorOnRemove(bar, 0);
    XTabBar_setCurrentIndex(bar, 2);
    {
        const char* leftNeighbor = XTabBar_tabText_2(bar, 1);
        XTabBar_removeTab(bar, 2);
        XQ_EQ_I64(XTabBar_currentIndex(bar), 1);
        XQ_EQ_STR(XTabBar_tabText_2(bar, 1), leftNeighbor);
        XQ_EQ_STR(leftNeighbor, "1");
    }

    /* SelectRightTab（缺省）：移除当前页 ⇒ 右邻。 */
    XTabBar_addTab_2(bar, "4");
    XTabBar_setSelectionBehaviorOnRemove(bar, 1);
    XTabBar_setCurrentIndex(bar, 1);
    {
        const char* rightNeighbor = XTabBar_tabText_2(bar, 2);
        XTabBar_removeTab(bar, 1);
        XQ_EQ_I64(XTabBar_currentIndex(bar), 1);
        XQ_EQ_STR(XTabBar_tabText_2(bar, 1), rightNeighbor);
    }

    /* SelectPreviousTab：取该页的 lastTab（上次停留页）而不是「前一个
     * 页签」。Qt 6.8 探针：访问 0→2→3→2 后移除 2 选中原签 3。 */
    {
        XTabBar* prev = XTabBar_create(NULL, 0);
        XQ_REQUIRE(prev != NULL);
        XWidget_setGeometry((XWidget*)prev, 0, 0, 400, TAB_ALIGN_TAB_H);
        XTabBar_addTab_2(prev, "0");
        XTabBar_addTab_2(prev, "1");
        XTabBar_addTab_2(prev, "2");
        XTabBar_addTab_2(prev, "3");
        XTabBar_setSelectionBehaviorOnRemove(prev, 2);
        XTabBar_setCurrentIndex(prev, 0);
        XTabBar_setCurrentIndex(prev, 2);
        XTabBar_setCurrentIndex(prev, 3);
        XTabBar_setCurrentIndex(prev, 2); /* lastTab[2] = 3 */
        XTabBar_removeTab(prev, 2);
        XQ_EQ_I64(XTabBar_currentIndex(prev), 2);
        XQ_EQ_STR(XTabBar_tabText_2(prev, 2), "3");
        XClassDelete((XClass*)prev);
    }

    /* 移除当前页之前的页签 ⇒ 当前索引左移且仍指同一页签。 */
    XTabBar_setCurrentIndex(bar, 2);
    {
        const char* kept = XTabBar_tabText_2(bar, 2);
        XTabBar_removeTab(bar, 0);
        XQ_EQ_I64(XTabBar_currentIndex(bar), 1);
        XQ_EQ_STR(XTabBar_tabText_2(bar, 1), kept);
    }

    XClassDelete((XClass*)bar);
}

/* ==================== ③ moveTab / 自然宽布局 / 最小尺寸 / 角按钮 === */

XQ_TEST(XTabBar, tabSizeHintLayoutAndMinimum)
{
    XTabBar* bar = XTabBar_create(NULL, 0);
    int nat[3];
    int i;
    int sumNatural;
    XRect r0;
    XRect r1;
    XRect r2;
    XSize hint;
    XSize isz;
    XSize s;

    XQ_REQUIRE(bar != NULL);
    XWidget_setGeometry((XWidget*)bar, 0, 0, 400, TAB_ALIGN_TAB_H);
    XTabBar_addTab_2(bar, "Tab-A");
    XTabBar_addTab_2(bar, "Tab-B");
    XTabBar_addTab_2(bar, "Tab-C");

    /* 自然宽 = 文字宽 + 24（Qt Fusion 实测：空文本 24、"A" 39）；高 = 条高。 */
    for (i = 0; i < 3; ++i) {
        XSize s = XTabBar_tabSizeHint_base(bar, i);
        const char* text = XTabBar_tabText_2(bar, i);
        nat[i] = tb_naturalWidth(bar, text);
        XQ_EQ_I64(s.width, nat[i]);
        XQ_EQ_I64(s.height, TAB_ALIGN_TAB_H);
        /* 虚槽分派到基类实现。 */
        XQ_EQ_I64(XTabBar_minimumTabSizeHint_base(bar, i).width, nat[i]);
    }
    sumNatural = nat[0] + nat[1] + nat[2];

    /* sizeHint = 可见页签自然宽之和（与条宽/expanding 无关）。 */
    hint = XWidget_sizeHint_base((XWidget*)bar);
    XQ_EQ_I64(hint.width, sumNatural);
    XQ_EQ_I64(hint.height, TAB_ALIGN_TAB_H);

    /* expanding（缺省开）：多余宽按均分摊平，总宽 == 条宽，且各签不小于
     * 自然宽、宽度差 ≤1（Qt layoutTabs 的迭代均分口径）。 */
    XQ_CHECK(XTabBar_expanding(bar));
    r0 = XTabBar_tabRect(bar, 0);
    XQ_CHECK(!XRect_isNull(&r0));
    r1 = XTabBar_tabRect(bar, 1);
    XQ_CHECK(!XRect_isNull(&r1));
    r2 = XTabBar_tabRect(bar, 2);
    XQ_CHECK(!XRect_isNull(&r2));
    XQ_EQ_I64(r0.x, 0);
    XQ_EQ_I64(r1.x, r0.width);
    XQ_EQ_I64(r2.x, r0.width + r1.width);
    XQ_EQ_I64(r0.width + r1.width + r2.width, 400);
    XQ_CHECK(r0.width >= nat[0] && r1.width >= nat[1] && r2.width >= nat[2]);
    XQ_CHECK(r0.width - r2.width <= 1 && r2.width - r0.width <= 1);

    /* expanding=false ⇒ 自然宽（不拉伸）。 */
    XTabBar_setExpanding(bar, false);
    r0 = XTabBar_tabRect(bar, 0);
    XQ_CHECK(!XRect_isNull(&r0));
    r1 = XTabBar_tabRect(bar, 1);
    XQ_CHECK(!XRect_isNull(&r1));
    r2 = XTabBar_tabRect(bar, 2);
    XQ_CHECK(!XRect_isNull(&r2));
    XQ_EQ_I64(r0.width, nat[0]);
    XQ_EQ_I64(r1.width, nat[1]);
    XQ_EQ_I64(r2.width, nat[2]);
    XQ_EQ_I64(r1.x, nat[0]);
    XQ_EQ_I64(r2.x, nat[0] + nat[1]);
    XTabBar_setExpanding(bar, true);

    /* 隐藏页签不占布局宽（宽 0）也不参与 sizeHint。 */
    XTabBar_setTabVisible(bar, 1, false);
    XQ_EQ_I64(XWidget_sizeHint_base((XWidget*)bar).width, nat[0] + nat[2]);
    r0 = XTabBar_tabRect(bar, 0);
    XQ_CHECK(!XRect_isNull(&r0));
    r1 = XTabBar_tabRect(bar, 1);
    XQ_CHECK(!XRect_isNull(&r1));
    r2 = XTabBar_tabRect(bar, 2);
    XQ_CHECK(!XRect_isNull(&r2));
    XQ_EQ_I64(r1.width, 0);
    XQ_EQ_I64(r2.x, r0.x + r0.width); /* 隐藏签不占位 */
    XQ_EQ_I64(r0.x + r0.width + r2.width, 400);
    XTabBar_setTabVisible(bar, 1, true);

    /* minimumSizeHint：滚动按钮开 ⇒ (2×18+75, 条高)；关 ⇒ 最小宽并集
     * （minTab == tabSizeHint，Fusion 探针一致）。 */
    hint = XWidget_minimumSizeHint_base((XWidget*)bar);
    XQ_EQ_I64(hint.width, 2 * TAB_ALIGN_SCROLL_BTN_W + 75);
    XQ_EQ_I64(hint.height, TAB_ALIGN_TAB_H);
    XTabBar_setUsesScrollButtons(bar, false);
    hint = XWidget_minimumSizeHint_base((XWidget*)bar);
    XQ_EQ_I64(hint.width, sumNatural);
    XQ_EQ_I64(hint.height, TAB_ALIGN_TAB_H);
    XQ_CHECK(!XTabBar_usesScrollButtons(bar));
    XTabBar_setUsesScrollButtons(bar, true);

    /* 溢出滚动：条宽 100 < 自然总宽 ⇒ 单行 + 两端按钮视口（页签 x 从
     * 按钮宽 18 起），scrollOffset 初始 0。 */
    XWidget_setGeometry((XWidget*)bar, 0, 0, 100, TAB_ALIGN_TAB_H);
    XQ_CHECK(XTabBar_isOverflowed(bar));
    XQ_EQ_I64(XTabBar_scrollOffset(bar), 0);
    r0 = XTabBar_tabRect(bar, 0);
    XQ_CHECK(!XRect_isNull(&r0));
    XQ_EQ_I64(r0.x, TAB_ALIGN_SCROLL_BTN_W);
    XQ_EQ_I64(r0.width, nat[0]);
    /* 关闭滚动按钮 ⇒ 不再进入滚动模式，页签从 x=0 起（可越出条宽）。 */
    XTabBar_setUsesScrollButtons(bar, false);
    r0 = XTabBar_tabRect(bar, 0);
    XQ_CHECK(!XRect_isNull(&r0));
    XQ_EQ_I64(r0.x, 0);
    XTabBar_setUsesScrollButtons(bar, true);
    XWidget_setGeometry((XWidget*)bar, 0, 0, 400, TAB_ALIGN_TAB_H);

    /* 图标占位：有图标 ⇒ 自然宽 + 图标**宽** + 间距（Qt 探针 +14 @16px）；
     * 页签**高**只吃图标高（QSize 两轴分开，qtabbar.cpp:1594-1600）。 */
    XTabBar_setTabIcon_2(bar, 0, "icon.png");
    XQ_EQ_I64(XTabBar_iconSize(bar), 16);
    isz = XTabBar_iconSize_2(bar);
    XQ_EQ_I64(isz.width, 16);
    XQ_EQ_I64(isz.height, 16);
    XQ_EQ_I64(XTabBar_tabSizeHint_base(bar, 0).width, nat[0] + 16 + 4);
    XQ_EQ_I64(XTabBar_tabSizeHint_base(bar, 0).height, TAB_ALIGN_TAB_H);
    XTabBar_setIconSize(bar, 24); /* 旧单值入口 = 方边（宽=高） */
    XQ_EQ_I64(XTabBar_tabSizeHint_base(bar, 0).width, nat[0] + 24 + 4);
    XQ_EQ_I64(XTabBar_iconSize_2(bar).height, 24);
    XTabBar_setIconSize(bar, 0); /* 0 = 默认 16（两轴） */
    XQ_EQ_I64(XTabBar_iconSize(bar), 16);
    XQ_EQ_I64(XTabBar_iconSize_2(bar).width, 16);
    /* QSize 面：宽只进自然宽、高只进页签高（30×22 ⇒ 高 max(24,22+8)=30）。 */
    XSize_init(&s, 30, 22);
    XTabBar_setIconSize_2(bar, s);
    isz = XTabBar_iconSize_2(bar);
    XQ_EQ_I64(isz.width, 30);
    XQ_EQ_I64(isz.height, 22);
    XQ_EQ_I64(XTabBar_iconSize(bar), 30); /* int 视图取宽 */
    XQ_EQ_I64(XTabBar_tabSizeHint_base(bar, 0).width, nat[0] + 30 + 4);
    XQ_EQ_I64(XTabBar_tabSizeHint_base(bar, 0).height, 30);
    XQ_EQ_I64(XTabBar_tabHeight(bar), 30);
    XQ_EQ_I64(XTabBar_barHeightHint(bar, 400), 30);
    r0 = XTabBar_tabRect(bar, 0);
    XQ_CHECK(!XRect_isNull(&r0));
    XQ_EQ_I64(r0.height, 30);
    /* 单轴 0 = 该轴取默认 16（旧入口 setIconSize(0) 的复位语义）。 */
    XSize_init(&s, 0, 40);
    XTabBar_setIconSize_2(bar, s);
    isz = XTabBar_iconSize_2(bar);
    XQ_EQ_I64(isz.width, 16);
    XQ_EQ_I64(isz.height, 40);
    XQ_EQ_I64(XTabBar_tabSizeHint_base(bar, 0).width, nat[0] + 16 + 4);
    XQ_EQ_I64(XTabBar_tabHeight(bar), 48); /* 40 + 8 垂直留白 */
    /* 负轴忽略整次调用（旧单值入口的负值忽略语义）。 */
    XSize_init(&s, -1, 10);
    XTabBar_setIconSize_2(bar, s);
    XQ_EQ_I64(XTabBar_iconSize_2(bar).height, 40);
    /* NULL 防御：两轴缺省 16 / 页签高缺省 24。 */
    XQ_EQ_I64(XTabBar_iconSize_2(NULL).width, 16);
    XQ_EQ_I64(XTabBar_iconSize_2(NULL).height, 16);
    XQ_EQ_I64(XTabBar_tabHeight(NULL), TAB_ALIGN_TAB_H);
    XSize_init(&s, 20, 20);
    XTabBar_setIconSize_2(NULL, s);
    XTabBar_setTabIcon(bar, 0, NULL);
    XTabBar_setIconSize(bar, 0);
    XQ_EQ_I64(XTabBar_tabSizeHint_base(bar, 0).width, nat[0]);
    XQ_EQ_I64(XTabBar_tabSizeHint_base(bar, 0).height, TAB_ALIGN_TAB_H);

    XClassDelete((XClass*)bar);
}

/* ==================== ④ moveTab / 页签属性 / 关闭按钮 =============== */

XQ_TEST(XTabBar, moveTabPropertiesAndCloseButton)
{
    XTabBar* bar = XTabBar_create(NULL, 0);
    XAbstractButton* button;
    XAbstractButton* leftButton;
    XAbstractButton* closeButton;
    XString* text;
    XRect rt;
    XRect bg;
    int natural0;

    XQ_REQUIRE(bar != NULL);
    XWidget_setGeometry((XWidget*)bar, 0, 0, 400, TAB_ALIGN_TAB_H);
    XTabBar_addTab_2(bar, "一");
    XTabBar_addTab_2(bar, "二");
    XTabBar_setCurrentIndex(bar, 0);

    /* 启用/文本颜色/提示/帮助/数据/无障碍名往返。 */
    XQ_CHECK(XTabBar_isTabEnabled(bar, 0));
    XTabBar_setTabEnabled(bar, 0, false);
    XQ_CHECK(!XTabBar_isTabEnabled(bar, 0));
    XTabBar_setTabEnabled(bar, 0, true);
    XTabBar_setTabTextColor(bar, 1, 0xFF112233u);
    XQ_EQ_I64(XTabBar_tabTextColor(bar, 1), 0xFF112233u);
    XTabBar_setTabToolTip_2(bar, 1, "提示");
    XQ_EQ_STR(XTabBar_tabToolTip_2(bar, 1), "提示");
    XTabBar_setTabWhatsThis_2(bar, 1, "帮助");
    XQ_EQ_STR(XTabBar_tabWhatsThis_2(bar, 1), "帮助");
    XTabBar_setAccessibleTabName_2(bar, 1, "无障碍");
    XQ_EQ_STR(XTabBar_accessibleTabName_2(bar, 1), "无障碍");
    XTabBar_setTabData_2(bar, 1, "payload");
    XQ_EQ_STR(XTabBar_tabData_2(bar, 1), "payload");
    XTabBar_setTabIcon_2(bar, 0, "icon.png");
    XQ_EQ_STR(XTabBar_tabIcon_2(bar, 0), "icon.png");
    /* 复制返回（XString 主版本）契约。 */
    text = XTabBar_tabText(bar, 0);
    XQ_CHECK_PTR(text);
    if (text) XQ_EQ_STR(XString_toUtf8(text), "一");
    if (text) XClassDelete((XClass*)text);

    /* 自定义角按钮：reparent 归页签条（Qt setTabButton 接管语义），
     * removeTab 时该槽位按钮延迟销毁。[Qt 对齐 setTabButton 2026-12-10]
     * 挂接钮宽计入页签自然宽（qtabbar.cpp:159-160 读槽位控件 size()、
     * :1583-1593 每非空槽 +4 padding 并加按钮宽）、setTabButton 尾部立即
     * 重排（:2812-2814 layoutTabs+refresh+update）且按钮保持自身尺寸落位
     * （右钮 x = tab 右缘 - 钮宽 - 2、左钮 x = tab.x + 2、按自身高垂直
     * 居中，qcommonstyle.cpp:2928/2930）——旧实现页签宽不随钮变、钮被
     * 钉死 14×14、只重绘不重排，下列断言逐一杀死旧行为。 */
    button = (XAbstractButton*)XPushButton_create(NULL, 0);
    XQ_REQUIRE(button != NULL);
    XWidget_setFixedSize((XWidget*)button, 40, 20);
    natural0 = XTabBar_tabSizeHint_base(bar, 0).width;
    XTabBar_setTabButton(bar, 0, XTabBarButtonPosition_RightSide, button);
    XQ_CHECK(XTabBar_tabButton(bar, 0, XTabBarButtonPosition_RightSide) ==
             button);
    XQ_CHECK(XTabBar_tabButtonRight(bar, 0) == button); /* RightSide 便捷版同槽 */
    XQ_CHECK(XWidget_parentWidget((XWidget*)button) == (XWidget*)bar);
    /* ① 页签自然宽随按钮宽增长：+40 + 每侧 padding 4（旧实现原样返回）。 */
    XQ_EQ_I64(XTabBar_tabSizeHint_base(bar, 0).width, natural0 + 40 + 4);
    /* ② 钮保持自身尺寸 40x20（旧实现 setGeometry 钉死 14x14）。 */
    bg = XWidget_geometry((XWidget*)button);
    XQ_EQ_I64(bg.width, 40);
    XQ_EQ_I64(bg.height, 20);
    /* ③ setTabButton 立即重排：钮已落位页签右缘并垂直居中（旧实现只
     *    重绘不动几何；按钉死的 14 算时 x/y 都与本式不符）。 */
    rt = XTabBar_tabRect(bar, 0);
    XQ_CHECK(!XRect_isNull(&rt));
    XQ_EQ_I64(bg.x, rt.x + rt.width - 40 - 2);
    XQ_EQ_I64(bg.y, rt.y + (TAB_ALIGN_TAB_H - 20) / 2);
    /* ④ NULL 清槽 ⇒ 同一条重排路径的另一向：自然宽缩回。 */
    XTabBar_setTabButton(bar, 0, XTabBarButtonPosition_RightSide, NULL);
    XQ_CHECK(XTabBar_tabButtonRight(bar, 0) == NULL);
    XQ_EQ_I64(XTabBar_tabSizeHint_base(bar, 0).width, natural0);
    /* 左槽同款：宽度计入、落位页签左缘（qcommonstyle.cpp:2928）。 */
    leftButton = (XAbstractButton*)XPushButton_create(NULL, 0);
    XQ_REQUIRE(leftButton != NULL);
    XWidget_setFixedSize((XWidget*)leftButton, 30, 12);
    XTabBar_setTabButton(bar, 0, XTabBarButtonPosition_LeftSide, leftButton);
    XQ_EQ_I64(XTabBar_tabSizeHint_base(bar, 0).width, natural0 + 30 + 4);
    bg = XWidget_geometry((XWidget*)leftButton);
    rt = XTabBar_tabRect(bar, 0);
    XQ_CHECK(!XRect_isNull(&rt));
    XQ_EQ_I64(bg.x, rt.x + 2);
    XQ_EQ_I64(bg.y, rt.y + (TAB_ALIGN_TAB_H - 12) / 2);
    /* ⑤ 双侧同挂：padding 累加（qtabbar.cpp:1583-1593 每侧各 +4）。 */
    XTabBar_setTabButton(bar, 0, XTabBarButtonPosition_RightSide, button);
    XQ_EQ_I64(XTabBar_tabSizeHint_base(bar, 0).width,
              natural0 + 30 + 40 + 4 + 4);
    /* 清空双侧自定义按钮（对象仍挂父链，随条析构回收），后续用例在
     * 干净槽位上验证 tabsClosable 的自动关闭按钮。 */
    XTabBar_setTabButton(bar, 0, XTabBarButtonPosition_LeftSide, NULL);
    XQ_CHECK(XTabBar_tabButton(bar, 0, XTabBarButtonPosition_LeftSide) ==
             NULL);
    XTabBar_setTabButton(bar, 0, XTabBarButtonPosition_RightSide, NULL);
    XQ_CHECK(XTabBar_tabButtonRight(bar, 0) == NULL);
    XQ_EQ_I64(XTabBar_tabSizeHint_base(bar, 0).width, natural0);

    /* moveTab：换位、发射 tabMoved、当前索引跟随并补发 currentChanged
     * （qtabbar.cpp:2087-2089；本机 Qt 实测同）。加第三签使「不涉及当前页
     * 的换位」可独立断言。 */
    XTabBar_addTab_2(bar, "三");
    tb_reset();
    tb_attach(bar);
    XTabBar_setCurrentIndex(bar, 0);
    XTabBar_moveTab(bar, 0, 1);
    XQ_EQ_I64(tb_movedCount, 1);
    XQ_EQ_I64(XTabBar_currentIndex(bar), 1);
    XQ_EQ_I64(tb_currentChanged, 1);
    XQ_EQ_STR(XTabBar_tabText_2(bar, 1), "一");
    XQ_EQ_STR(XTabBar_tabText_2(bar, 0), "二");
    /* 换位不涉及当前页（当前 = 2）⇒ 只发 tabMoved。 */
    XTabBar_setCurrentIndex(bar, 2);
    tb_reset();
    XTabBar_moveTab(bar, 0, 1);
    XQ_EQ_I64(tb_movedCount, 1);
    XQ_EQ_I64(XTabBar_currentIndex(bar), 2);
    XQ_EQ_I64(tb_currentChanged, 0);

    /* tabsClosable：每页真实 CloseButton 子控件（Qt 探针：tabButton(i,
     * RightSide) 返回 CloseButton、关掉开关后返回空）。 */
    XTabBar_setTabsClosable(bar, true);
    XQ_CHECK(XTabBar_tabsClosable(bar));
    closeButton = XTabBar_tabButtonRight(bar, 0);
    XQ_CHECK_PTR(closeButton);
    XQ_CHECK(closeButton != NULL);
    if (closeButton != NULL) {
        XQ_CHECK(XWidget_parentWidget((XWidget*)closeButton) == (XWidget*)bar);
        /* 关闭按钮落在页签右端（Qt 由样式 SE_TabBarTabRightButton 定位）。 */
        rt = XTabBar_tabRect(bar, 0);
        XQ_CHECK(!XRect_isNull(&rt));
        {
            bg = XWidget_geometry((XWidget*)closeButton);
            XQ_CHECK(bg.x + bg.width <= rt.x + rt.width);
            XQ_CHECK(bg.x >= rt.x);
        }
        /* 点关闭按钮只发 tabCloseRequested、不改当前页（Qt 同）。 */
        tb_reset();
        {
            int curBefore = XTabBar_currentIndex(bar);
            XAbstractButton_click(closeButton);
            XQ_EQ_I64(tb_closeRequested, 1);
            XQ_EQ_I64(tb_lastClose, 0);
            XQ_EQ_I64(XTabBar_currentIndex(bar), curBefore);
            XQ_EQ_I64(tb_clicked, 0);
        }
    }
    XTabBar_setTabsClosable(bar, false);
    XQ_CHECK(XTabBar_tabButtonRight(bar, 0) == NULL);
    XQ_CHECK(XTabBar_tabButtonRight(bar, 1) == NULL);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);

    /* 移除该页签 ⇒ 槽位清空、按钮走延迟销毁。 */
    XTabBar_removeTab(bar, 0);
    XQ_CHECK(XTabBar_tabButton(bar, 0, XTabBarButtonPosition_RightSide) ==
             NULL);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);

    XClassDelete((XClass*)bar);
}

/* ==================== ⑤ 竖排（P0-01，West/East 形状） ================== */

/** @brief 竖排三链路：tabSizeHint/sizeHint 两轴转置、tabRect 沿 y 累计、
 *         tabAt 沿 y 命中、滚动按钮在上下端。
 * @details 依据 Qt 6.8 qtabbar_p.h:248-253（verticalTabs(shape) = Rounded/
 *          Triangular West/East 四值）、qtabbar.cpp:1599-1602（竖排
 *          tabSizeHint = (截面厚, 文本宽+留白)）、:1351-1355（tabRect 竖排
 *          沿 y 平移 scrollOffset）、:1506-1509（竖排 minimumSizeHint =
 *          (sizeHint().width(), 2×滚动按钮+75)）。XTabBar 无独立
 *          orientation：形状 2/3/6/7 即竖排。 */
XQ_TEST(XTabBar, verticalShapeGeometry)
{
    XTabBar* bar = XTabBar_create(NULL, 0);
    int nat0;
    int nat1;
    int nat2;
    int tabH;
    int scrollMin;
    XRect r0;
    XRect r1;
    XRect r2;
    XSize hint;
    XSize minHint;

    XQ_REQUIRE(bar != NULL);
    /* 本用例专查竖排几何的自然堆叠口径：expanding 的均分摊平由
     * tabSizeHintLayoutAndMinimum（③）覆盖，这里关掉以免页签宽随条宽
     * 重排，保证「沿主轴按自然宽累计」的断言与字体度量解耦。 */
    XTabBar_setExpanding(bar, false);
    XWidget_setGeometry((XWidget*)bar, 0, 0, 400, 400);
    XTabBar_addTab_2(bar, "一");
    XTabBar_addTab_2(bar, "二");
    XTabBar_addTab_2(bar, "三");
    tabH = XTabBar_tabHeight(bar);
    nat0 = tb_naturalWidth(bar, "一");
    nat1 = tb_naturalWidth(bar, "二");
    nat2 = tb_naturalWidth(bar, "三");

    /* 横排基线（形状 0）：沿 x 累计（条宽 400 ≥ 自然总宽，不进溢出）。 */
    r0 = XTabBar_tabRect(bar, 0);
    XQ_CHECK(!XRect_isNull(&r0));
    r1 = XTabBar_tabRect(bar, 1);
    XQ_CHECK(!XRect_isNull(&r1));
    XQ_EQ_I64(r0.x, 0);
    XQ_EQ_I64(r0.y, 0);
    XQ_EQ_I64(r1.x, nat0);
    XQ_EQ_I64(r0.height, tabH);

    /* 形状 2 = RoundedWest（竖排）：tabRect 两轴转置、沿 y 累计。
     * 宽度回到竖条口径 40（截面厚仍是 tabH，宽度只作背景板）。 */
    XWidget_setGeometry((XWidget*)bar, 0, 0, 40, 400);
    XTabBar_setShape(bar, 2);
    XQ_EQ_I64(XTabBar_shape(bar), 2);
    r0 = XTabBar_tabRect(bar, 0);
    XQ_CHECK(!XRect_isNull(&r0));
    r1 = XTabBar_tabRect(bar, 1);
    XQ_CHECK(!XRect_isNull(&r1));
    r2 = XTabBar_tabRect(bar, 2);
    XQ_CHECK(!XRect_isNull(&r2));
    XQ_EQ_I64(r0.x, 0);          /* 截面左缘固定 0。 */
    XQ_EQ_I64(r0.y, 0);          /* 首签贴顶端。 */
    XQ_EQ_I64(r0.width, tabH);   /* 页签宽 = 截面厚（同一 24 基线）。 */
    XQ_EQ_I64(r0.height, nat0);  /* 页签高 = 自然宽（文本沿 y 铺开）。 */
    XQ_EQ_I64(r1.y, nat0);
    XQ_EQ_I64(r1.height, nat1);
    XQ_EQ_I64(r2.y, nat0 + nat1);
    XQ_EQ_I64(r2.height, nat2);

    /* sizeHint 两轴转置；barHeightHint（竖条厚度）仍为页签厚基线。 */
    hint = XWidget_sizeHint_base((XWidget*)bar);
    XQ_EQ_I64(hint.width, tabH);
    XQ_EQ_I64(hint.height, nat0 + nat1 + nat2);
    XQ_EQ_I64(XTabBar_barHeightHint(bar, 400), tabH);

    /* minimumSizeHint 竖排＝(sizeHint 宽, 2×滚动按钮 + 75)。 */
    scrollMin = 2 * TAB_ALIGN_SCROLL_BTN_W + 75;
    minHint = XWidget_minimumSizeHint_base((XWidget*)bar);
    XQ_EQ_I64(minHint.width, hint.width);
    XQ_EQ_I64(minHint.height, scrollMin);
    /* 关滚动按钮 ⇒ 最小矩形并集（竖排沿 y）。 */
    XTabBar_setUsesScrollButtons(bar, false);
    minHint = XWidget_minimumSizeHint_base((XWidget*)bar);
    XQ_EQ_I64(minHint.width, tabH);
    XQ_EQ_I64(minHint.height, nat0 + nat1 + nat2);
    XTabBar_setUsesScrollButtons(bar, true);

    /* tabAt 沿 y 命中；截面（x）越界不命中。[P2-55] tabIndexAt 已删，
     * 改组 XPoint 直调 tabAt（原 tabIndexAt 就是转调同一内部函数）。 */
    {
        XPoint hit;
        XPoint_init(&hit, 5, 0);
        XQ_EQ_I64(XTabBar_tabAt(bar, &hit), 0);
        XPoint_init(&hit, 5, nat0 + 1);
        XQ_EQ_I64(XTabBar_tabAt(bar, &hit), 1);
        XPoint_init(&hit, 5, nat0 + nat1 + 1);
        XQ_EQ_I64(XTabBar_tabAt(bar, &hit), 2);
        XPoint_init(&hit, tabH + 4, nat0 + 1);
        XQ_EQ_I64(XTabBar_tabAt(bar, &hit), -1);
    }

    /* 形状 3 = RoundedEast 同为竖排（方向只影响文本旋转方向）。 */
    XTabBar_setShape(bar, 3);
    r1 = XTabBar_tabRect(bar, 1);
    XQ_CHECK(!XRect_isNull(&r1));
    XQ_EQ_I64(r1.y, nat0);
    XQ_EQ_I64(r1.width, tabH);

    /* 竖排溢出滚动：按钮在上下端（视口起点沿 y 偏移一个按钮宽）。 */
    XWidget_setGeometry((XWidget*)bar, 0, 0, 40, 50);
    XQ_CHECK(XTabBar_isOverflowed(bar));
    r0 = XTabBar_tabRect(bar, 0);
    XQ_CHECK(!XRect_isNull(&r0));
    XQ_EQ_I64(r0.x, 0);
    XQ_EQ_I64(r0.y, TAB_ALIGN_SCROLL_BTN_W);
    XQ_EQ_I64(XTabBar_scrollOffset(bar), 0);

    /* 复位形状 0 ⇒ 回到横排（沿 x 累计）。 */
    XWidget_setGeometry((XWidget*)bar, 0, 0, 400, TAB_ALIGN_TAB_H);
    XTabBar_setShape(bar, 0);
    r1 = XTabBar_tabRect(bar, 1);
    XQ_CHECK(!XRect_isNull(&r1));
    XQ_EQ_I64(r1.x, nat0);
    XQ_EQ_I64(r1.y, 0);
    XQ_EQ_I64(XWidget_sizeHint_base((XWidget*)bar).height, tabH);

    XClassDelete((XClass*)bar);
}

/* ============ ⑥ 文本色 / drawBase / documentMode 的绘制消费 ============
 * P3-58（setTabTextColor 存储即生效）、P3-59（setDrawBase 控制每页基线）、
 * P3-60（documentMode 不画基线）。三条都是纯绘制产出，断言用**离屏抓图
 * 差异**（同 XDialAlignTest 的 XWidget_grab 口径：对同一控件两态各抓一次，
 * 比较矩形区差异像素数），不做具体色值断言（样式层刷色由 B2 交）。 */
XQ_TEST(XTabBar, textColorDrawBaseAndDocumentModePaint)
{
    /* 无边框标志：本用例抓的是**控件自身绘制**（页签 24 行紧贴抓图顶部）。
     * 带装饰的顶层会在抓图合成 28px 标题条（行 0..27）把页签区整个盖住
     * （XDial 的探针点在行 28 以下才侥幸不撞），故按
     * XWindowDecorationAlignTest 的 FramelessWindowHint 口径建窗。 */
    XTabBar* bar = XTabBar_create(
        NULL, (XWidgetFlags)(XWindowType_Window |
                             XWindowType_FramelessWindowHint));
    XImage* base;
    XImage* noBase;
    XImage* docMode;
    XImage* shapeSouth;
    XImage* colored;
    XRect tab1;
    XRect band;
    XRect topRow;
    uint32_t baselinePx;
    uint32_t topPx;

    XQ_REQUIRE(bar != NULL);
    XWidget_setGeometry((XWidget*)bar, 0, 0, 200, 40);
    XTabBar_addTab_2(bar, "aa");
    XTabBar_addTab_2(bar, "bb");
    XTabBar_setCurrentIndex(bar, 0);
    XWidget_show((XWidget*)bar);

    /* 缺省（drawBase=true、documentMode=false、shape=0 North）：抓图基线。 */
    base = XWidget_grab((const XWidget*)bar);
    XQ_REQUIRE(base != NULL);
    tab1 = XTabBar_tabRect(bar, 1);
    XQ_REQUIRE(!XRect_isNull(&tab1));

    /* P3-59：drawBase=false ⇒ 每页贴边基线不再画 ⇒ 基线行像素变化。
     * 基线画在页签矩形贴 pane 侧（North 族 = tab.y + 页签高）。 */
    XTabBar_setDrawBase(bar, false);
    XQ_CHECK(!XTabBar_drawBase(bar));
    noBase = XWidget_grab((const XWidget*)bar);
    XQ_REQUIRE(noBase != NULL);
    XRect_init(&band, tab1.x, XTabBar_tabHeight(bar), tab1.width, 1);
    XQ_CHECK_MSG(tb_countDiff(base, noBase, &band) > 0,
                 "drawBase=false 应改变页签基线行像素");

    /* P3-60 复核（2026-11-18，按 Qt 6.8 实文修正）：documentMode **本身不是**
     * 页签条绘制开关——Qt 的 QTabBar::paintEvent 只判 `d->drawBase`
     * （qtabbar.cpp），样式层也不读 documentMode（qcommonstyle.cpp /
     * qfusionstyle.cpp 的 CE_TabBarTabShape 均无该分支；本机 Qt 6.8.0 +
     * Fusion offscreen 探针：独立 QTabBar 开关 documentMode 前后 **0 像素差**）。
     * 文档模式的「无基底横条」效果来自 QTabWidget::setDocumentMode 的
     * `setDrawBase(enabled)` 联动（qtabwidget.cpp:1367-1374），容器侧见
     * XTabWidgetAlignTest.documentModeVisualConsumption。 */
    XTabBar_setDrawBase(bar, true);
    XQ_CHECK(XTabBar_drawBase(bar));
    XTabBar_setDocumentMode(bar, true);
    XQ_CHECK(XTabBar_documentMode(bar));
    docMode = XWidget_grab((const XWidget*)bar);
    XQ_REQUIRE(docMode != NULL);
    XQ_CHECK_MSG(tb_countDiff(base, docMode, &band) == 0,
                 "documentMode 不应直接改变页签条绘制（Qt 6.8：效果经 "
                 "drawBase 联动下发，独立条实测 0 像素差）");
    /* 关掉 drawBase 才是真正的「无基线」——验证联动所依赖的那一半。 */
    XTabBar_setDrawBase(bar, false);
    XQ_CHECK(!XTabBar_drawBase(bar));
    {
        XImage* docNoBase = XWidget_grab((const XWidget*)bar);
        XQ_REQUIRE(docNoBase != NULL);
        XQ_CHECK_MSG(tb_countDiff(base, docNoBase, &band) > 0,
                     "drawBase=false 应改变页签基线行像素（联动载体）");
        XClassDelete((XClass*)docNoBase);
    }
    XTabBar_setDrawBase(bar, true);
    XTabBar_setDocumentMode(bar, false);

    /* P0-34（自绘回退/基线部分）：形状翻转基线方位 —— North 族基线在
     * 页签底边、South 族在顶边 ⇒ 顶行像素变化（样式分支的 Rounded/
     * Triangular 八值绘制由 B2 在 XCommonStyle 交付）。 */
    baselinePx = XImage_pixel(base, tab1.x + 2, XTabBar_tabHeight(bar));
    topPx = XImage_pixel(base, tab1.x + 2, 0);
    XQ_CHECK_MSG(baselinePx != topPx,
                 "North 族基线在底边、顶行应为亮边：bottom=0x%08x top=0x%08x",
                 baselinePx, topPx);
    XTabBar_setShape(bar, 1); /* RoundedSouth */
    XQ_EQ_I64(XTabBar_shape(bar), 1);
    shapeSouth = XWidget_grab((const XWidget*)bar);
    XQ_REQUIRE(shapeSouth != NULL);
    XRect_init(&topRow, tab1.x, 0, tab1.width, 1);
    XQ_CHECK_MSG(tb_countDiff(base, shapeSouth, &topRow) > 0,
                 "South 族基线应移到顶边（P0-34 形状方位）");
    XTabBar_setShape(bar, 0);

    /* P3-58：普通态页签文本色被消费 ⇒ 第二页标签区像素变化
     * （形状/底不受影响，差异只能来自文本）。 */
    XTabBar_setTabTextColor(bar, 1, 0xFFFF0000u);
    XQ_EQ_I64(XTabBar_tabTextColor(bar, 1), 0xFFFF0000u);
    colored = XWidget_grab((const XWidget*)bar);
    XQ_REQUIRE(colored != NULL);
    tab1 = XTabBar_tabRect(bar, 1);
    XQ_CHECK(!XRect_isNull(&tab1));
    XQ_CHECK_MSG(tb_countDiff(base, colored, &tab1) > 0,
                 "setTabTextColor 应在普通态页签的绘制中被消费");

    XClassDelete((XClass*)colored);
    XClassDelete((XClass*)shapeSouth);
    XClassDelete((XClass*)docMode);
    XClassDelete((XClass*)noBase);
    XClassDelete((XClass*)base);
    XClassDelete((XClass*)bar);
}

/* ============ ⑥b 逐页文本色覆盖选中/禁用页（Qt 6.8 对齐 2026-11-22） ============
 * 回归锁：QTabBar::initBasicStyleOption 对已设色项执行
 * `option->palette.setColor(q->foregroundRole(), tab.textColor)`
 * （qtabbar.cpp:154-155；foregroundRole()=WindowText，qwidget.cpp:4436；
 * setColor(role,color) 写全部颜色组，qpalette.cpp:129-137）⇒ 设色项在
 * **当前选中页**与**禁用页**上同样带该项色；未设色项保持调色板派生
 * （Active=WindowText、Disabled=Disabled WindowText），不被强塞颜色。
 * 用法：挂捕获样式后真实抓图一遍，断言样式选项的 m_textColor 与 palette
 * 的 WindowText role（本机 Qt 6.8.3 offscreen 探针已验证同样行为：选中
 * 页红字 28 像素、禁用页蓝字 40 像素、未设色页保持黑字）。 */
#if XSTYLE_ON && XPALETTE_ON
XQ_TEST(XTabBar, tabTextColorAppliesToCurrentAndDisabled)
{
    const uint32_t colorCurrent = 0xFFFF0000u; /* 选中页：红。 */
    const uint32_t colorDisabled = 0xFF0000FFu; /* 禁用页：蓝。 */
    XTabBar* bar;
    XtbTextColorCaptureStyle* style;
    XImage* snap;
    uint32_t derivedWindowText;

    XMemset(g_tbTextColorCaptured, 0, sizeof(g_tbTextColorCaptured));
    bar = XTabBar_create(
        NULL, (XWidgetFlags)(XWindowType_Window |
                             XWindowType_FramelessWindowHint));
    XQ_REQUIRE(bar != NULL);
    XWidget_setGeometry((XWidget*)bar, 0, 0, 260, 40);
    XTabBar_addTab_2(bar, "aa");
    XTabBar_addTab_2(bar, "bb");
    XTabBar_addTab_2(bar, "cc");
    XTabBar_setCurrentIndex(bar, 0);
    XTabBar_setTabEnabled(bar, 1, false);
    XTabBar_setTabTextColor(bar, 0, colorCurrent);  /* 当前选中页。 */
    XTabBar_setTabTextColor(bar, 1, colorDisabled); /* 禁用页。 */
    /* 页 2 不设色 ⇒ 必须保持调色板派生。 */
    style = tb_createTextColorCaptureStyle();
    XQ_REQUIRE(style != NULL);
    XWidget_setStyle((XWidget*)bar, (XStyle*)style);
    XWidget_show((XWidget*)bar);
    snap = XWidget_grab((const XWidget*)bar);
    XQ_REQUIRE(snap != NULL);
    XQ_CHECK_MSG(g_tbTextColorCaptured[0].seen &&
                 g_tbTextColorCaptured[1].seen &&
                 g_tbTextColorCaptured[2].seen,
                 "抓图应捕获全部 3 个页签的形状选项");

    /* ① 当前选中页：选项 state 为 Selected，逐页色经 **palette WindowText**
     * 通道下发（Qt 的 setColor 覆盖全部颜色组 ⇒ Active 与 Disabled 两组
     * 都是该项色）；扁平 m_textColor 仍按既有口径只给非当前页（此处 0）。 */
    XQ_CHECK(g_tbTextColorCaptured[0].selected);
    XQ_CHECK(g_tbTextColorCaptured[0].enabled);
    XQ_EQ_I64(g_tbTextColorCaptured[0].textColor, 0);
    XQ_EQ_I64(g_tbTextColorCaptured[0].windowTextActive, colorCurrent);
    XQ_EQ_I64(g_tbTextColorCaptured[0].windowTextDisabled, colorCurrent);

    /* ② 禁用页：state 无 Enabled，但逐页色同样生效（m_textColor + palette
     * 的 Disabled 组 WindowText）。 */
    XQ_CHECK(!g_tbTextColorCaptured[1].enabled);
    XQ_EQ_I64(g_tbTextColorCaptured[1].textColor, colorDisabled);
    XQ_EQ_I64(g_tbTextColorCaptured[1].windowTextDisabled, colorDisabled);

    /* ③ 未设色页不覆盖：m_textColor 保持 0，palette WindowText 等于控件
     * 自身调色板的派生值（且不同于两个设色值）。 */
    XQ_EQ_I64(g_tbTextColorCaptured[2].textColor, 0);
    {
        XPalette palette = XWidget_palette((XWidget*)bar);
        XColor c = XPalette_color(&palette, XPaletteColorGroup_Active,
                                  XPaletteColorRole_WindowText);
        derivedWindowText = XColor_rgba(&c);
    }
    XQ_EQ_I64(g_tbTextColorCaptured[2].windowTextActive, derivedWindowText);
    XQ_CHECK_MSG(derivedWindowText != colorCurrent &&
                 derivedWindowText != colorDisabled,
                 "未设色页签不得被逐页色覆盖（派生 WindowText=0x%08x）",
                 derivedWindowText);

    /* ④ setTabTextColor 往返 + 越界安全（-1 / count 均为无操作）。 */
    XTabBar_setTabTextColor(bar, 0, 0);
    XQ_EQ_I64(XTabBar_tabTextColor(bar, 0), 0);
    XTabBar_setTabTextColor(bar, 0, colorCurrent);
    XQ_EQ_I64(XTabBar_tabTextColor(bar, 0), colorCurrent);
    XTabBar_setTabTextColor(bar, -1, 0xFF00FF00u);
    XTabBar_setTabTextColor(bar, XTabBar_count(bar), 0xFF00FF00u);
    XQ_EQ_I64(XTabBar_tabTextColor(bar, -1), 0);
    XQ_EQ_I64(XTabBar_tabTextColor(bar, XTabBar_count(bar)), 0);

    XClassDelete((XClass*)snap);
    XWidget_setStyle((XWidget*)bar, NULL);
    XClassDelete((XClass*)style);
    XClassDelete((XClass*)bar);
}
#endif /* XSTYLE_ON && XPALETTE_ON */

/* ==================== ⑦ 逐页提示悬停弹出（P3-61） ==================== */

/** @brief 悬停页签弹 tabToolTip、换到无提示页/离开页签条收起。
 * @details XWidget 无 ToolTip 事件派发 ⇒ 提示挂在 MouseMove 的命中变化
 *          上（索引不变不重弹；离开经 LEAVE 收口）。收起走
 *          XToolTip_hideText 的 300ms 淡出，故用轮询等待到点断言。 */
XQ_TEST(XTabBar, tabToolTipHoverPopup)
{
    XTabBar* bar = XTabBar_create(NULL, 0);
    XRect r1;
    XEvent leave;

    XQ_REQUIRE(bar != NULL);
    XWidget_setGeometry((XWidget*)bar, 0, 0, 200, TAB_ALIGN_TAB_H);
    XTabBar_addTab_2(bar, "一");
    XTabBar_addTab_2(bar, "二");
    XTabBar_setTabToolTip_2(bar, 1, "第二页提示");
    XToolTip_hideText();
    XQ_CHECK(tb_waitToolTipHidden(2000));

    /* 悬停命中带提示的页签（tabRect 中心）⇒ 弹出且文本正确。 */
    r1 = XTabBar_tabRect(bar, 1);
    XQ_REQUIRE(!XRect_isNull(&r1));
    tb_mouse((XWidget*)bar, XEVENT_TYPE_MOUSE_MOVE,
             r1.x + r1.width / 2, r1.y + r1.height / 2);
    XQ_CHECK_MSG(XToolTip_isVisible(), "悬停页签应弹出逐页提示");
    XQ_CHECK(tb_toolTipTextEquals("第二页提示"));

    /* 换到无提示页签 ⇒ 收起。 */
    tb_mouse((XWidget*)bar, XEVENT_TYPE_MOUSE_MOVE, 4, 4);
    XQ_CHECK(tb_waitToolTipHidden(2000));

    /* 离开页签条（LEAVE）⇒ 收起。 */
    tb_mouse((XWidget*)bar, XEVENT_TYPE_MOUSE_MOVE,
             r1.x + r1.width / 2, r1.y + r1.height / 2);
    XQ_CHECK(XToolTip_isVisible());
    XEvent_init(&leave, XEVENT_TYPE_LEAVE);
    XObject_event_base((XObject*)bar, &leave);
    XQ_CHECK(tb_waitToolTipHidden(2000));
    XQ_CHECK(XToolTip_text() == NULL);

    XClassDelete((XClass*)bar);
}

/* ==================== ⑦b changeCurrentOnDrag：拖动悬停切页 ==================== */

#if XWINDOWEVENT_ON
/** @brief 合成一条拖放事件并直发页签条（同 XTreeViewAlignTest 的 xqTv_sendDrag
 *        口径：mime/data 用最小合法值，pos=gpos=控件局部坐标，ignore 起始）。 */
static void tb_sendDrag(XTabBar* bar, XEventType type, int x, int y)
{
    XPoint pos;
    XPoint gpos;
    XString* mime;
    XByteArray* data;
    XDropEvent* ev;
    XPoint_init(&pos, x, y);
    XPoint_init(&gpos, x, y);
    mime = XString_create_utf8("application/x-qabstractitemmodeldatalist");
    data = XByteArray_create_with_data("x", 1);
    ev = XDropEvent_create(type, &pos, &gpos, mime, data);
    if (mime) XClassDelete((XClass*)mime);
    if (data) XClassDelete((XClass*)data);
    XQ_REQUIRE(ev != NULL);
    (void)XCoreApplication_sendEvent((XObject*)bar, (XEvent*)ev);
    XClassDelete((XClass*)ev);
}

/** @brief 自旋等待「自 t0 起 elapsedMs 毫秒」（真定时器驱动）。 */
static void tb_spinUntil(int64_t t0, int elapsedMs)
{
    for (;;) {
        (void)XCoreApplication_processEvents(XEventLoop_AllEvents);
        if (XDateTime_currentMSecsSinceEpoch() - t0 >= elapsedMs) break;
    }
}

XQ_TEST(XTabBar, changeCurrentOnDragSwitchesCurrentOnHover)
{
    XTabBar* bar = XTabBar_create(NULL, 0);
    XRect r0;
    XRect r2;
    int64_t t0;
    int before;
    XQ_REQUIRE(bar != NULL);
    /* 本库 XCommonStyle 的 SH_TabBar_ChangeCurrentDelay 返回 0 ⇒ 定时器
     * 以最小间隔触发；拖动悬停切页的判据是「下一拍 processEvents 后切页」，
     * 与 Qt 500ms 延迟的语义一致（Qt Fusion 探针见头文件注记）。 */
    XWidget_setGeometry((XWidget*)bar, 0, 0, 400, TAB_ALIGN_TAB_H);
    XTabBar_addTab_2(bar, "0");
    XTabBar_addTab_2(bar, "1");
    XTabBar_addTab_2(bar, "2");
    XTabBar_setCurrentIndex(bar, 0);
    r0 = XTabBar_tabRect(bar, 0);
    XQ_REQUIRE(!XRect_isNull(&r0));
    r2 = XTabBar_tabRect(bar, 2);
    XQ_REQUIRE(!XRect_isNull(&r2));

    /* 默认关闭：拖动悬停不改当前页。 */
    before = XTabBar_currentIndex(bar);
    tb_sendDrag(bar, XEVENT_TYPE_DRAG_ENTER, r2.x + r2.width / 2, 8);
    tb_sendDrag(bar, XEVENT_TYPE_DRAG_MOVE, r2.x + r2.width / 2, 8);
    t0 = XDateTime_currentMSecsSinceEpoch();
    tb_spinUntil(t0, 40);
    XQ_EQ_I64(XTabBar_currentIndex(bar), before);

    /* 开启 changeCurrentOnDrag + acceptDrops：DragMove 命中页签 2 ⇒ 到期
     * 切到 2（对标 qtabbar.cpp:1751-1766 + :2478-2482）。 */
    XTabBar_setChangeCurrentOnDrag(bar, true);
    XWidget_setAcceptDrops((XWidget*)bar, true);
    tb_sendDrag(bar, XEVENT_TYPE_DRAG_ENTER, r2.x + r2.width / 2, 8);
    tb_sendDrag(bar, XEVENT_TYPE_DRAG_MOVE, r2.x + r2.width / 2, 8);
    t0 = XDateTime_currentMSecsSinceEpoch();
    tb_spinUntil(t0, 60);
    XQ_EQ_I64(XTabBar_currentIndex(bar), 2);

    /* DragLeave 撤销待切：再拖到页签 0 后立刻 LEAVE，不应切页。 */
    XTabBar_setCurrentIndex(bar, 1);
    tb_sendDrag(bar, XEVENT_TYPE_DRAG_ENTER, r0.x + r0.width / 2, 8);
    tb_sendDrag(bar, XEVENT_TYPE_DRAG_MOVE, r0.x + r0.width / 2, 8);
    tb_sendDrag(bar, XEVENT_TYPE_DRAG_LEAVE, r0.x + r0.width / 2, 8);
    t0 = XDateTime_currentMSecsSinceEpoch();
    tb_spinUntil(t0, 60);
    XQ_EQ_I64(XTabBar_currentIndex(bar), 1);

    /* 关闭开关时撤销未到期的待切（Qt :2774）。 */
    XTabBar_setCurrentIndex(bar, 1);
    tb_sendDrag(bar, XEVENT_TYPE_DRAG_MOVE, r2.x + r2.width / 2, 8);
    XTabBar_setChangeCurrentOnDrag(bar, false);
    t0 = XDateTime_currentMSecsSinceEpoch();
    tb_spinUntil(t0, 60);
    XQ_EQ_I64(XTabBar_currentIndex(bar), 1);

    XClassDelete((XClass*)bar);
}
#endif /* XWINDOWEVENT_ON */

/* ==================== ⑧ protected 虚函数钩子（qtabbar.h:159-163） === */

/* 派生类元信息（测试本地类；XCLASS_DEFINE_EXTEND_END 提供 END_SIZE，
 * 供 XVTABLE_INIT_DEFAULT 使用）。 */
XCLASS_DEFINE_BEGING(XQTabBarProbe)
XCLASS_DEFINE_EXTEND_END(XQTabBarProbe, XTabBar)

typedef struct XQTabBarProbe
{
    XTabBar m_base;      /**< 基类；必须是第一个。 */
    int inserted;        /**< tabInserted 次数。 */
    int removed;         /**< tabRemoved 次数。 */
    int layoutChange;    /**< tabLayoutChange 次数。 */
    int sizeHintCalls;   /**< tabSizeHint 次数。 */
} XQTabBarProbe;

static XSize xqTabBarProbe_tabSizeHint(const XTabBar* self, int index)
{
    /* 回落父类槽（XClass_Parent 直调基类默认实现；调 *_base 会经自身
     * 虚表再入本探针槽 → 无限递归）。 */
    XSize s = XClass_Parent(XTabBar, EXTabBar_TabSizeHint,
                            XSize (*)(const XTabBar*, int))(self, index);
    ((XQTabBarProbe*)self)->sizeHintCalls++;
    s.width += 10; /* 子类定制：每签加宽 10。 */
    return s;
}

static XSize xqTabBarProbe_minimumTabSizeHint(const XTabBar* self, int index)
{
    XSize s = XClass_Parent(XTabBar, EXTabBar_MinimumTabSizeHint,
                            XSize (*)(const XTabBar*, int))(self, index);
    s.width += 10;
    return s;
}

static void xqTabBarProbe_tabInserted(XTabBar* self, int index)
{
    ((XQTabBarProbe*)self)->inserted++;
    /* 槽内回落基类口径走 XClass_Parent（查基类虚表槽，不经对象虚表；
     * 2026-11-14 契约：XTabBar_tabInserted_base 已是分派入口）。 */
    XClass_Parent(XTabBar, EXTabBar_TabInserted,
                  void (*)(XTabBar*, int))(self, index);
}

static void xqTabBarProbe_tabRemoved(XTabBar* self, int index)
{
    ((XQTabBarProbe*)self)->removed++;
    XClass_Parent(XTabBar, EXTabBar_TabRemoved,
                  void (*)(XTabBar*, int))(self, index);
}

static void xqTabBarProbe_tabLayoutChange(XTabBar* self)
{
    ((XQTabBarProbe*)self)->layoutChange++;
    XClass_Parent(XTabBar, EXTabBar_TabLayoutChange,
                  void (*)(XTabBar*))(self);
}

static XVtable* XQTabBarProbe_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQTabBarProbe)
    XVTABLE_INHERIT_XCLASS(XTabBar);
    XVTABLE_OVERLOAD_DEFAULT(EXTabBar_TabSizeHint,
                             xqTabBarProbe_tabSizeHint);
    XVTABLE_OVERLOAD_DEFAULT(EXTabBar_MinimumTabSizeHint,
                             xqTabBarProbe_minimumTabSizeHint);
    XVTABLE_OVERLOAD_DEFAULT(EXTabBar_TabInserted,
                             xqTabBarProbe_tabInserted);
    XVTABLE_OVERLOAD_DEFAULT(EXTabBar_TabRemoved, xqTabBarProbe_tabRemoved);
    XVTABLE_OVERLOAD_DEFAULT(EXTabBar_TabLayoutChange,
                             xqTabBarProbe_tabLayoutChange);
    return XVTABLE_DEFAULT;
}

static void xqTabBarProbe_init(XQTabBarProbe* self)
{
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XTabBar_init(&self->m_base, NULL, 0);
    XClassSetVtable(self, XQTabBarProbe);
}

XQ_TEST(XTabBar, protectedVirtualHooks)
{
    XQTabBarProbe probe;
    XSize s;
    int base0;

    xqTabBarProbe_init(&probe);
    XWidget_setGeometry((XWidget*)&probe, 0, 0, 400, TAB_ALIGN_TAB_H);

    /* 重载前的基类自然宽（同一字体/文本口径）。 */
    XTabBar_addTab_2((XTabBar*)&probe, "A");
    base0 = tb_naturalWidth((XTabBar*)&probe, "A");
    XQ_EQ_I64(probe.inserted, 1);
    /* 重载的 tabSizeHint 生效：基类宽 + 10。 */
    s = XTabBar_tabSizeHint_base((XTabBar*)&probe, 0);
    XQ_EQ_I64(s.width, base0 + 10);
    XQ_CHECK(probe.sizeHintCalls > 0);
    XQ_EQ_I64(XTabBar_minimumTabSizeHint_base((XTabBar*)&probe, 0).width,
              base0 + 10);

    /* tabInserted / tabRemoved / tabLayoutChange 回调。 */
    XTabBar_addTab_2((XTabBar*)&probe, "B");
    XQ_EQ_I64(probe.inserted, 2);
    {
        int before = probe.layoutChange;
        XTabBar_setTabText_2((XTabBar*)&probe, 0, "AA");
        XQ_CHECK(probe.layoutChange > before);
    }
    XTabBar_removeTab((XTabBar*)&probe, 0);
    XQ_EQ_I64(probe.removed, 1);

    XClassDeinit((XClass*)&probe);
}

/* ============ ⑨ setTabText/setTabIcon 的 updateGeometry（2026-11-22） ====
 * 依据：
 *  - QTabBar::setTabText → QTabBarPrivate::refresh() → 尾部
 *    `q->updateGeometry()`（qtabbar.cpp:1189-1201 → :823-843）。
 *  - QTabBar::setTabIcon 的 simpleIconChange（qtabbar.cpp:1249-1260）：
 *    **新旧图标都非空** ⇒ 只 `update(tabRect(index))`；否则 refresh()
 *    （含 updateGeometry）。
 * 断言口径同 XToolBoxAlignTest.itemIconInvalidatesGeometry：父布局
 * m_isDirty 观测。 */
XQ_TEST(XTabBar, textAndIconUpdateGeometry)
{
    XWidget* host;
    XBoxLayout* layout;
    XTabBar* bar;

    host = XWidget_create(NULL, 0);
    XQ_REQUIRE(host != NULL);
    layout = XBoxLayout_create(XBoxLayoutDirection_TopToBottom, NULL);
    XQ_REQUIRE(layout != NULL);
    bar = XTabBar_create(host, 0); /* 须有父：updateGeometry 走父布局失效。 */
    XQ_REQUIRE(bar != NULL);
    XWidget_setLayout(host, (XLayout*)layout);
    XBoxLayout_addWidget(layout, (XWidget*)bar);
    XWidget_resize(host, 200, 40);
    XQ_EQ_I64(XTabBar_addTab_2(bar, "aa"), 0);
    XQ_EQ_I64(XTabBar_addTab_2(bar, "bb"), 1);
    XWidget_show(host);

    layout->m_base.m_isDirty = 0;
    XTabBar_setTabText_2(bar, 0, "aaaa");
    XQ_CHECK_MSG(layout->m_base.m_isDirty != 0,
                 "setTabText 必须 updateGeometry 使父布局失效"
                 "（QTabBarPrivate::refresh 尾部 updateGeometry）");

    /* 无→有：图标占位出现，布局/首选尺寸都变。 */
    layout->m_base.m_isDirty = 0;
    XTabBar_setTabIcon_2(bar, 0, "a.png");
    XQ_CHECK_MSG(layout->m_base.m_isDirty != 0,
                 "图标从无到有必须 updateGeometry（refresh 分支）");

    /* 有→有：simpleIconChange，只重画页签矩形，不得 updateGeometry。 */
    layout->m_base.m_isDirty = 0;
    XTabBar_setTabIcon_2(bar, 0, "b.png");
    XQ_CHECK_MSG(layout->m_base.m_isDirty == 0,
                 "新旧图标都非空 ⇒ simpleIconChange 只 update(tabRect)，"
                 "不得 updateGeometry（qtabbar.cpp:1249-1260）");
    XQ_EQ_STR(XTabBar_tabIcon_2(bar, 0), "b.png");

    /* 有→无：占位消失，回到 refresh 分支。 */
    layout->m_base.m_isDirty = 0;
    XTabBar_setTabIcon(bar, 0, NULL);
    XQ_CHECK_MSG(layout->m_base.m_isDirty != 0,
                 "清除图标（有→无）必须 updateGeometry（refresh 分支）");
    XQ_EQ_STR(XTabBar_tabIcon_2(bar, 0), "");

    XClassDelete((XClass*)host); /* bar 随 host 析构。 */
    XClassDelete((XClass*)layout);
}

/* ============ ⑩ tabBarClicked：任意键 + 空白 -1（qtabbar.cpp:2122-2137） ===
 * Qt 的 mousePressEvent 先在**滚动按钮区之外**无条件
 * `emit tabBarClicked(indexAtPos(pos))`（任意鼠标键、空白 -1），随后才判
 * `event->button() != Qt::LeftButton` 忽略。旧实现只左键且只命中页签时发。 */
XQ_TEST(XTabBar, tabBarClickedAnyButtonAndBlank)
{
    XTabBar* bar = XTabBar_create(NULL, 0);
    XRect r0;
    XRect r1;
    int blankX;
    int cur;

    XQ_REQUIRE(bar != NULL);
    XWidget_setGeometry((XWidget*)bar, 0, 0, 400, TAB_ALIGN_TAB_H);
    /* 关闭 expanding 才能留出空白区（自然宽平铺）。 */
    XTabBar_setExpanding(bar, false);
    XQ_EQ_I64(XTabBar_addTab_2(bar, "aa"), 0);
    XQ_EQ_I64(XTabBar_addTab_2(bar, "bb"), 1);
    r0 = XTabBar_tabRect(bar, 0);
    XQ_REQUIRE(!XRect_isNull(&r0));
    r1 = XTabBar_tabRect(bar, 1);
    XQ_REQUIRE(!XRect_isNull(&r1));
    blankX = r1.x + r1.width + 5;
    XQ_REQUIRE(blankX < 400);
    tb_reset();
    tb_attach(bar);
    cur = XTabBar_currentIndex(bar);

    /* ① 右键点页签 1：也要发 tabBarClicked(1)，但不切页。 */
    tb_reset();
    tb_mouseButton((XWidget*)bar, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                   XMouseButton_RightButton, r1.x + r1.width / 2,
                   r1.y + r1.height / 2);
    XQ_EQ_I64(tb_clicked, 1);
    XQ_EQ_I64(tb_lastClicked, 1);
    XQ_EQ_I64(XTabBar_currentIndex(bar), cur);

    /* ② 左键点空白：发 tabBarClicked(-1)（Qt indexAtPos 空白返回 -1）。 */
    tb_reset();
    tb_mouseButton((XWidget*)bar, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                   XMouseButton_LeftButton, blankX, r0.y + r0.height / 2);
    XQ_EQ_I64(tb_clicked, 1);
    XQ_EQ_I64(tb_lastClicked, -1);
    XQ_EQ_I64(XTabBar_currentIndex(bar), cur);

    /* ③ 右键点空白：同样发 -1（任意鼠标键语义）。 */
    tb_reset();
    tb_mouseButton((XWidget*)bar, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                   XMouseButton_RightButton, blankX, r0.y + r0.height / 2);
    XQ_EQ_I64(tb_clicked, 1);
    XQ_EQ_I64(tb_lastClicked, -1);
    XQ_EQ_I64(XTabBar_currentIndex(bar), cur);

    XClassDelete((XClass*)bar);
}

/* ============ ⑪ tabBarDoubleClicked：任意键 + -1 + 复派 press ==========
 * 依据 QTabBar::mouseDoubleClickEvent（qtabbar.cpp:2350-2360）：
 *  ① 滚动按钮区之外 `emit tabBarDoubleClicked(tabAt(pos))`（任意键、可 -1）；
 *  ② 尾部 `mousePressEvent(event)` 复派——所以双击同时会发 tabBarClicked
 *     并走切页/拖拽起手。 */
XQ_TEST(XTabBar, tabBarDoubleClickedAnyButtonAndRepress)
{
    XTabBar* bar = XTabBar_create(NULL, 0);
    XRect r0;
    XRect r1;
    XRect r2;
    int blankX;

    XQ_REQUIRE(bar != NULL);
    XWidget_setGeometry((XWidget*)bar, 0, 0, 400, TAB_ALIGN_TAB_H);
    XTabBar_setExpanding(bar, false);
    XQ_EQ_I64(XTabBar_addTab_2(bar, "aa"), 0);
    XQ_EQ_I64(XTabBar_addTab_2(bar, "bb"), 1);
    XQ_EQ_I64(XTabBar_addTab_2(bar, "cc"), 2);
    r0 = XTabBar_tabRect(bar, 0);
    XQ_REQUIRE(!XRect_isNull(&r0));
    r1 = XTabBar_tabRect(bar, 1);
    XQ_REQUIRE(!XRect_isNull(&r1));
    r2 = XTabBar_tabRect(bar, 2);
    XQ_REQUIRE(!XRect_isNull(&r2));
    blankX = r2.x + r2.width + 5;
    XQ_REQUIRE(blankX < 400);
    tb_reset();
    tb_attach(bar);
    XTabBar_setCurrentIndex(bar, 0);
    tb_reset();

    /* ① 右键双击页签 1：双击信号载荷 1；复派 press 再发 clicked(1)，
     *    非左键不切页。 */
    tb_mouseButton((XWidget*)bar, XEVENT_TYPE_MOUSE_BUTTON_DBL_CLICK,
                   XMouseButton_RightButton, r1.x + r1.width / 2,
                   r1.y + r1.height / 2);
    XQ_EQ_I64(tb_doubleClicked, 1);
    XQ_EQ_I64(tb_lastDouble, 1);
    XQ_EQ_I64(tb_clicked, 1);
    XQ_EQ_I64(tb_lastClicked, 1);
    XQ_EQ_I64(XTabBar_currentIndex(bar), 0);

    /* ② 左键双击页签 2：双击 + 复派 press 都会发；press 切到页签 2。 */
    tb_reset();
    tb_mouseButton((XWidget*)bar, XEVENT_TYPE_MOUSE_BUTTON_DBL_CLICK,
                   XMouseButton_LeftButton, r2.x + r2.width / 2,
                   r2.y + r2.height / 2);
    XQ_EQ_I64(tb_doubleClicked, 1);
    XQ_EQ_I64(tb_lastDouble, 2);
    XQ_EQ_I64(tb_clicked, 1);
    XQ_EQ_I64(tb_lastClicked, 2);
    XQ_EQ_I64(XTabBar_currentIndex(bar), 2);

    /* ③ 左键双击空白：双击信号 -1；复派 press 的 clicked 也是 -1，
     *    且不切页。 */
    tb_reset();
    tb_mouseButton((XWidget*)bar, XEVENT_TYPE_MOUSE_BUTTON_DBL_CLICK,
                   XMouseButton_LeftButton, blankX, r0.y + r0.height / 2);
    XQ_EQ_I64(tb_doubleClicked, 1);
    XQ_EQ_I64(tb_lastDouble, -1);
    XQ_EQ_I64(tb_clicked, 1);
    XQ_EQ_I64(tb_lastClicked, -1);
    XQ_EQ_I64(XTabBar_currentIndex(bar), 2);

    XClassDelete((XClass*)bar);
}

/**
 * @brief QTabWidget::TabShape × TabPosition → QTabBar::Shape 映射。
 * @details 对标 Qt 6.8.3 qtabwidget.cpp:1421-1435 `_q_tb_tabBarShapeFrom`：
 *          Rounded × N/S/W/E = 0/1/2/3，Triangular × N/S/W/E = 4/5/6/7，
 *          非法方位一律回落 RoundedNorth=0（即使 Triangular）。
 *          这条映射是 XMainWindow/XMdiArea 的 setTabShape/setTabPosition
 *          正确落位的前提（直接喂 TabShape 码会把 Triangular 画成 South）。
 */
XQ_TEST(XTabBar, shapeFromTabShapePosition)
{
    /* Rounded(0) 四方位。 */
    XQ_EQ_I64(XTabBar_shapeFromTabShapePosition(0, 0), 0);
    XQ_EQ_I64(XTabBar_shapeFromTabShapePosition(0, 1), 1);
    XQ_EQ_I64(XTabBar_shapeFromTabShapePosition(0, 2), 2);
    XQ_EQ_I64(XTabBar_shapeFromTabShapePosition(0, 3), 3);
    /* Triangular(1) 四方位 ⇒ 4..7。 */
    XQ_EQ_I64(XTabBar_shapeFromTabShapePosition(1, 0), 4);
    XQ_EQ_I64(XTabBar_shapeFromTabShapePosition(1, 1), 5);
    XQ_EQ_I64(XTabBar_shapeFromTabShapePosition(1, 2), 6);
    XQ_EQ_I64(XTabBar_shapeFromTabShapePosition(1, 3), 7);
    /* 非法方位 → RoundedNorth（Qt 原文，即使 Triangular）。 */
    XQ_EQ_I64(XTabBar_shapeFromTabShapePosition(1, 9), 0);
    XQ_EQ_I64(XTabBar_shapeFromTabShapePosition(0, -1), 0);
}

/* ============ 三角页签的 Qt 10 点多边形（2026-11-26 对齐） ============
 *
 * 依据 Qt 6.8.3 `QCommonStyle::drawControl` 的 CE_TabBarTabShape
 * （styles/qcommonstyle.cpp）：
 *  - 三角四档用 **`QPolygon a(10)`**（:1894），不是 4 点梯形：
 *    N/S 族 :1896-1922、E/W 族 :1923-1946；台肩由
 *    `p2=(x++, y-1)` / `++x` / `p3=(x++, y++)` 两个后自增造成
 *    ⇒ 比 4 点近似多出「2px 竖壁 + 1px 台阶」；
 *  - 未选中页签先按 :1851-1880 两段预调整：① 把 tabOverlap 从贴 pane
 *    一侧收进来（`int tabOverlap = onlyOne ? 0 : pixelMetric(
 *    PM_TabBarTabOverlap, opt, widget);`，:1851-1853；North 收底 /
 *    South 收顶 / West 收右 / East 收左）；② 再三边内缩 1px（:1855-1880）。
 *    选中档整块不执行（`if (!selected)` 包住两段，:1855）；
 *  - 本测试的 tabOverlap 取 **TB_TAB_OVERLAP=3**（与产品样式
 *    XCommonStyle 自报的 PM_TabBarTabOverlap 同值，XCommonStyle.c
 *    的该 case 对标 qcommonstyle.cpp:4695）。**Qt 6.8.0 探针实测**
 *    （QCommonStyle + offscreen，页签矩形 60×24 / 24×60，position=
 *    Beginning 与 OnlyOneTab 对照，未选中档）：
 *      shape 4 North：pane 侧出血由 `y=36`（=矩形底+1）收到 **33**
 *                     （=矩形底-2，即底边收 3）；背离侧仍 y=13；
 *      shape 5 South：pane 侧由 `y=11` 收到 **14**（顶边收 3）；底仍 34；
 *      shape 6 West ：pane 侧由 `x=44` 收到 **41**（右边收 3）；左仍 21；
 *      shape 7 East ：pane 侧由 `x=19` 收到 **22**（左边收 3）；右仍 42；
 *    选中档四 shape 在 position 四值下**像素完全一致**（tabOverlap 不生效）。
 *  - 绘制端 `setRenderHint(Antialiasing)`（:1916/:1941），并配
 *    `translate(0, 0.5)`（N/S，:1917）/ `translate(0.5, 0)`（E/W，:1942）；
 *    本库整数光栅的顶点先取整、横/竖描边按 Bresenham 整行落在坐标 c
 *    那一行（等价于 Qt 加了 0.5 之后的落位）⇒ 该 0.5 平移由坐标本身
 *    承担（口径与 XFusionStyle.c:174-178 同，见 XCommonStyle.c 绘制块注）；
 *  - p0/p1 与镜像出的末点**越出页签矩形 1px**，压在 pane 一侧（:1898/:1925）；
 *  - Rounded*（0..3）**不产生多边形**：Qt 的 switch 只列 Triangular 四档，
 *    圆角档由 Fusion 的 `drawRoundedRect(..., 2.0, 2.0)` 绘制
 *    （qfusionstyle.cpp:1740/1745）。
 *
 * 本段锁「几何契约」而不是实现细节：参照多边形在测试里按 Qt 原文独立
 * 重算（tb_qtTabPolygon，不复用产品代码），再与**真实样式绘制出的像素**
 * 逐项比对（包围盒/出血方向/台阶空白/AA 混合/1px 纯描边/tabOverlap
 * 落位/OnlyOneTab 与选中档不消费该度量）。 */

/** @brief 探测画布底色：不出现在任何调色板角色里，也不与填充/描边混同。 */
#define TB_SHAPE_BG       0xFF00FF01u
/** @brief 未选中页签底（palette Button ⇒ ubase）。 */
#define TB_SHAPE_BUTTON   0xFF101010u
/** @brief 选中页签底（palette Base）。 */
#define TB_SHAPE_BASE     0xFF202020u
/** @brief 选中页签描边（palette Light）。 */
#define TB_SHAPE_LIGHT    0xFFD0D000u
/** @brief 未选中页签描边（palette Dark）。 */
#define TB_SHAPE_DARK     0xFF0000D0u
/** @brief 探测画布尺寸（页签矩形的 pane 侧出血要被完整看到）。
 * @details 横排页签取 60×24（South 出血到 y=36）；竖排页签取 24×60
 *          （E/W 族的 p0/p9 在 y=70、选中档到 71）⇒ 画布高度必须
 *          盖住 71，否则出血被画布裁掉、包围盒断言读到的只是裁边
 *          （2026-11-26 首跑即踩：高 60 时 shape=6/7 下缘读到 59）。 */
#define TB_SHAPE_CANVAS_W 100
#define TB_SHAPE_CANVAS_H 90

/** @brief 相邻页签压盖量（PM_TabBarTabOverlap）的参照值。
 * @details 产品样式 **XCommonStyle** 自报 3（XCommonStyle.c:4397 的
 *          `case XStylePM_TabBarTabOverlap: return XStyle_dpiScaled(3, …)`，
 *          对标 qcommonstyle.cpp:4695 的 `ret = 3`）；Fusion 覆盖层自报 1
 *          （XFusionStyle.c 对标 qfusionstyle.cpp:2977）。本测试全部用
 *          **XCommonStyle_create()** 绘图（见 tb_paintTabShape）⇒ 参照值取 3。
 *          唯一可见页签（position==OnlyOneTab）按 Qt :1853 取 0。 */
#define TB_TAB_OVERLAP 3

/** @brief 测试用页签调色板：每个被 xcs_drawTabShape 消费的角色都给一个
 *         互不相同、且与 TB_SHAPE_BG 相距很远的颜色（AA 半覆盖像素既
 *         不等于底色也不等于纯色，才能被单独数出来）。 */
static void tb_tabShapePalette(XPalette* p)
{
    XColor c;
    if (!p) return;
    XPalette_init_default(p);
    XColor_setRgba(&c, TB_SHAPE_BUTTON);
    XPalette_setColor(p, XPaletteColorGroup_Active,
                      XPaletteColorRole_Button, c);
    XColor_setRgba(&c, TB_SHAPE_BASE);
    XPalette_setColor(p, XPaletteColorGroup_Active,
                      XPaletteColorRole_Base, c);
    XColor_setRgba(&c, TB_SHAPE_LIGHT);
    XPalette_setColor(p, XPaletteColorGroup_Active,
                      XPaletteColorRole_Light, c);
    XColor_setRgba(&c, TB_SHAPE_DARK);
    XPalette_setColor(p, XPaletteColorGroup_Active,
                      XPaletteColorRole_Dark, c);
    XColor_setRgba(&c, 0xFF404040u);
    XPalette_setColor(p, XPaletteColorGroup_Active,
                      XPaletteColorRole_Window, c);
    XColor_setRgba(&c, 0xFF505050u);
    XPalette_setColor(p, XPaletteColorGroup_Active,
                      XPaletteColorRole_WindowText, c);
    XColor_setRgba(&c, 0xFF606060u);
    XPalette_setColor(p, XPaletteColorGroup_Active,
                      XPaletteColorRole_Mid, c);
}

/** @brief Qt 6.8.3 三角页签 10 点多边形的**独立参照实现**。
 * @details 逐点复刻 qcommonstyle.cpp:1851-1948：未选中档先做两段预调整
 *          （① tabOverlap 从贴 pane 一侧收进来，:1853；② 三边内缩
 *          1px），tabOverlap = onlyOne ? 0 : TB_TAB_OVERLAP（:1853）；
 *          选中档两段都不做（`if (!selected)`，:1855）。
 *          **参照实现自己走路**：不复用产品代码，也不读产品的 pixelMetric
 *          —— 值来自 TB_TAB_OVERLAP 常量（其来源是 Qt 原文的 ret=3）。
 *          点序与绝对坐标都按 Qt：`a.translate(rect.left(), rect.top())`。
 * @param shape 形状（4..7）。
 * @param tab 页签矩形。
 * @param selected 是否当前页（决定是否做预调整）。
 * @param onlyOne 是否唯一可见页签（position==OnlyOneTab ⇒ tabOverlap=0）。
 * @param pts 输出 10 点。
 * @return 点数（10）；参数无效返回 0。 */
static int tb_qtTabPolygon(int shape, const XRect* tab, bool selected,
                           bool onlyOne, XPoint pts[10])
{
    XPoint a[10];
    XRect r;
    int tabOverlap = onlyOne ? 0 : TB_TAB_OVERLAP;
    int w, h, x0, y0, right, bottom, i;
    if (!tab || !pts || shape < 4 || shape > 7) return 0;
    r = *tab;
    if (!selected) {
        /* Qt 的两段 adjust 按原文顺序叠加（:1855-1880）。 */
        switch (shape) {
        case 4: /* North：adjust(0,0,0,-tabOverlap) + (1,1,-1,0) */
            r.height -= tabOverlap;
            r.x += 1; r.y += 1; r.width -= 2; r.height -= 1;
            break;
        case 5: /* South：adjust(0,tabOverlap,0,0) + (1,0,-1,-1) */
            r.y += tabOverlap; r.height -= tabOverlap;
            r.x += 1; r.width -= 2; r.height -= 1;
            break;
        case 6: /* West：adjust(0,0,-tabOverlap,0) + (1,1,0,-1) */
            r.width -= tabOverlap;
            r.x += 1; r.y += 1; r.width -= 1; r.height -= 2;
            break;
        default: /* East：adjust(tabOverlap,0,0,0) + (0,1,-1,-1) */
            r.x += tabOverlap; r.width -= tabOverlap;
            r.y += 1; r.width -= 1; r.height -= 2;
            break;
        }
    }
    w = r.width;
    h = r.height;
    if (w < 2 || h < 2) return 0;
    if (shape == 4 || shape == 5) {
        right = w - 1;
        y0 = h - 2;
        x0 = y0 / 3;
        a[0].x = 0;      a[0].y = -1;
        a[1].x = 0;      a[1].y = 0;
        a[2].x = x0;     a[2].y = y0 - 1;
        a[3].x = x0 + 2; a[3].y = y0;
        a[4].x = x0 + 3; a[4].y = y0 + 1;
        for (i = 0; i < 5; ++i) {
            a[9 - i].x = right - a[i].x;
            a[9 - i].y = a[i].y;
        }
        if (shape == 4) {
            for (i = 0; i < 10; ++i) a[i].y = h - 1 - a[i].y;
        }
    } else {
        bottom = h - 1;
        x0 = w - 2;
        y0 = x0 / 3;
        a[0].x = -1;     a[0].y = 0;
        a[1].x = 0;      a[1].y = 0;
        a[2].x = x0 - 1; a[2].y = y0;
        a[3].x = x0;     a[3].y = y0 + 2;
        a[4].x = x0 + 1; a[4].y = y0 + 3;
        for (i = 0; i < 5; ++i) {
            a[9 - i].x = a[i].x;
            a[9 - i].y = bottom - a[i].y;
        }
        if (shape == 6) {
            for (i = 0; i < 10; ++i) a[i].x = w - 1 - a[i].x;
        }
    }
    for (i = 0; i < 10; ++i) {
        pts[i].x = a[i].x + r.x;
        pts[i].y = a[i].y + r.y;
    }
    return 10;
}

/** @brief 把 CE_TabBarTabShape 画进已初始化的离屏图（调用方负责填底色）。
 * @details 直接驱动**新建的 XCommonStyle**（与 XTabBar 用的默认样式同一实现），
 *          选项按 XTabBar 的下发口径填（m_tabSelected / m_state /
 *          m_optionType==Tab）。**用自带实例而不是 XStyle_defaultStyle()**：
 *          整套用例里别的用例可能装过全局样式表（XStyle_installStyleSheet
 *          会换掉默认样式），自带实例才不受执行顺序影响。
 * @param img 目标离屏图（调用方负责先填 TB_SHAPE_BG）。
 * @param shape 页签形状（Qt QTabBar::Shape 0..7）。
 * @param selected 是否当前页。
 * @param rect 页签矩形。
 * @param position 段位置（XStyleOptionTabPosition 值；唯一可见页签传
 *        XStyleOptionTabPosition_OnlyOneTab ⇒ tabOverlap 取 0，
 *        对标 qcommonstyle.cpp:1853）。**注意**这是 QStyleOptionTab::position
 *        （段位置），与基类 m_tabPosition（本库作「形状方位」用）不是同一
 *        字段；XTabBar 按首/末可见页签置位（XTabBar.c:1306-1313）。
 * @return 成功返回 true。 */
static bool tb_paintTabShape(XImage* img, int shape, bool selected,
                             const XRect* rect, int position)
{
    XStyleOptionTab opt;
    XPainter painter;
    XPalette pal;
    XCommonStyle* style;
    if (!img || !rect) return false;
    style = XCommonStyle_create();
    if (!style) return false;
    tb_tabShapePalette(&pal);
    XPainter_init(&painter, NULL);
    if (!XPainter_begin_image(&painter, img)) {
        XPainter_deinit(&painter);
        XClassDelete((XClass*)style);
        return false;
    }
    XStyleOptionTab_init(&opt, XStyleCE_TabBarTabShape);
    opt.m_base.m_rect = *rect;
    opt.m_shape = shape;
    opt.m_position = position;
    opt.m_base.m_tabSelected = selected;
    opt.m_base.m_state = XStyleState_Enabled |
        (selected ? XStyleState_Selected : XStyleState_None);
    opt.m_base.m_palette = pal;
    XStyle_drawControl_base((XStyle*)style, XStyleCE_TabBarTabShape,
                            &opt.m_base, &painter, NULL);
    XPainter_deinit(&painter);
    XClassDelete((XClass*)style);
    return true;
}

/** @brief 已绘制像素（!= TB_SHAPE_BG）的包围盒。 */
static bool tb_tabShapeBBox(const XImage* img, XRect* out)
{
    int x, y, w, h, minX, minY, maxX, maxY;
    if (!img || !out) return false;
    w = XImage_width(img);
    h = XImage_height(img);
    minX = w;
    minY = h;
    maxX = -1;
    maxY = -1;
    for (y = 0; y < h; ++y) {
        for (x = 0; x < w; ++x) {
            if (XImage_pixel(img, x, y) == TB_SHAPE_BG) continue;
            if (x < minX) minX = x;
            if (x > maxX) maxX = x;
            if (y < minY) minY = y;
            if (y > maxY) maxY = y;
        }
    }
    if (maxX < 0) return false;
    XRect_init(out, minX, minY, maxX - minX + 1, maxY - minY + 1);
    return true;
}

/** @brief AA 混合像素数：既非底色、也非纯填充/纯描边的像素。
 * @details 抗锯齿关闭时三色之外不可能出现任何值（填充与 1px 描边都是
 *          整数像素全覆盖）⇒ 本值恒 0；开启后斜边/台阶边缘必有半覆盖像素。 */
static int tb_tabShapeAACount(const XImage* img)
{
    int x, y, w, h, n = 0;
    if (!img) return 0;
    w = XImage_width(img);
    h = XImage_height(img);
    for (y = 0; y < h; ++y) {
        for (x = 0; x < w; ++x) {
            uint32_t px = XImage_pixel(img, x, y);
            if (px != TB_SHAPE_BG && px != TB_SHAPE_BUTTON &&
                px != TB_SHAPE_BASE && px != TB_SHAPE_DARK &&
                px != TB_SHAPE_LIGHT)
                ++n;
        }
    }
    return n;
}

/** @brief 多边形（10 点）的包围盒，供「参照几何」比对用。 */
static void tb_polyBBox(const XPoint pts[10], XRect* out)
{
    int i, minX, minY, maxX, maxY;
    if (!pts || !out) return;
    minX = maxX = pts[0].x;
    minY = maxY = pts[0].y;
    for (i = 1; i < 10; ++i) {
        if (pts[i].x < minX) minX = pts[i].x;
        if (pts[i].x > maxX) maxX = pts[i].x;
        if (pts[i].y < minY) minY = pts[i].y;
        if (pts[i].y > maxY) maxY = pts[i].y;
    }
    XRect_init(out, minX, minY, maxX - minX + 1, maxY - minY + 1);
}

/** @brief 两幅同尺寸离屏图逐像素相等（锁「同一几何、不同 position 值」）。 */
static bool tb_tabShapeSamePixels(const XImage* a, const XImage* b)
{
    int x, y;
    if (!a || !b) return false;
    if (XImage_width(a) != XImage_width(b) ||
        XImage_height(a) != XImage_height(b)) return false;
    for (y = 0; y < XImage_height(a); ++y) {
        for (x = 0; x < XImage_width(a); ++x) {
            if (XImage_pixel(a, x, y) != XImage_pixel(b, x, y)) return false;
        }
    }
    return true;
}

/** @brief 断言「样式实际画出的包围盒」落在参照多边形包围盒的 ±1 内。
 * @details ±1 的来源：1px 描边的抗锯齿半覆盖可能多吃一行/列（与改前
 *          的逐边断言同口径）。失败消息里同时报实测值与参照值。 */
static void tb_checkBBoxNear(const XRect* got, const XRect* ref,
                             int shape, const char* tag)
{
    int gx1, gy1;
    if (!got || !ref) return;
    gx1 = got->x + got->width - 1;
    gy1 = got->y + got->height - 1;
    XQ_CHECK_MSG(got->x >= ref->x - 1 && got->x <= ref->x,
                 "shape=%d %s 包围盒左缘 %d 应在 [%d,%d]",
                 shape, tag, got->x, ref->x - 1, ref->x);
    XQ_CHECK_MSG(got->y >= ref->y - 1 && got->y <= ref->y,
                 "shape=%d %s 包围盒上缘 %d 应在 [%d,%d]",
                 shape, tag, got->y, ref->y - 1, ref->y);
    XQ_CHECK_MSG(gx1 >= ref->x + ref->width - 1 && gx1 <= ref->x + ref->width,
                 "shape=%d %s 包围盒右缘 %d 应在 [%d,%d]",
                 shape, tag, gx1, ref->x + ref->width - 1,
                 ref->x + ref->width);
    XQ_CHECK_MSG(gy1 >= ref->y + ref->height - 1 && gy1 <= ref->y + ref->height,
                 "shape=%d %s 包围盒下缘 %d 应在 [%d,%d]",
                 shape, tag, gy1, ref->y + ref->height - 1,
                 ref->y + ref->height);
}

/**
 * @brief 三角四档（TriangularNorth/South/West/East）的 Qt 10 点多边形几何
 *        与 PM_TabBarTabOverlap 预调整。
 * @details 锁这些契约：
 *          ① tabOverlap：未选中档先按 Qt 的 `rect.adjust(...,-tabOverlap)`
 *             把压盖量从**贴 pane 一侧**收进来（qcommonstyle.cpp:1855-1880），
 *             度量为 TB_TAB_OVERLAP(=3) ⇒ North 底边 -3、South 顶边 +3、
 *             West 右边 -3、East 左边 +3（净落位；绝对值见下）；
 *          ② 肩部台阶：p2 与 p7 那两格在平边行上必须是底色 —— 旧的 4 点
 *             梯形近似会把它填满；
 *          ③ Antialiasing：必须存在半覆盖混合像素；
 *          ④ 平边（p4→p5）是**恰好 1px 的纯描边**、内侧一行是纯填充
 *             —— 即 Qt 用 `translate(0.5)` 达成的「描边不跨两行」；
 *          ⑤ 选中档**不受 tabOverlap 影响**（Qt 的 `if (!selected)` 把
 *             两段 adjust 一起跳过，:1855；Qt 6.8.0 探针：选中档在
 *             position 四值下像素一致）⇒ pane 侧仍按原口径越出矩形 1px；
 *          ⑥ OnlyOneTab 档 tabOverlap 取 0（:1853）⇒ 未选中几何回到
 *             「未收 3px」的原口径；Beginning/Middle/End 三值几何相同
 *             （Qt 只对 OnlyOneTab 清零；Fusion 的圆角档对 End 也清零，
 *             qfusionstyle.cpp:1673，三角档不适用）。
 */
XQ_TEST(XTabBar, triangularShapeQtTenPointPolygon)
{
    static const int shapes[4] = { 4, 5, 6, 7 }; /* N/S/W/E Triangular */
    XRect tabNS;
    XRect tabEW;
    XImage img;
    XImage imgAlt;
    int s;

    /* 横排页签 60×24、竖排页签 24×60（E/W 族的「截面厚」是宽，Qt 的
     * x = width-2 / y = x/3 只在竖排比例下才有意义）。 */
    XRect_init(&tabNS, 20, 12, 60, 24);
    XRect_init(&tabEW, 20, 12, 24, 60);
    XMemset(&img, 0, sizeof(img));
    XMemset(&imgAlt, 0, sizeof(imgAlt));
    XImage_init_ex(&img, TB_SHAPE_CANVAS_W, TB_SHAPE_CANVAS_H,
                   XImageFormat_ARGB32);
    XImage_init_ex(&imgAlt, TB_SHAPE_CANVAS_W, TB_SHAPE_CANVAS_H,
                   XImageFormat_ARGB32);

    for (s = 0; s < 4; ++s) {
        int shape = shapes[s];
        XRect tab = (shape == 4 || shape == 5) ? tabNS : tabEW;
        XPoint pts[10];
        XPoint ptsOne[10];
        XPoint ptsSel[10];
        XRect ref;
        XRect refOne;
        XRect refSel;
        XRect bbox;

        /* 参照多边形（未选中、非 OnlyOneTab ⇒ tabOverlap = TB_TAB_OVERLAP）。 */
        XMemset(pts, 0, sizeof(pts));
        XQ_CHECK_MSG(tb_qtTabPolygon(shape, &tab, false, false, pts) == 10,
                     "shape=%d 参照多边形应为 10 点", shape);
        tb_polyBBox(pts, &ref);
        /* 参照多边形（未选中、OnlyOneTab ⇒ tabOverlap = 0，:1853）。 */
        XMemset(ptsOne, 0, sizeof(ptsOne));
        XQ_CHECK_MSG(tb_qtTabPolygon(shape, &tab, false, true, ptsOne) == 10,
                     "shape=%d OnlyOneTab 参照多边形应为 10 点", shape);
        tb_polyBBox(ptsOne, &refOne);
        /* 参照多边形（选中 ⇒ 两段预调整都不做，:1855）。 */
        XMemset(ptsSel, 0, sizeof(ptsSel));
        XQ_CHECK_MSG(tb_qtTabPolygon(shape, &tab, true, false, ptsSel) == 10,
                     "shape=%d 选中档参照多边形应为 10 点", shape);
        tb_polyBBox(ptsSel, &refSel);
        /* 画布必须先盖住三种参照多边形：否则 pane 侧出血被画布裁边，
         * 下面的包围盒断言读到的是裁边而不是形状（2026-11-26 首跑实锅：
         * E/W 族的 p0/p9 到 y=70（选中档 71），画布高只有 60 ⇒ 读到 59）。 */
        XQ_CHECK_MSG(ref.x >= 0 && ref.y >= 0 &&
                     ref.x + ref.width <= XImage_width(&img) &&
                     ref.y + ref.height <= XImage_height(&img),
                     "shape=%d 探测画布 %dx%d 必须完整盖住未选中参照 bbox "
                     "(%d,%d) %dx%d", shape, XImage_width(&img),
                     XImage_height(&img), ref.x, ref.y,
                     ref.width, ref.height);
        XQ_CHECK_MSG(refOne.x >= 0 && refOne.y >= 0 &&
                     refOne.x + refOne.width <= XImage_width(&img) &&
                     refOne.y + refOne.height <= XImage_height(&img) &&
                     refSel.x >= 0 && refSel.y >= 0 &&
                     refSel.x + refSel.width <= XImage_width(&img) &&
                     refSel.y + refSel.height <= XImage_height(&img),
                     "shape=%d 探测画布必须盖住 OnlyOne/选中参照 bbox", shape);

        /* ---- 未选中档：tabOverlap 预调整 + 1px 三边内缩 ---- */
        XImage_fill(&img, TB_SHAPE_BG);
        XQ_REQUIRE(tb_paintTabShape(&img, shape, false, &tab,
                                    XStyleOptionTabPosition_Beginning));
        XQ_REQUIRE(tb_tabShapeBBox(&img, &bbox));

        /* ① 与参照多边形逐边对齐（±1 = 1px 描边的 AA 半覆盖）。 */
        tb_checkBBoxNear(&bbox, &ref, shape, "未选中");

        /* ①-2 pane 侧（tabOverlap 落位）/ 背离侧（1px 内缩），逐族精确。
         * 期望值用「页签矩形 + TB_TAB_OVERLAP」表达，消息里带 Qt 6.8.0
         * 探针实测值（未收 3px 之前的旧值写在括号里做对照）。 */
        switch (shape) {
        case 4: /* TriangularNorth：pane 在底。
                 * adjust(0,0,0,-3) ⇒ 底边收 3；再 (1,1,-1,0) ⇒ 顶内缩 1。 */
            XQ_CHECK_MSG(bbox.y + bbox.height - 1 ==
                         tab.y + tab.height - TB_TAB_OVERLAP,
                         "shape=4 pane 侧底边=%d 应为矩形底-%d=%d"
                         "（Qt 探针 33；OnlyOne 档才是 %d）",
                         bbox.y + bbox.height - 1, TB_TAB_OVERLAP,
                         tab.y + tab.height - TB_TAB_OVERLAP,
                         tab.y + tab.height);
            XQ_CHECK_MSG(bbox.y == tab.y + 1,
                         "shape=4 未选中档顶边内缩 1px（Qt adjust(1,1,-1,0)）");
            break;
        case 5: /* TriangularSouth：pane 在顶。adjust(0,3,0,0) ⇒ 顶 +3。 */
            XQ_CHECK_MSG(bbox.y == tab.y + TB_TAB_OVERLAP - 1,
                         "shape=5 pane 侧顶边=%d 应为矩形顶+%d-1=%d"
                         "（Qt 探针 14；OnlyOne 档才是 %d）",
                         bbox.y, TB_TAB_OVERLAP,
                         tab.y + TB_TAB_OVERLAP - 1, tab.y - 1);
            XQ_CHECK_MSG(bbox.y + bbox.height - 1 == tab.y + tab.height - 2,
                         "shape=5 未选中档底边内缩 1px（Qt adjust(1,0,-1,-1)）");
            break;
        case 6: /* TriangularWest：pane 在右。adjust(0,0,-3,0) ⇒ 右边收 3。 */
            XQ_CHECK_MSG(bbox.x + bbox.width - 1 ==
                         tab.x + tab.width - TB_TAB_OVERLAP,
                         "shape=6 pane 侧右边=%d 应为矩形右-%d=%d"
                         "（Qt 探针 41；OnlyOne 档才是 %d）",
                         bbox.x + bbox.width - 1, TB_TAB_OVERLAP,
                         tab.x + tab.width - TB_TAB_OVERLAP,
                         tab.x + tab.width);
            XQ_CHECK_MSG(bbox.x == tab.x + 1,
                         "shape=6 未选中档左边内缩 1px（Qt adjust(1,1,0,-1)）");
            break;
        default: /* 7 = TriangularEast：pane 在左。adjust(3,0,0,0) ⇒ 左边 +3。 */
            XQ_CHECK_MSG(bbox.x == tab.x + TB_TAB_OVERLAP - 1,
                         "shape=7 pane 侧左边=%d 应为矩形左+%d-1=%d"
                         "（Qt 探针 22；OnlyOne 档才是 %d）",
                         bbox.x, TB_TAB_OVERLAP,
                         tab.x + TB_TAB_OVERLAP - 1, tab.x - 1);
            XQ_CHECK_MSG(bbox.x + bbox.width - 1 == tab.x + tab.width - 2,
                         "shape=7 未选中档右边内缩 1px（Qt adjust(0,1,-1,-1)）");
            break;
        }

        /* ③ Antialiasing（qcommonstyle.cpp:1916/1941）。提示位或 AA 覆盖
         *    光栅通道被裁掉的构建（XPAINTER_RENDERHINT_ON / XPAINTER_PATH_ON
         *    = 0）没有抗锯齿像素，跳过该断言。 */
#if XPAINTER_RENDERHINT_ON && XPAINTER_PATH_ON
        XQ_CHECK_MSG(tb_tabShapeAACount(&img) > 0,
                     "shape=%d 应有抗锯齿混合像素（Qt setRenderHint("
                     "Antialiasing)）", shape);
#endif

        /* ④ 平边 p4→p5：恰好 1px 纯描边、内侧纯填充、外侧底色
         *    （Qt 用 translate(0.5) 达成的「描边不跨两行」）。 */
        if (shape == 4 || shape == 5) {
            int midX = (pts[4].x + pts[5].x) / 2;
            int innerY = (shape == 4) ? pts[4].y + 1 : pts[4].y - 1;
            int outerY = (shape == 4) ? pts[4].y - 1 : pts[4].y + 1;
            /* ② 肩部台阶（N/S 族）：p2/p7 那两格在平边行上是空白 ——
             *    旧的 4 点梯形正是在这里被填满（离任何边 ≥2px，
             *    不受 AA 影响）。 */
            XQ_CHECK_MSG(XImage_pixel(&img, pts[2].x, pts[4].y) == TB_SHAPE_BG,
                         "shape=%d 左肩台阶应为底色（Qt 10 点台阶，"
                         "4 点梯形会填满）", shape);
            XQ_CHECK_MSG(XImage_pixel(&img, pts[7].x, pts[4].y) == TB_SHAPE_BG,
                         "shape=%d 右肩台阶应为底色", shape);
            XQ_CHECK_MSG(XImage_pixel(&img, pts[4].x, pts[4].y) != TB_SHAPE_BG,
                         "shape=%d 左肩台阶起点应已绘制", shape);
            XQ_CHECK_MSG(XImage_pixel(&img, pts[5].x, pts[5].y) != TB_SHAPE_BG,
                         "shape=%d 右肩台阶起点应已绘制", shape);

            XQ_CHECK_MSG(XImage_pixel(&img, midX, pts[4].y) == TB_SHAPE_DARK,
                         "shape=%d 平边中点应为纯描边色（1px 不跨行）", shape);
            XQ_CHECK_MSG(XImage_pixel(&img, midX, innerY) == TB_SHAPE_BUTTON,
                         "shape=%d 平边内侧一行应为纯填充色", shape);
            XQ_CHECK_MSG(XImage_pixel(&img, midX, outerY) == TB_SHAPE_BG,
                         "shape=%d 平边外侧一行应为底色（描边不越出）", shape);
        } else {
            int midY = (pts[4].y + pts[5].y) / 2;
            int innerX = (shape == 6) ? pts[4].x + 1 : pts[4].x - 1;
            int outerX = (shape == 6) ? pts[4].x - 1 : pts[4].x + 1;
            XQ_CHECK_MSG(XImage_pixel(&img, pts[4].x, midY) == TB_SHAPE_DARK,
                         "shape=%d 平边中点应为纯描边色（1px 不跨列）", shape);
            XQ_CHECK_MSG(XImage_pixel(&img, innerX, midY) == TB_SHAPE_BUTTON,
                         "shape=%d 平边内侧一列应为纯填充色", shape);
            XQ_CHECK_MSG(XImage_pixel(&img, outerX, midY) == TB_SHAPE_BG,
                         "shape=%d 平边外侧一列应为底色（描边不越出）", shape);
        }

        /* ---- OnlyOneTab 档：tabOverlap 取 0（qcommonstyle.cpp:1853）----
         * 唯一可见页签时压盖量不参与 ⇒ 未选中几何回到「未收 3px」的
         * 原口径（Qt 6.8.0 探针：North 底 36 / South 顶 11 / West 右 44 /
         * East 左 19，与收 3px 后的 33 / 14 / 41 / 22 恰差 3）。 */
        XImage_fill(&imgAlt, TB_SHAPE_BG);
        XQ_REQUIRE(tb_paintTabShape(&imgAlt, shape, false, &tab,
                                    XStyleOptionTabPosition_OnlyOneTab));
        XQ_REQUIRE(tb_tabShapeBBox(&imgAlt, &bbox));
        tb_checkBBoxNear(&bbox, &refOne, shape, "OnlyOneTab");
        switch (shape) {
        case 4:
            XQ_CHECK_MSG(bbox.y + bbox.height - 1 == tab.y + tab.height,
                         "shape=4 OnlyOneTab 档底边=%d 应回到矩形底+1=%d"
                         "（tabOverlap 不得参与）",
                         bbox.y + bbox.height - 1, tab.y + tab.height);
            break;
        case 5:
            XQ_CHECK_MSG(bbox.y == tab.y - 1,
                         "shape=5 OnlyOneTab 档顶边=%d 应回到矩形顶-1=%d",
                         bbox.y, tab.y - 1);
            break;
        case 6:
            XQ_CHECK_MSG(bbox.x + bbox.width - 1 == tab.x + tab.width,
                         "shape=6 OnlyOneTab 档右边=%d 应回到矩形右+1=%d",
                         bbox.x + bbox.width - 1, tab.x + tab.width);
            break;
        default:
            XQ_CHECK_MSG(bbox.x == tab.x - 1,
                         "shape=7 OnlyOneTab 档左边=%d 应回到矩形左-1=%d",
                         bbox.x, tab.x - 1);
            break;
        }

        /* Beginning/Middle/End 三值同几何：Qt 只对 OnlyOneTab 清零
         * （Fusion 的圆角档对 End 也清零，qfusionstyle.cpp:1673——三角档
         * 走 QCommonStyle，不能照抄那条）。 */
        XImage_fill(&img, TB_SHAPE_BG);
        XQ_REQUIRE(tb_paintTabShape(&img, shape, false, &tab,
                                    XStyleOptionTabPosition_Beginning));
        XImage_fill(&imgAlt, TB_SHAPE_BG);
        XQ_REQUIRE(tb_paintTabShape(&imgAlt, shape, false, &tab,
                                    XStyleOptionTabPosition_Middle));
        XQ_CHECK_MSG(tb_tabShapeSamePixels(&img, &imgAlt),
                     "shape=%d Middle 与 Beginning 像素应一致"
                     "（Qt 只清 OnlyOneTab）", shape);
        XImage_fill(&imgAlt, TB_SHAPE_BG);
        XQ_REQUIRE(tb_paintTabShape(&imgAlt, shape, false, &tab,
                                    XStyleOptionTabPosition_End));
        XQ_CHECK_MSG(tb_tabShapeSamePixels(&img, &imgAlt),
                     "shape=%d End 与 Beginning 像素应一致"
                     "（三角档不像 Fusion 圆角档对 End 清零）", shape);

        /* ---- 选中档：Qt 两段预调整都不做（!selected 闸，:1855）⇒
         *      背离侧与矩形齐平，pane 侧仍越出矩形 1px（不受 tabOverlap
         *      影响）。 ---- */
        XImage_fill(&img, TB_SHAPE_BG);
        XQ_REQUIRE(tb_paintTabShape(&img, shape, true, &tab,
                                    XStyleOptionTabPosition_Beginning));
        XQ_REQUIRE(tb_tabShapeBBox(&img, &bbox));
        tb_checkBBoxNear(&bbox, &refSel, shape, "选中");
        switch (shape) {
        case 4:
            XQ_CHECK_MSG(bbox.y == tab.y,
                         "shape=4 选中档顶边与矩形齐平（Qt 只对 !selected 内缩）");
            XQ_CHECK_MSG(bbox.y + bbox.height - 1 == tab.y + tab.height,
                         "shape=4 选中档底边仍越出矩形 1px=%d"
                         "（tabOverlap 不得作用于选中档；Qt 探针 36）",
                         tab.y + tab.height);
            break;
        case 5:
            XQ_CHECK_MSG(bbox.y + bbox.height - 1 == tab.y + tab.height - 1,
                         "shape=5 选中档底边与矩形齐平");
            XQ_CHECK_MSG(bbox.y == tab.y - 1,
                         "shape=5 选中档顶边仍越出矩形 1px（Qt 探针 11）");
            break;
        case 6:
            XQ_CHECK_MSG(bbox.x == tab.x,
                         "shape=6 选中档左边与矩形齐平");
            XQ_CHECK_MSG(bbox.x + bbox.width - 1 == tab.x + tab.width,
                         "shape=6 选中档右边仍越出矩形 1px（Qt 探针 44）");
            break;
        default:
            XQ_CHECK_MSG(bbox.x + bbox.width - 1 == tab.x + tab.width - 1,
                         "shape=7 选中档右边与矩形齐平");
            XQ_CHECK_MSG(bbox.x == tab.x - 1,
                         "shape=7 选中档左边仍越出矩形 1px（Qt 探针 19）");
            break;
        }
        /* 选中档对 position 不敏感：Beginning 与 OnlyOneTab 必须逐像素
         * 一致（Qt 的选中档根本不读 tabOverlap）。 */
        XImage_fill(&imgAlt, TB_SHAPE_BG);
        XQ_REQUIRE(tb_paintTabShape(&imgAlt, shape, true, &tab,
                                    XStyleOptionTabPosition_OnlyOneTab));
        XQ_CHECK_MSG(tb_tabShapeSamePixels(&img, &imgAlt),
                     "shape=%d 选中档 Beginning 与 OnlyOneTab 像素应一致"
                     "（选中档不消费 tabOverlap）", shape);
    }

    XClassDeinit((XClass*)&img);
    XClassDeinit((XClass*)&imgAlt);
}

/**
 * @brief 圆角四档（RoundedNorth/South/West/East）不被 10 点多边形路径影响。
 * @details Qt 的 CE_TabBarTabShape 只在 Triangular 四档构造多边形
 *          （qcommonstyle.cpp:1896/1923 的 case 标签），Rounded 档走
 *          Fusion 的 `drawRoundedRect(..., 2.0, 2.0)`（qfusionstyle.cpp:1740）。
 *          本库圆角档是「圆角矩形 + 贴边线」，其包围盒**与页签矩形逐边
 *          齐平**——三角档那条「pane 侧越出 1px」的出血绝不能出现在这里
 *          （一旦 10 点多边形被误用到圆角档，包围盒会多出 1px）。
 *          [2026-11-27 tabOverlap 预调整落地时同批加锁] 三角档新增的
 *          `PM_TabBarTabOverlap` 预调整（qcommonstyle.cpp:1851-1880）只属于
 *          三角档；本用例额外锁两件事：
 *          ① 贴边线/填充的像素签名（上亮、左右暗、中心填充）；
 *          ② position=Beginning 与 OnlyOneTab（即 tabOverlap=3 与 0 两种
 *             输入）画出的图像**逐像素相同** ⇒ 圆角路径不读该度量。
 */
XQ_TEST(XTabBar, roundedShapeUnaffectedByPolygonPath)
{
    static const int shapes[4] = { 0, 1, 2, 3 }; /* Rounded N/S/W/E */
    XRect tab;
    XRect bbox;
    XImage img;
    XImage imgAlt;
    int s;

    XRect_init(&tab, 20, 12, 60, 24);
    XMemset(&img, 0, sizeof(img));
    XMemset(&imgAlt, 0, sizeof(imgAlt));
    XImage_init_ex(&img, TB_SHAPE_CANVAS_W, TB_SHAPE_CANVAS_H,
                   XImageFormat_ARGB32);
    XImage_init_ex(&imgAlt, TB_SHAPE_CANVAS_W, TB_SHAPE_CANVAS_H,
                   XImageFormat_ARGB32);

    for (s = 0; s < 4; ++s) {
        XImage_fill(&img, TB_SHAPE_BG);
        XQ_REQUIRE(tb_paintTabShape(&img, shapes[s], false, &tab,
                                    XStyleOptionTabPosition_Beginning));
        XQ_REQUIRE(tb_tabShapeBBox(&img, &bbox));
        XQ_CHECK_MSG(bbox.x == tab.x && bbox.y == tab.y &&
                     bbox.width == tab.width && bbox.height == tab.height,
                     "shape=%d 圆角档包围盒应与页签矩形齐平"
                     "（无三角档的 pane 侧 1px 出血）：got (%d,%d,%d,%d)",
                     shapes[s], bbox.x, bbox.y, bbox.width, bbox.height);
        /* 像素签名：圆角矩形（半径 2）+ 贴边线（上亮、左右暗、中心填充）。
         * tabOverlap 预调整只属于三角档 —— 一旦泄漏到这条路径，贴边线
         * 与填充会立刻移位，这里的取样点即报红。**四角不做断言**：半径 2
         * 的圆弧在角像素是半覆盖混合（描边与填充同色，AA/整数光栅两种
         * 构建的落值不同），写死必成 flaky。 */
        XQ_CHECK_MSG(XImage_pixel(&img, tab.x + tab.width / 2, tab.y + 2) ==
                     TB_SHAPE_LIGHT,
                     "shape=%d 圆角档顶边中线应为亮边（light）", shapes[s]);
        XQ_CHECK_MSG(XImage_pixel(&img, tab.x, tab.y + tab.height / 2) ==
                     TB_SHAPE_DARK,
                     "shape=%d 圆角档左边中线应为暗边（dark）", shapes[s]);
        XQ_CHECK_MSG(XImage_pixel(&img, tab.x + tab.width - 1,
                                  tab.y + tab.height / 2) == TB_SHAPE_DARK,
                     "shape=%d 圆角档右边中线应为暗边（dark）", shapes[s]);
        XQ_CHECK_MSG(XImage_pixel(&img, tab.x + tab.width / 2,
                                  tab.y + tab.height / 2) == TB_SHAPE_BUTTON,
                     "shape=%d 圆角档中心应为页签底色（Button）", shapes[s]);
        /* 矩形/圆角路径**逐像素不受 tabOverlap 影响**：唯一可见页签
         * （tabOverlap=0 的那一档）与普通页签必须画出完全相同的图像
         * （Qt 的圆角档走 Fusion 的 drawRoundedRect，不读该度量）。 */
        XImage_fill(&imgAlt, TB_SHAPE_BG);
        XQ_REQUIRE(tb_paintTabShape(&imgAlt, shapes[s], false, &tab,
                                    XStyleOptionTabPosition_OnlyOneTab));
        XQ_CHECK_MSG(tb_tabShapeSamePixels(&img, &imgAlt),
                     "shape=%d 圆角档像素不得随 position/tabOverlap 变化",
                     shapes[s]);
    }

    XClassDeinit((XClass*)&img);
    XClassDeinit((XClass*)&imgAlt);
}

/**
 * @brief 10 点多边形经 XTabBar 的真实绘制路径落到控件像素上。
 * @details 样式单测（上两条）锁几何；这条锁**接线**：XTabBar 的
 *          paintEvent 把 m_shape 下发进 XStyleOptionTab（m_shape）后，
 *          控件抓图里必须出现三角档的肩部空白（圆角档同一位置是页签底色）。
 *          页签高 24 ⇒ x0 = (24-2)/3 = 7，台阶落在本地 x = 7..10；
 *          取 x0+1（4 点梯形的顶边从 x0 起，会填满它）。
 */
XQ_TEST(XTabBar, triangularShapeReachesWidgetPaint)
{
    XTabBar* bar = XTabBar_create(
        NULL, (XWidgetFlags)(XWindowType_Window |
                             XWindowType_FramelessWindowHint));
    XImage* rounded;
    XImage* tri;
    XRect tab;
    int shoulderX;
    int shoulderY;
    int bgX = 190;

    XQ_REQUIRE(bar != NULL);
    XWidget_setGeometry((XWidget*)bar, 0, 0, 200, 40);
    XTabBar_setExpanding(bar, false); /* 自然宽：尾部留出干净底色区。 */
    XTabBar_addTab_2(bar, "aa");
    XTabBar_addTab_2(bar, "bb");
    XTabBar_setCurrentIndex(bar, 0);
    XWidget_show((XWidget*)bar);
    tab = XTabBar_tabRect(bar, 0);
    XQ_REQUIRE(!XRect_isNull(&tab));
    shoulderX = tab.x + 7 + 1;
    shoulderY = tab.y;

    XTabBar_setShape(bar, 0); /* RoundedNorth：肩部被页签顶边线覆盖。 */
    rounded = XWidget_grab((const XWidget*)bar);
    XQ_REQUIRE(rounded != NULL);
    XTabBar_setShape(bar, 4); /* TriangularNorth：肩部露出条底色。 */
    XQ_EQ_I64(XTabBar_shape(bar), 4);
    tri = XWidget_grab((const XWidget*)bar);
    XQ_REQUIRE(tri != NULL);

    XQ_CHECK_MSG(XImage_pixel(tri, shoulderX, shoulderY) !=
                 XImage_pixel(rounded, shoulderX, shoulderY),
                 "三角档肩部台阶应与圆角档不同（10 点台阶生效）");
    XQ_CHECK_MSG(XImage_pixel(tri, shoulderX, shoulderY) ==
                 XImage_pixel(tri, bgX, shoulderY),
                 "三角档肩部台阶应等于页签条底色（台阶是空的）");
    XQ_CHECK_MSG(XImage_pixel(tri, tab.x + tab.width / 2, tab.y + 5) !=
                 XImage_pixel(tri, bgX, tab.y + 5),
                 "三角档页签本体仍应绘制");

    XClassDelete((XClass*)tri);
    XClassDelete((XClass*)rounded);
    XClassDelete((XClass*)bar);
}

/* ==================== ⑧ 无障碍：per-tab 子对象与事件 ====================
 * 对齐依据（Qt 6.8.3 源码，本机源码树）：
 *   · QTabBar::setAccessibleTabName（qtabbar.cpp:2835-2844）：写入后
 *     **无条件**发 QAccessible::NameChanged，并 `event.setChild(index)`；
 *     没有「同值早退」（与 setTabText 等 setter 不同）；
 *   · QTabBar::accessibleTabName（:2849-2855）：越界返回空字符串；
 *   · QTabBar::setCurrentIndex 的无障碍块（:1428-1438）：**整块先过
 *     QAccessible::isActive() 闸**（qaccessible.cpp:859-863 直读平台旗标；
 *     本框架 XPlatformAccessibility_isDispatchActive/isActive/setActive
 *     同口径），闸开时 hasFocus 先发 Focus、随后发 Selection，**两条都
 *     setChild(index)**；同索引早退；
 *   · QAccessibleTabBar（widgets/accessible/complexwidgets.cpp:48-270）：
 *     childCount = count + 2（页签 + 左右滚动按钮，:250-254）；
 *   · QAccessibleTabButton（:57-160）：role=PageTab、
 *     text(Name)=accessibleTabName 为空则回落 qt_accStripAmp(tabText)
 *     （:110-124）、text(Description)=tabToolTip、text(Help)=tabWhatsThis、
 *     rect=mapToGlobal(tabRect(i))（:89-94）、
 *     state=父状态+selectable+(focused=selected=当前页)（:79-86）、
 *     press ⇒ setCurrentIndex(i)（:152-157）；
 *   · qt_accStripAmp/qt_accAmpIndex（qaccessiblewidget.cpp:66-103）：
 *     去掉一个助记符 '&'，再把 "&&" 折成 '&'。
 * 事件侧对齐 QAccessible::updateAccessibility（qaccessible.cpp:920-943）：
 * 已安装观察者时只交给观察者（本用例靠它抓「事件带了哪个子槽位」）。
 */
XQ_TEST(XTabBar, accessibleTabNamePerTabEvents)
{
    XTabBar* bar;
    XPushButton* button;
    XWidget* widget;
    const XAccessibleChildProvider* provider;
    XAccessibleChildInfo info;
    XRect tabRect;
    XPoint origin;
    XPlatformAccessibility* bridge;   /* 激活闸驱动（宿主级，自建则自删）。 */
    bool bridgeOwned;                 /* 桥接是否本用例自建。 */
    bool bridgeWasActive;             /* 宿主原激活态（收尾复原）。 */
    int before;

    bar = XTabBar_create(NULL, 0);
    XQ_REQUIRE(bar != NULL);
    widget = (XWidget*)bar;
    XWidget_setGeometry(widget, 0, 0, 400, TAB_ALIGN_TAB_H);
    XTabBar_addTab_2(bar, "&File");
    XTabBar_addTab_2(bar, "二");
    XTabBar_addTab_2(bar, "三");
    XTabBar_setCurrentIndex(bar, 0);

    /* ---- ① 子对象模型（provider）：页签条 = 页签 + 2 滚动按钮 ---- */
    provider = XPlatformAccessibility_childProviderFor(widget);
    XQ_CHECK_PTR(provider);
    XQ_REQUIRE(provider != NULL);
    XQ_CHECK(provider->supports(widget));
    XQ_CHECK(!provider->supports(NULL));
    XQ_EQ_I64(provider->childCount(widget), 5); /* 3 页签 + 2 滚动按钮 */
    XQ_EQ_I64(provider->childCount(NULL), 0);
    /* 容器角色 = PageTabList（对标 QAccessibleTabBar 的构造角色，
     * complexwidgets.cpp:174-178；子槽位则是 PageTab）。 */
    XQ_CHECK_PTR(provider->containerRole);
    if (provider->containerRole) {
        XQ_EQ_I64(provider->containerRole(widget),
                  (int)XAccessibleChildRole_PageTabList);
        XQ_EQ_I64(provider->containerRole(NULL), 0);
    }
    button = (XPushButton*)XPushButton_create(NULL, 0);
    XQ_REQUIRE(button != NULL);
    XQ_CHECK(!provider->supports((XWidget*)button)); /* qobject_cast 语义 */
    XClassDelete((XClass*)button);

    /* 页签子槽位：role/name/rect/state/actionable 五面齐全。 */
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK(provider->childInfo(widget, 1, &info));
    XQ_EQ_I64(info.index, 1);
    XQ_EQ_I64((int)info.role, (int)XAccessibleChildRole_PageTab);
    XQ_EQ_STR(info.name ? XString_toUtf8(info.name) : "", "二");
    XQ_CHECK(info.description == NULL); /* 无 tabToolTip ⇒ 无描述 */
    XQ_CHECK(info.help == NULL);        /* 无 tabWhatsThis ⇒ 无帮助 */
    XQ_CHECK(info.actionable);
    XQ_CHECK((info.state & XACCESSIBLE_STATE_SELECTABLE) != 0);
    XQ_CHECK((info.state & XACCESSIBLE_STATE_SELECTED) == 0); /* 当前页 = 0 */
    tabRect = XTabBar_tabRect(bar, 1);
    origin.x = tabRect.x;
    origin.y = tabRect.y;
    origin = XWidget_mapToGlobal(widget, &origin);
    XQ_EQ_I64(info.x, origin.x);
    XQ_EQ_I64(info.y, origin.y);
    XQ_EQ_I64(info.width, tabRect.width);
    XQ_EQ_I64(info.height, tabRect.height);
    tb_a11yFreeInfo(&info);

    /* 名称回落：剥离助记符 &（"&File" ⇒ "File"，"&&" ⇒ "&"）。 */
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK(provider->childInfo(widget, 0, &info));
    XQ_EQ_STR(info.name ? XString_toUtf8(info.name) : "", "File");
    tb_a11yFreeInfo(&info);
    XTabBar_setTabText_2(bar, 0, "&&");
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK(provider->childInfo(widget, 0, &info));
    XQ_EQ_STR(info.name ? XString_toUtf8(info.name) : "", "&");
    tb_a11yFreeInfo(&info);
    XTabBar_setTabText_2(bar, 0, "&File");

    /* 描述/帮助取 tabToolTip/tabWhatsThis（Qt QAccessibleTabButton 同源）。 */
    XTabBar_setTabToolTip_2(bar, 1, "提示");
    XTabBar_setTabWhatsThis_2(bar, 1, "帮助");
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK(provider->childInfo(widget, 1, &info));
    XQ_EQ_STR(info.description ? XString_toUtf8(info.description) : "", "提示");
    XQ_EQ_STR(info.help ? XString_toUtf8(info.help) : "", "帮助");
    tb_a11yFreeInfo(&info);

    /* accessibleTabName 优先于 tabText。 */
    XTabBar_setCurrentIndex(bar, 1);
    XTabBar_setTabText_2(bar, 1, "TT");
    XTabBar_setAccessibleTabName_2(bar, 1, "无障碍");
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK(provider->childInfo(widget, 1, &info));
    XQ_EQ_STR(info.name ? XString_toUtf8(info.name) : "", "无障碍");
    XQ_CHECK((info.state & XACCESSIBLE_STATE_SELECTED) != 0);
    XQ_CHECK((info.state & XACCESSIBLE_STATE_FOCUSED) != 0); /* 当前页 */
    tb_a11yFreeInfo(&info);
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK(provider->childInfo(widget, 0, &info));
    XQ_CHECK((info.state & XACCESSIBLE_STATE_SELECTED) == 0);
    XQ_CHECK((info.state & XACCESSIBLE_STATE_FOCUSED) == 0);
    tb_a11yFreeInfo(&info);

    /* 滚动按钮子槽位：存在但未溢出 ⇒ 不可见/不可按（Qt 的 hide 口径）。 */
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK(provider->childInfo(widget, 3, &info));
    XQ_EQ_I64((int)info.role, (int)XAccessibleChildRole_Button);
    XQ_EQ_STR(info.name ? XString_toUtf8(info.name) : "", "Scroll Left");
    XQ_CHECK(!info.actionable);
    XQ_CHECK((info.state & XACCESSIBLE_STATE_VISIBLE) == 0);
    tb_a11yFreeInfo(&info);
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK(provider->childInfo(widget, 4, &info));
    XQ_EQ_STR(info.name ? XString_toUtf8(info.name) : "", "Scroll Right");
    tb_a11yFreeInfo(&info);
    XQ_CHECK(!provider->childInfo(widget, 5, &info)); /* 越界槽位不存在 */
    XQ_CHECK(!provider->childInfo(widget, -1, &info));
    XQ_CHECK(!provider->childInfo(widget, 0, NULL));
    tb_a11yFreeInfo(&info); /* 失败路径也不留残（防御性：helper 幂等）。 */

    /* press 动作：页签 ⇒ setCurrentIndex（Qt doAction 同义）。 */
    XQ_CHECK(provider->pressChild(widget, 2));
    XQ_EQ_I64(XTabBar_currentIndex(bar), 2);
    XQ_CHECK(!provider->pressChild(widget, 5));
    XQ_CHECK(!provider->pressChild(widget, -1));
    XQ_CHECK(!provider->pressChild(NULL, 0));
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK(provider->childInfo(widget, 2, &info));
    XQ_CHECK((info.state & XACCESSIBLE_STATE_SELECTED) != 0);
    tb_a11yFreeInfo(&info);

    /* 提供者注册幂等 / NULL 拒绝（类型级注册表）。 */
    XQ_CHECK(XPlatformAccessibility_registerChildProvider(provider));
    XQ_CHECK(!XPlatformAccessibility_registerChildProvider(NULL));
    XQ_CHECK(XPlatformAccessibility_childProviderFor(NULL) == NULL);
    XQ_EQ_I64(XPlatformAccessibility_eventChild(NULL), -1);

    /* ---- ② 事件契约：NameChanged/Selection 必须带 per-tab 子槽位 ----
     * [Qt 6.8 isActive 闸 2026-11-29] Qt 的派发分两档（qtabbar.cpp 全文）：
     *   · setAccessibleTabName 的 NameChanged **无闸**（:2840-2842 直调
     *     updateAccessibility；updateAccessibility 里 handler 先行，
     *     qaccessible.cpp:936-939）——未激活也到观察者；
     *   · setCurrentIndex 的 Focus/Selection **有闸**（:1428
     *     `if (QAccessible::isActive())`）——未激活整块跳过。
     * 本用例经桥接旗标两态各锁一遍（对标 QTestAccessibility：装观察者 +
     * 显式激活后抓事件；旗标经 XPlatformAccessibility_setActive 驱动，
     * headless 宿主也确定可复现）。 */
    XTabBar_setCurrentIndex(bar, 0); /* 归位（此时尚未装观察者）。 */
    XMemset(&tb_a11y, 0, sizeof(tb_a11y));
    XPlatformAccessibility_installUpdateHandler(tb_a11yHandler, &tb_a11y);

    /* 桥接：用宿主已有的（平台集成建的），否则自建（收尾自删）。 */
    bridge = XPlatformAccessibility_instance();
    bridgeOwned = false;
    if (!bridge) {
        bridge = XPlatformAccessibility_create();
        bridgeOwned = bridge != NULL;
    }
    XQ_REQUIRE(bridge != NULL);
    bridgeWasActive = XPlatformAccessibility_isActive(bridge);

    /* ---- ②-a 未激活档：NameChanged 照发（无闸）、Focus/Selection 零派发 ---- */
    XPlatformAccessibility_setActive(bridge, false);
    XQ_CHECK(!XPlatformAccessibility_isDispatchActive()); /* 闸确已关闭 */

    XTabBar_setAccessibleTabName_2(bar, 1, "无障碍");
    XQ_EQ_I64(tb_a11y.count, 1);
    XQ_EQ_I64(tb_a11y.lastEvent, (int)XAccessibleEvent_NameChanged);
    XQ_EQ_I64(tb_a11y.lastChild, 1); /* 子槽位 = 事件所属页签 */
    XQ_CHECK(tb_a11y.lastAccessible == (void*)widget->m_accessible);

    /* Qt 该 setter 无同值早退 ⇒ 同值再设仍发一次。 */
    XTabBar_setAccessibleTabName_2(bar, 1, "无障碍");
    XQ_EQ_I64(tb_a11y.count, 2);
    XQ_EQ_I64(tb_a11y.lastChild, 1);

    /* 越界/负索引静默忽略（Qt d->at(index) 判空），不发事件。 */
    XTabBar_setAccessibleTabName_2(bar, 9, "x");
    XTabBar_setAccessibleTabName_2(bar, -1, "x");
    XQ_EQ_I64(tb_a11y.count, 2);

    /* 清除（NULL）同样发事件，名称回落 tabText。 */
    XTabBar_setAccessibleTabName(bar, 1, NULL);
    XQ_EQ_I64(tb_a11y.count, 3);
    XQ_EQ_I64(tb_a11y.lastEvent, (int)XAccessibleEvent_NameChanged);
    XQ_EQ_I64(tb_a11y.lastChild, 1);
    XQ_EQ_STR(XTabBar_accessibleTabName_2(bar, 1), "");
    XMemset(&info, 0, sizeof(info));
    XQ_CHECK(provider->childInfo(widget, 1, &info));
    XQ_EQ_STR(info.name ? XString_toUtf8(info.name) : "", "TT");
    tb_a11yFreeInfo(&info);

    /* 切页在未激活档 ⇒ Focus/Selection 都不派发（qtabbar.cpp:1428 闸）。 */
    XWidget_setFocus(widget);
    XQ_CHECK(XWidget_hasFocus(widget)); /* 前置条件（Qt 也是 hasFocus 才发 Focus） */
    before = tb_a11y.count;
    XTabBar_setCurrentIndex(bar, 2);
    XQ_EQ_I64(tb_a11y.count, before); /* 闸关 ⇒ 零事件 */

    /* ---- ②-b 激活档：恢复 Qt 口径——先 Focus 后 Selection、都带子槽位 ---- */
    XPlatformAccessibility_setActive(bridge, true);
    XQ_CHECK(XPlatformAccessibility_isDispatchActive()); /* 闸确已打开 */
    before = tb_a11y.count;
    XTabBar_setCurrentIndex(bar, 0);
    XQ_EQ_I64(tb_a11y.count, before + 2);
    XQ_EQ_I64(tb_a11y.prevEvent, (int)XAccessibleEvent_Focus);
    XQ_EQ_I64(tb_a11y.lastEvent, (int)XAccessibleEvent_Selection);
    XQ_EQ_I64(tb_a11y.lastChild, 0); /* 子槽位 = 目标页签 */
    /* 同索引早退 ⇒ 零事件（Qt setCurrentIndex 同值 return）。 */
    before = tb_a11y.count;
    XTabBar_setCurrentIndex(bar, 0);
    XQ_EQ_I64(tb_a11y.count, before);

    /* 旗标再关 ⇒ 闸再关（激活态是派发的语义闸，不是一次性装配）。 */
    XPlatformAccessibility_setActive(bridge, false);
    before = tb_a11y.count;
    XTabBar_setCurrentIndex(bar, 1);
    XQ_EQ_I64(tb_a11y.count, before);

    /* 复原宿主原有激活态；卸载观察者后事件不再到达（恢复平台投递）。 */
    XPlatformAccessibility_setActive(bridge, bridgeWasActive);
    XPlatformAccessibility_installUpdateHandler(NULL, NULL);
    before = tb_a11y.count;
    XTabBar_setAccessibleTabName_2(bar, 0, "乙");
    XQ_EQ_I64(tb_a11y.count, before);
    XQ_EQ_STR(XTabBar_accessibleTabName_2(bar, 0), "乙");
    if (bridgeOwned) XClassDelete((XClass*)bridge); /* 自建的收尾自删 */

    XClassDelete((XClass*)bar);
}

/* ==================== ⑫ setCurrentIndex 拖拽闸（Qt 对齐 2026-12-10） ==
 * 对齐依据（Qt 6.8.3 源码，本机源码树）：
 *   · QTabBar::setCurrentIndex 首闸（qtabbar.cpp:1400-1404）：
 *     `if (d->dragInProgress && d->pressedIndex != -1) return;`——用户
 *     拖动换位中程序化切页**整体忽略**：不切换、不发 currentChanged
 *     （Qt 自己的 changeCurrentOnDrag 定时器路径 :2481 同样被挡）；
 *   · removeTab 先收拖拽态（qtabbar.cpp:1014-1015
 *     `if (d->dragInProgress) d->moveTabFinished(d->pressedIndex);`，
 *     moveTabFinished 置 dragInProgress=false / pressedIndex=-1，
 *     :2296-2298）⇒ 删除引发的内部 setCurrentIndex 重选照常生效；
 *   · 本实现 m_dragActive 按下即置位（拖拽起手，兼作 pressed 标记；
 *     Qt 的 dragInProgress 在 move 越过 startDragDistance 才置位，
 *     :2170-2173）⇒ 按下未起拖的窗口本闸比 Qt 严一档（偏差登记见
 *     XTabBar_setCurrentIndex 实现注释）。
 * 旧行为（修复前）：拖拽按住期间 setCurrentIndex 照常切换并发射
 * currentChanged——下面 ② 段前四条断言即可杀死旧行为。
 */
XQ_TEST(XTabBar, setCurrentIndexIgnoredDuringMovableDrag)
{
    XTabBar* bar = XTabBar_create(NULL, 0);
    XRect r0;
    XRect r1;

    XQ_REQUIRE(bar != NULL);
    XWidget_setGeometry((XWidget*)bar, 0, 0, 400, TAB_ALIGN_TAB_H);
    XQ_EQ_I64(XTabBar_addTab_2(bar, "aa"), 0);
    XQ_EQ_I64(XTabBar_addTab_2(bar, "bb"), 1);
    XQ_EQ_I64(XTabBar_addTab_2(bar, "cc"), 2);
    XTabBar_setMovable(bar, true);
    XQ_CHECK(XTabBar_isMovable(bar)); /* 前置：拖拽起手才置 m_dragActive。 */
    r0 = XTabBar_tabRect(bar, 0);
    r1 = XTabBar_tabRect(bar, 1);
    XQ_REQUIRE(!XRect_isNull(&r0));
    XQ_REQUIRE(!XRect_isNull(&r1));
    tb_reset();
    tb_attach(bar);

    /* ① 拖拽起手：按下页签 1（movable ⇒ m_dragActive 置位 + 按下即切页）。 */
    tb_mouseButton((XWidget*)bar, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                   XMouseButton_LeftButton, r1.x + r1.width / 2,
                   r1.y + r1.height / 2);
    XQ_EQ_I64(XTabBar_currentIndex(bar), 1);
    tb_reset(); /* 清掉按下自身发的那次 currentChanged。 */

    /* ② 拖拽中程序化切页：整体忽略——不切换、零信号（qtabbar.cpp:
     *    1403-1404 首闸；修复前此段前四条必红：current 被切走 + 发信号；
     *    末条 movedCount 两态皆 0（无 move 注入），只作换位卫生检查）。 */
    XTabBar_setCurrentIndex(bar, 2);
    XQ_EQ_I64(XTabBar_currentIndex(bar), 1);
    XQ_EQ_I64(tb_currentChanged, 0);
    XQ_EQ_I64(tb_lastCurrent, -2); /* 复位哨兵：确实一次都没发。 */
    XTabBar_setCurrentIndex(bar, 0);
    XQ_EQ_I64(XTabBar_currentIndex(bar), 1);
    XQ_EQ_I64(tb_movedCount, 0); /* 无 move 事件注入 ⇒ 拖拽本身也没换位。 */

    /* ③ 松开鼠标 ⇒ 拖拽态清（release 置 m_dragActive=false）⇒ 恢复放行
     *    （证明拦截来自拖拽态而不是 setter 坏了）。 */
    tb_mouseButton((XWidget*)bar, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                   XMouseButton_LeftButton, r1.x + r1.width / 2,
                   r1.y + r1.height / 2);
    XTabBar_setCurrentIndex(bar, 2);
    XQ_EQ_I64(XTabBar_currentIndex(bar), 2);
    XQ_EQ_I64(tb_currentChanged, 1);
    XQ_EQ_I64(tb_lastCurrent, 2);

    /* ④ removeTab 先收拖拽态（qtabbar.cpp:1014-1015）：拖拽按住期间删
     *    当前页，重选照常生效并发信号；若只加闸不收态，这里 current 会
     *    停在 -1 且零信号（重选经 setCurrentIndex，会被自己的闸拦住）。 */
    tb_mouseButton((XWidget*)bar, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                   XMouseButton_LeftButton, r1.x + r1.width / 2,
                   r1.y + r1.height / 2);
    XQ_EQ_I64(XTabBar_currentIndex(bar), 1); /* 按下切回页签 1（"bb"）。 */
    tb_reset();
    XTabBar_removeTab(bar, 1); /* 删当前页 ⇒ SelectRightTab（缺省）选原 "cc"。 */
    XQ_EQ_I64(XTabBar_count(bar), 2);
    XQ_EQ_I64(XTabBar_currentIndex(bar), 1);
    XQ_EQ_I64(tb_currentChanged, 1); /* 重选发过 currentChanged。 */
    XQ_EQ_I64(tb_lastCurrent, 1);
    XTabBar_setCurrentIndex(bar, 0); /* 拖拽态已收 ⇒ 程序化切页放行。 */
    XQ_EQ_I64(XTabBar_currentIndex(bar), 0);
    XQ_EQ_I64(tb_currentChanged, 2);

    XClassDelete((XClass*)bar);
}

#endif /* XGUI_ON && XWIDGET_ON && XTABBAR_ON */
