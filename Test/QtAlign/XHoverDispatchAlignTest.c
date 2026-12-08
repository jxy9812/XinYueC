/**
 * @file       XHoverDispatchAlignTest.c
 * @brief      悬停事件祖先上溯（框架级）对齐契约测试：指针进入内嵌行编辑
 *             后父控件仍持续收到悬停更新。
 * @details    **B3 批登记的框架级缺口**：X 的悬停合成器只给最深层命中靶
 *             投 ENTER/LEAVE（XWindowSystemInterface_hoverPickTarget），
 *             组合框/微调框/滚动条等祖先在指针进入其内嵌行编辑后收不到
 *             任何带坐标的通知 ⇒ 悬停子控件高亮滞留；B3/B4 只能以「子编辑
 *             框 UnderMouse」作权宜闸。
 *
 *             **Qt 6.8.3 原文取证**（路径相对 `qtbase/src/`）：
 *             - `widgets/kernel/qapplication.cpp:2788-2806`
 *               QApplicationPrivate::processMouseEvent 在 MouseMove 投递
 *               之后，以**同一接收者链**再走一趟：`while (w) {
 *               if (w->testAttribute(Qt::WA_Hover) && popupOk)
 *               notify_helper(w, QHoverEvent(HoverMove, ..., relpos));
 *               if (w->isWindow() || w->testAttribute(Qt::WA_NoMousePropagation))
 *               break; relpos += w->pos(); w = w->parentWidget(); }`
 *               —— 这就是「指针在内嵌行编辑上、组合框仍收到 HoverMove」的
 *               唯一机制（祖先上溯）。
 *             - `widgets/kernel/qapplication.cpp:2034-2120`
 *               dispatchEnterLeave：leave 链自旧靶上行至公共祖先（不含），
 *               enter 链自公共祖先（不含）下行到新靶；**父控件在指针移入
 *               其子控件时不收 LEAVE**（链裁剪到公共祖先），且链上每个
 *               WA_Hover 控件在 LEAVE 之后收 HoverLeave（位置 (-1,-1)）、
 *               在 ENTER 之后收 HoverEnter。
 *             - `widgets/widgets/qcombobox.cpp:3121-3126`、
 *               `widgets/widgets/qabstractspinbox.cpp:763-766`：
 *               QComboBox/QAbstractSpinBox 的 event() 只认 HoverEnter/
 *               HoverLeave/HoverMove → updateHoverControl(he->position())；
 *               **没有任何 UnderMouse 特判**。
 *             - `widgets/kernel/qwidgetwindow.cpp:406-460`
 *               handleEnterLeaveEvent：窗口边界 Enter/Leave 也经
 *               dispatchEnterLeave 走整条控件链（Leave 发给
 *               qt_last_mouse_receiver，而非窗口控件本身）。
 *
 *             **本机 Qt 6.8.0 + offscreen 探针实证**（g++ + pkg-config
 *             Qt6Widgets，fusion 样式）：
 *             - 场景 A（普通 QWidget 父 + QLineEdit 子，二者均无 WA_Hover）：
 *               指针从父空白区移入行编辑 ⇒ `lineEdit: Enter`，**父无
 *               Leave**；移出整条链 ⇒ `lineEdit: Leave`。
 *             - 场景 B（可编辑 QComboBox）：`combo WA_Hover=1`；指针自箭头
 *               块移入内嵌行编辑 ⇒ `comboLineEdit: Enter` + `combo:
 *               HoverMove pos=(40,14)`（组合框局部坐标），**combo 无
 *               Leave**；编辑区内继续移动 ⇒ 组合框持续收 HoverMove；
 *               移回箭头块 ⇒ `comboLineEdit: Leave` + `combo: HoverMove`。
 *
 *             **与任务书验收①的冲突**：任务书写「指针从控件移到其内嵌行
 *             编辑 ⇒ 控件收到 Leave、行编辑收到 Enter」。Qt 6.8 实文与
 *             探针均表明父控件**不收 Leave**（保持 entered，改用 HoverMove
 *             上溯供悬停数据）——按「Qt 6.8 真语义优先」以 Qt 落地，本文件
 *             A 锁即按 Qt 断言「行编辑 Enter、组合框无 Leave、组合框收
 *             HoverMove」。
 *
 *             覆盖：
 *             A. 组合框箭头 → 内嵌行编辑：行编辑 Enter、组合框不收 Leave、
 *                组合框收到带组合框局部坐标的 HoverMove（上溯成立）、
 *                悬停子控件由 Arrow 归 0；无 WA_Hover 的顶层不收 hover。
 *             B. 指针移出整条控件链（窗口边界 LEAVE）：行编辑/组合框/顶层
 *                各收 1 条 LEAVE（链序），组合框收 1 条 HoverLeave，
 *                全部 UnderMouse 清位，无重复 LEAVE。
 *             C. 回到控件：组合框重新 Enter + HoverEnter，悬停子控件重算。
 *             D. 组合框/微调框：内嵌编辑框 UnderMouse=true 时 HoverMove 仍
 *                更新悬停子控件（UnderMouse 权宜闸已撤除的回归锁）。
 * @note       驱动的路径与生产同构：`XWindowSystemInterface_handleMouseEvent_ex`
 *             → 悬停合成器（ENTER/LEAVE 链 + Hover 伴生）→ 桥接窗口
 *             VXWidgetWindow_event → XWidget_dispatchPointerEvent（HoverMove
 *             父链扇出）。顶层用 Frameless 标志避开 CSD 标题条对命中系的
 *             干扰（标题条是子控件、会遮住命中的组合框）。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XCOMBOBOX_ON && XLINEEDIT_ON &&                 \
    XABSTRACTSPINBOX_ON && XSPINBOX_ON && XSTYLE_ON &&                       \
    XWINDOWSYSTEMINTERFACE_ON && XWINDOW_ON && XWINDOWEVENT_ON

#include "XComboBox.h"
#include "XAbstractSpinBox.h"
#include "XSpinBox.h"
#include "XLineEdit.h"
#include "XWidget.h"
#include "XObject.h"
#include "XClass.h"
#include "XEvent.h"
#include "XHoverEvent.h"
#include "XWindowEvent.h"
#include "XWindow.h"
#include "XWindowSystemInterface.h"
#include "XCoreApplication.h"
#include "XStyleOption.h"

#include <string.h>

/* ==================== 事件序列记录（事件过滤器探针） ==================== */

/** @brief 参与记录的被观察控件编号。 */
enum
{
    HD_WIDGET_TOP = 0,   /**< 顶层容器（无 WA_Hover）。 */
    HD_WIDGET_COMBO = 1, /**< 可编辑组合框（WA_Hover）。 */
    HD_WIDGET_EDIT = 2   /**< 组合框内嵌行编辑（无 WA_Hover）。 */
};

/** @brief 一条被记录的指针进出/悬停事件。 */
typedef struct HdLogEntry
{
    int m_widget;    /**< HD_WIDGET_*。 */
    XEventType m_type; /**< ENTER/LEAVE/HOVER_ENTER/HOVER_LEAVE/HOVER_MOVE。 */
    XPoint m_pos;    /**< 事件携带的局部坐标（ENTER/HOVER_* 有值）。 */
} HdLogEntry;

#define HD_LOG_CAP 512
static HdLogEntry s_hdLog[HD_LOG_CAP];
static int s_hdLogCount = 0;

static void hd_resetLog(void)
{
    s_hdLogCount = 0;
}

static void hd_pushLog(int widget, XEventType type, XPoint pos)
{
    if (s_hdLogCount >= HD_LOG_CAP) return;
    s_hdLog[s_hdLogCount].m_widget = widget;
    s_hdLog[s_hdLogCount].m_type = type;
    s_hdLog[s_hdLogCount].m_pos = pos;
    ++s_hdLogCount;
}

/** @brief 指定控件收到的指定类型事件条数。 */
static int hd_count(int widget, XEventType type)
{
    int i;
    int n = 0;
    for (i = 0; i < s_hdLogCount; ++i)
        if (s_hdLog[i].m_widget == widget && s_hdLog[i].m_type == type) ++n;
    return n;
}

/** @brief 指定控件收到的指定类型事件首次出现的记录下标（无则 -1）。 */
static int hd_firstIndex(int widget, XEventType type)
{
    int i;
    for (i = 0; i < s_hdLogCount; ++i)
        if (s_hdLog[i].m_widget == widget && s_hdLog[i].m_type == type)
            return i;
    return -1;
}

/** @brief 取指定控件/类型首次记录的局部坐标。 */
static XPoint hd_firstPos(int widget, XEventType type)
{
    XPoint zero;
    int idx = hd_firstIndex(widget, type);
    XPoint_init(&zero, 0, 0);
    return idx >= 0 ? s_hdLog[idx].m_pos : zero;
}

/* ==================== 记录探针对象 ==================== */

XCLASS_DEFINE_BEGING(XHoverProbe)
XCLASS_DEFINE_EXTEND_END(XHoverProbe, XObject)

/** @brief 只记录「指针进出 + 悬停」五类事件的事件过滤器（不消费）。 */
typedef struct XHoverProbe
{
    XObject m_base; /**< 基类；必须是第一个成员。 */
    int m_widget;   /**< HD_WIDGET_*。 */
} XHoverProbe;

static bool VXHoverProbe_eventFilter(XObject* self, XObject* watched,
                                     XEvent* event)
{
    XHoverProbe* probe = (XHoverProbe*)self;
    XEventType type;
    XPoint pos;
    (void)watched;
    if (!probe || !event) return false;
    type = XEvent_type(event);
    switch (type) {
    case XEVENT_TYPE_ENTER:
    case XEVENT_TYPE_LEAVE:
    case XEVENT_TYPE_HOVER_ENTER:
    case XEVENT_TYPE_HOVER_LEAVE:
    case XEVENT_TYPE_HOVER_MOVE:
        break;
    default:
        return false;
    }
    XPoint_init(&pos, 0, 0);
    if (type == XEVENT_TYPE_ENTER)
        pos = XEnterEvent_position((const XEnterEvent*)event);
    else if (type == XEVENT_TYPE_HOVER_ENTER ||
             type == XEVENT_TYPE_HOVER_LEAVE ||
             type == XEVENT_TYPE_HOVER_MOVE)
        pos = XHoverEvent_position((const XHoverEvent*)event);
    hd_pushLog(probe->m_widget, type, pos);
    return false; /* 不消费：只观察。 */
}

static XVtable* XHoverProbe_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XHoverProbe)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXObject_EventFilter, VXHoverProbe_eventFilter);
    return XVTABLE_DEFAULT;
}

static XHoverProbe* XHoverProbe_create(int widget)
{
    XHoverProbe* probe = (XHoverProbe*)XMemory_malloc(
        sizeof(XHoverProbe), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!probe) return NULL;
    XMemset(probe, 0, sizeof(*probe));
    XObject_init(&probe->m_base);
    XClassSetVtable(probe, XHoverProbe);
    probe->m_widget = widget;
    Set_Class_Memory(probe, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(probe, true);
    return probe;
}

/* ==================== 测试夹具 ==================== */

/** @brief 顶层(Frameless) + 可编辑组合框 + 内嵌行编辑 的控件链。 */
typedef struct HdTree
{
    XWidget* top;       /**< 顶层容器（无 WA_Hover）。 */
    XComboBox* combo;   /**< 可编辑组合框（WA_Hover）。 */
    XLineEdit* edit;    /**< 组合框内嵌行编辑（无 WA_Hover）。 */
    XWindow* window;    /**< 顶层桥接窗口（窗口系统事件注入用）。 */
    XHoverProbe* topProbe;
    XHoverProbe* comboProbe;
    XHoverProbe* editProbe;
} HdTree;

/** @brief 建控件链并装记录探针；失败返回 false。 */
static bool hd_treeBuild(HdTree* tree)
{
    XRect editRect;
    XMemset(tree, 0, sizeof(*tree));
    /* Frameless：无 CSD 标题条子控件，childAt 的命中系不被标题条遮挡
     * （XWindowDecoration_activeFor 对 Frameless 恒 false，
     * XWindowDecoration.c:2042）。 */
    tree->top = XWidget_create(NULL,
                               (XWidgetFlags)XWindowType_FramelessWindowHint);
    if (!tree->top) return false;
    XWidget_setGeometry(tree->top, 0, 0, 400, 220);
    tree->combo = XComboBox_create(tree->top, 0);
    if (!tree->combo) return false;
    XWidget_setGeometry((XWidget*)tree->combo, 20, 20, 180, 28);
    XComboBox_setEditable(tree->combo, true);
    tree->edit = XComboBox_lineEdit(tree->combo);
    if (!tree->edit) return false;
    XWidget_show((XWidget*)tree->combo);
    /* 建桥接窗口（与显示同入口，不置可见位；命中测试不要求可见）。 */
    XWidget_createWinId(tree->top);
    tree->window = XWidget_windowHandle(tree->top);
    if (!tree->window) return false;
    editRect = XWidget_geometry((XWidget*)tree->edit);
    if (editRect.width <= 0 || editRect.height <= 0) return false;
    tree->topProbe = XHoverProbe_create(HD_WIDGET_TOP);
    tree->comboProbe = XHoverProbe_create(HD_WIDGET_COMBO);
    tree->editProbe = XHoverProbe_create(HD_WIDGET_EDIT);
    if (!tree->topProbe || !tree->comboProbe || !tree->editProbe) return false;
    XObject_installEventFilter((XObject*)tree->top, (XObject*)tree->topProbe);
    XObject_installEventFilter((XObject*)tree->combo, (XObject*)tree->comboProbe);
    XObject_installEventFilter((XObject*)tree->edit, (XObject*)tree->editProbe);
    return true;
}

/** @brief 拆夹具（先摘过滤器再删探针与控件链，避免悬垂过滤器）。 */
static void hd_treeDestroy(HdTree* tree)
{
    if (tree->top && tree->topProbe)
        XObject_removeEventFilter((XObject*)tree->top,
                                  (XObject*)tree->topProbe);
    if (tree->combo && tree->comboProbe)
        XObject_removeEventFilter((XObject*)tree->combo,
                                  (XObject*)tree->comboProbe);
    if (tree->edit && tree->editProbe)
        XObject_removeEventFilter((XObject*)tree->edit,
                                  (XObject*)tree->editProbe);
    if (tree->topProbe) XClassDelete((XClass*)tree->topProbe);
    if (tree->comboProbe) XClassDelete((XClass*)tree->comboProbe);
    if (tree->editProbe) XClassDelete((XClass*)tree->editProbe);
    if (tree->top) XClassDelete((XClass*)tree->top);
    XMemset(tree, 0, sizeof(*tree));
}

/** @brief 经窗口系统接口注入一次无按键指针移动（生产同构路径）。 */
static void hd_move(HdTree* tree, int x, int y)
{
    XPoint local;
    XPoint global;
    if (!tree || !tree->window) return;
    XPoint_init(&local, x, y);
    /* 全局坐标用非零偏移：验证 Hover 事件全局/局部坐标不被混用。 */
    XPoint_init(&global, x + 1000, y + 500);
    (void)XWindowSystemInterface_handleMouseEvent_ex(
        tree->window, XEVENT_TYPE_MOUSE_MOVE, XMouseButton_NoButton,
        XMouseButton_NoButton, XKeyboardModifier_NoModifier, local, &global,
        1u);
}

/** @brief 把指针移到组合框箭头块（组合框自身命中，编辑区之外）。 */
static void hd_moveToArrow(HdTree* tree)
{
    XRect r = XWidget_geometry((XWidget*)tree->combo);
    hd_move(tree, r.x + r.width - 8, r.y + r.height / 2);
}

/** @brief 把指针移到内嵌行编辑中心。 */
static void hd_moveToEdit(HdTree* tree)
{
    XRect c = XWidget_geometry((XWidget*)tree->combo);
    XRect e = XWidget_geometry((XWidget*)tree->edit);
    hd_move(tree, c.x + e.x + e.width / 2, c.y + e.y + e.height / 2);
}

/** @brief 复位合成器登记靶 + 记录（用例起始，隔离前序用例的残留状态）。 */
static void hd_reset(HdTree* tree)
{
    (void)tree;
    XWindowSystemInterface_setHoverTarget(NULL);
    hd_resetLog();
}

/* ==================== A：箭头 → 内嵌行编辑（上溯 + 无父 Leave） ======= */

XQ_TEST(XHoverDispatch, innerEditEnterClimbsHoverToAncestor)
{
    HdTree tree;
    XRect comboRect;
    XRect editRect;
    int px;
    int py;
    bool editHover;
    bool topHover;
    XQ_REQUIRE(hd_treeBuild(&tree));
    hd_reset(&tree);
    comboRect = XWidget_geometry((XWidget*)tree.combo);
    editRect = XWidget_geometry((XWidget*)tree.edit);
    /* XLineEdit 自身声明 WA_Hover（XLineEdit.c:2272，QSS :hover 外观的
     * 框架 opt-in；Qt 的普通 QLineEdit 不置位、加样式表后由
     * QStyleSheetStyle 置位，qstylesheetstyle.cpp:2928-2936）。悬停伴生
     * 事件按 WA_Hover 门投递，故行编辑是否收 Hover* 依该属性而定——断言
     * 按属性派生，不锁死某一侧的属性取值。 */
    editHover = XWidget_testAttribute((const XWidget*)tree.edit,
                                      XWidgetAttribute_Hover);
    topHover = XWidget_testAttribute((const XWidget*)tree.top,
                                     XWidgetAttribute_Hover);

    /* A1 指针进入组合框箭头块：组合框 Enter + HoverEnter，悬停点名 Arrow。 */
    hd_moveToArrow(&tree);
    XQ_EQ_I64(hd_count(HD_WIDGET_COMBO, XEVENT_TYPE_ENTER), 1);
    XQ_EQ_I64(hd_count(HD_WIDGET_COMBO, XEVENT_TYPE_HOVER_ENTER), 1);
    XQ_EQ_I64((int)XComboBox_hoverControl(tree.combo),
              (int)XStyleSC_ComboBoxArrow);

    /* A2 移进内嵌行编辑：行编辑 Enter；组合框**不收 LEAVE**（Qt 链裁剪到
     * 公共祖先，qapplication.cpp:2055-2083 / 本机 6.8.0 探针 B3）。 */
    hd_resetLog();
    hd_moveToEdit(&tree);
    XQ_EQ_I64(hd_count(HD_WIDGET_EDIT, XEVENT_TYPE_ENTER), 1);
    XQ_EQ_I64(hd_count(HD_WIDGET_EDIT, XEVENT_TYPE_HOVER_ENTER),
              editHover ? 1 : 0);
    XQ_EQ_I64(hd_count(HD_WIDGET_COMBO, XEVENT_TYPE_LEAVE), 0);
    XQ_EQ_I64(hd_count(HD_WIDGET_TOP, XEVENT_TYPE_LEAVE), 0);
    XQ_CHECK(XWidget_underMouse((const XWidget*)tree.edit));
    XQ_CHECK(XWidget_underMouse((const XWidget*)tree.combo));

    /* A3 悬停上溯（本批核心）：组合框收到 HoverMove，坐标是**组合框局部
     * 系**（指针顶层坐标 − 组合框原点），不是行编辑局部坐标。 */
    XQ_EQ_I64(hd_count(HD_WIDGET_COMBO, XEVENT_TYPE_HOVER_MOVE), 1);
    {
        XPoint p = hd_firstPos(HD_WIDGET_COMBO, XEVENT_TYPE_HOVER_MOVE);
        XQ_EQ_I64((int)p.x, (int)(editRect.x + editRect.width / 2));
        XQ_EQ_I64((int)p.y, (int)(editRect.y + editRect.height / 2));
    }
    /* 无 WA_Hover 的控件不得因上溯而收 hover（顶层/行编辑按属性派生）。 */
    XQ_EQ_I64(hd_count(HD_WIDGET_TOP, XEVENT_TYPE_HOVER_MOVE),
              topHover ? 1 : 0);
    XQ_EQ_I64(hd_count(HD_WIDGET_EDIT, XEVENT_TYPE_HOVER_MOVE),
              editHover ? 1 : 0);
    /* 悬停点名随 HoverMove 重算：指针在编辑区（可编辑分支不画编辑区
     * 悬停）⇒ 归 0，箭头悬停不滞留。 */
    XQ_EQ_I64((int)XComboBox_hoverControl(tree.combo), 0);

    /* A4 行编辑内继续移动：组合框**持续**收到 HoverMove（每拍一条），
     * 这就是「指针进入内嵌编辑区后父控件仍拿到悬停更新」的行为锁。 */
    hd_resetLog();
    px = comboRect.x + editRect.x + editRect.width / 2 + 2;
    py = comboRect.y + editRect.y + editRect.height / 2;
    hd_move(&tree, px, py);
    XQ_EQ_I64(hd_count(HD_WIDGET_COMBO, XEVENT_TYPE_HOVER_MOVE), 1);
    XQ_EQ_I64(hd_count(HD_WIDGET_COMBO, XEVENT_TYPE_ENTER), 0);
    XQ_EQ_I64(hd_count(HD_WIDGET_COMBO, XEVENT_TYPE_LEAVE), 0);

    hd_treeDestroy(&tree);
}

/* ==================== B：移出整条控件链（全部 LEAVE） ================== */

XQ_TEST(XHoverDispatch, windowLeaveDeliversFullChain)
{
    HdTree tree;
    int editLeave;
    int comboLeave;
    int topLeave;
    bool editHover;
    bool topHover;
    XQ_REQUIRE(hd_treeBuild(&tree));
    hd_reset(&tree);
    editHover = XWidget_testAttribute((const XWidget*)tree.edit,
                                      XWidgetAttribute_Hover);
    topHover = XWidget_testAttribute((const XWidget*)tree.top,
                                     XWidgetAttribute_Hover);
    hd_moveToEdit(&tree);
    XQ_REQUIRE(hd_count(HD_WIDGET_EDIT, XEVENT_TYPE_ENTER) == 1);

    hd_resetLog();
    XWindowSystemInterface_handleLeaveEvent(tree.window);

    /* 链序与 Qt 一致：旧靶 → 父链逐级 LEAVE（dispatchEnterLeave 的
     * !sameWindow 分支 qapplication.cpp:2043-2048；窗口边界由
     * QWidgetWindow::handleEnterLeaveEvent 触发，qwidgetwindow.cpp:414-447）。
     * 顶层 LEAVE 由桥接窗口路径投递，链派发 stopAtWindow 去重 ⇒ 各 1 条。 */
    editLeave = hd_count(HD_WIDGET_EDIT, XEVENT_TYPE_LEAVE);
    comboLeave = hd_count(HD_WIDGET_COMBO, XEVENT_TYPE_LEAVE);
    topLeave = hd_count(HD_WIDGET_TOP, XEVENT_TYPE_LEAVE);
    XQ_EQ_I64(editLeave, 1);
    XQ_EQ_I64(comboLeave, 1);
    XQ_EQ_I64(topLeave, 1);
    XQ_CHECK(hd_firstIndex(HD_WIDGET_EDIT, XEVENT_TYPE_LEAVE) <
             hd_firstIndex(HD_WIDGET_COMBO, XEVENT_TYPE_LEAVE));
    XQ_CHECK(hd_firstIndex(HD_WIDGET_COMBO, XEVENT_TYPE_LEAVE) <
             hd_firstIndex(HD_WIDGET_TOP, XEVENT_TYPE_LEAVE));
    /* WA_Hover 控件的 HoverLeave 伴生（qapplication.cpp:2086-2098）：
     * 组合框收 1 条且位置 (-1,-1)；行编辑/顶层按各自 WA_Hover 属性派生。 */
    XQ_EQ_I64(hd_count(HD_WIDGET_COMBO, XEVENT_TYPE_HOVER_LEAVE), 1);
    {
        XPoint p = hd_firstPos(HD_WIDGET_COMBO, XEVENT_TYPE_HOVER_LEAVE);
        XQ_EQ_I64((int)p.x, -1);
        XQ_EQ_I64((int)p.y, -1);
    }
    XQ_EQ_I64(hd_count(HD_WIDGET_EDIT, XEVENT_TYPE_HOVER_LEAVE),
              editHover ? 1 : 0);
    XQ_EQ_I64(hd_count(HD_WIDGET_TOP, XEVENT_TYPE_HOVER_LEAVE),
              topHover ? 1 : 0);
    /* UnderMouse 全链清位。 */
    XQ_CHECK(!XWidget_underMouse((const XWidget*)tree.edit));
    XQ_CHECK(!XWidget_underMouse((const XWidget*)tree.combo));
    XQ_CHECK(!XWidget_underMouse((const XWidget*)tree.top));

    hd_treeDestroy(&tree);
}

/* ==================== C：离开后回到控件（重新 Enter） ================== */

XQ_TEST(XHoverDispatch, reenterAfterWindowLeave)
{
    HdTree tree;
    XQ_REQUIRE(hd_treeBuild(&tree));
    hd_reset(&tree);
    hd_moveToEdit(&tree);
    XQ_REQUIRE(hd_count(HD_WIDGET_EDIT, XEVENT_TYPE_ENTER) == 1);
    XWindowSystemInterface_handleLeaveEvent(tree.window);
    XQ_REQUIRE(!XWidget_underMouse((const XWidget*)tree.combo));

    hd_resetLog();
    hd_moveToArrow(&tree);
    /* 合成器 leave=NULL ⇒ enter 链自窗口（含）向下逐级 ENTER：
     * 组合框重新 Enter + HoverEnter，悬停点名按箭头重算。 */
    XQ_EQ_I64(hd_count(HD_WIDGET_COMBO, XEVENT_TYPE_ENTER), 1);
    XQ_EQ_I64(hd_count(HD_WIDGET_COMBO, XEVENT_TYPE_HOVER_ENTER), 1);
    XQ_EQ_I64((int)XComboBox_hoverControl(tree.combo),
              (int)XStyleSC_ComboBoxArrow);
    XQ_CHECK(XWidget_underMouse((const XWidget*)tree.combo));
    XQ_CHECK(!XWidget_underMouse((const XWidget*)tree.edit));

    hd_treeDestroy(&tree);
}

/* ==================== D：不依赖子编辑框 UnderMouse 的悬停更新 ========== */

XQ_TEST(XHoverDispatch, hoverUpdateIndependentOfChildUnderMouse)
{
    HdTree tree;
    XSpinBox* spin;
    XLineEdit* spinEdit;
    XEnterEvent* enter;
    XHoverEvent* hover;
    XPoint p;
    int comboW;
    int comboH;
    int spinW;
    int spinH;
    XQ_REQUIRE(hd_treeBuild(&tree));
    hd_reset(&tree);
    comboW = XWidget_width((XWidget*)tree.combo);
    comboH = XWidget_height((XWidget*)tree.combo);

    /* D1 组合框：先把内嵌行编辑的 UnderMouse 置真（B3 权宜闸的触发态），
     * 再投带坐标的 HoverMove —— 悬停点名必须照常更新为 Arrow。
     * B3 的旧实现此处会因行编辑 UnderMouse 直接返回 0。 */
    XPoint_init(&p, 6, 6);
    enter = XEnterEvent_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                  XEVENT_TYPE_ENTER, &p, NULL);
    XQ_REQUIRE(enter != NULL);
    XCoreApplication_sendEvent((XObject*)tree.edit, (XEvent*)enter);
    XClassDelete((XEvent*)enter);
    XQ_CHECK(XWidget_underMouse((const XWidget*)tree.edit));
    XPoint_init(&p, comboW - 6, comboH / 2);
    hover = XHoverEvent_create(XEVENT_TYPE_HOVER_MOVE, &p, NULL, &p,
                               (XKeyboardModifiers)0);
    XQ_REQUIRE(hover != NULL);
    XCoreApplication_sendEvent((XObject*)tree.combo, (XEvent*)hover);
    XClassDelete((XEvent*)hover);
    XQ_EQ_I64((int)XComboBox_hoverControl(tree.combo),
              (int)XStyleSC_ComboBoxArrow);
    /* HoverLeave 归零（Qt：HoverLeave 的 (-1,-1) 自然落 SC_None）。 */
    XPoint_init(&p, -1, -1);
    hover = XHoverEvent_create(XEVENT_TYPE_HOVER_LEAVE, &p, NULL, &p,
                               (XKeyboardModifiers)0);
    XQ_REQUIRE(hover != NULL);
    XCoreApplication_sendEvent((XObject*)tree.combo, (XEvent*)hover);
    XClassDelete((XEvent*)hover);
    XQ_EQ_I64((int)XComboBox_hoverControl(tree.combo), 0);

    /* D2 微调框：同一口径 —— 编辑框 UnderMouse 为真时 HoverMove 仍刷新
     * 悬停子控件（编辑区中心 ⇒ EditField 或步进按钮位，必须非 0）。 */
    spin = XSpinBox_create(tree.top, 0);
    XQ_REQUIRE(spin != NULL);
    XWidget_setGeometry((XWidget*)spin, 20, 100, 120, 28);
    XWidget_show((XWidget*)spin);
    spinEdit = XAbstractSpinBox_lineEdit((XAbstractSpinBox*)spin);
    XQ_REQUIRE(spinEdit != NULL);
    spinW = XWidget_width((XWidget*)spin);
    spinH = XWidget_height((XWidget*)spin);
    XQ_CHECK(spinW > 0 && spinH > 0);
    XPoint_init(&p, 6, 6);
    enter = XEnterEvent_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                  XEVENT_TYPE_ENTER, &p, NULL);
    XQ_REQUIRE(enter != NULL);
    XCoreApplication_sendEvent((XObject*)spinEdit, (XEvent*)enter);
    XClassDelete((XEvent*)enter);
    XQ_CHECK(XWidget_underMouse((const XWidget*)spinEdit));
    XPoint_init(&p, spinW / 2, spinH / 2);
    hover = XHoverEvent_create(XEVENT_TYPE_HOVER_MOVE, &p, NULL, &p,
                               (XKeyboardModifiers)0);
    XQ_REQUIRE(hover != NULL);
    XCoreApplication_sendEvent((XObject*)spin, (XEvent*)hover);
    XClassDelete((XEvent*)hover);
    XQ_CHECK(XAbstractSpinBox_hoverControl((XAbstractSpinBox*)spin) != 0);
    /* HoverLeave 归零。 */
    XPoint_init(&p, -1, -1);
    hover = XHoverEvent_create(XEVENT_TYPE_HOVER_LEAVE, &p, NULL, &p,
                               (XKeyboardModifiers)0);
    XQ_REQUIRE(hover != NULL);
    XCoreApplication_sendEvent((XObject*)spin, (XEvent*)hover);
    XClassDelete((XEvent*)hover);
    XQ_EQ_I64((int)XAbstractSpinBox_hoverControl((XAbstractSpinBox*)spin), 0);

    hd_treeDestroy(&tree);
}

#endif /* XGUI_ON && XWIDGET_ON && XCOMBOBOX_ON && XLINEEDIT_ON &&
        * XABSTRACTSPINBOX_ON && XSPINBOX_ON && XSTYLE_ON &&
        * XWINDOWSYSTEMINTERFACE_ON && XWINDOW_ON && XWINDOWEVENT_ON */
