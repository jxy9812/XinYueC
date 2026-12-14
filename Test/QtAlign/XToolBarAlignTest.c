/**
 * @file       XToolBarAlignTest.c
 * @brief      XToolBar × Qt 6.8 QToolBar 对齐契约测试。
 * @details    对齐依据：/opt/Qt/6.8.3/gcc_64/include/QtWidgets/qtoolbar.h
 *             与本机 Qt 6.8.3 源码
 *             /home/xinyue/Qt-src/6.8.3/Src/qtbase/src/widgets/widgets/qtoolbar.cpp
 *             （字段缺省见 qtoolbar_p.h:37-39）。本机 Qt 6.8 探针
 *             （QT_QPA_PLATFORM=offscreen，g++ + pkg-config Qt6Widgets）
 *             实测：
 *             - `addWidget(&w)` 返回非空 QAction*，`insertWidget(a,&w)`
 *               同样返回 QAction*（再次登记同一控件得到**另一个**动作，
 *               动作表 +1）；
 *             - `widgetForAction(动作)` 返回登记的控件；
 *             - 默认 movable=true、floatable=true、orientation=Horizontal、
 *               allowedAreas=AllToolBarAreas、isFloating=isWindow()
 *               （无父工具栏为 true）、toolButtonStyle=ToolButtonIconOnly、
 *               iconSize 为宽高可不同的 QSize；
 *             - `isAreaAllowed` 是 `(allowedAreas() & area) == area`，
 *               多位掩码要求全部位命中（qtoolbar.h 内联实现）；且
 *               `setAllowedAreas` 先按 `Qt::ToolBarArea_Mask` 裁剪再比较/
 *               存储/发射（qtoolbar.cpp:618-624）；
 *             - `setIconSize` 对无效 QSize 回退主窗 iconSize →
 *               PM_ToolBarIconSize（qtoolbar.cpp:678-713），并按**入参**
 *               有效性维护 explicitIconSize（:712）；
 *             - `clear()` 只 removeAction，不删除动作对象（qtoolbar.cpp:
 *               743-748；动作仍归 QObject 父/调用方）；
 *             - 缺省 iconSize = 24×24（Qt PM_ToolBarIconSize 缺省，
 *               qcommonstyle.cpp:4797-4802 `ret = dpiScaled(24)`；
 *               P3-29）；setIconSize 逐按钮下发（P3-30）；
 *             - **按钮排布随 iconSize 变化**：图标 16/24/48 时
 *               QToolButton::sizeHint 实测 24x23 / 32x31 / 56x55
 *               （= 图标尺寸 + 8px 留白），QToolBar 的 sizeHint 同步
 *               变化（32x31 / 40x39 / 64x63）⇒ 图标尺寸是**排布**的
 *               驱动量（Qt 6.8 探针，本轮新增取证）；
 *             - **allowedAreas 不在 addToolBar 处生效**：探针实测
 *               `tb.setAllowedAreas(TopToolBarArea); mw.addToolBar(
 *               BottomToolBarArea,&tb)` **成功**，toolBarArea 返回 8
 *               （Bottom）；Qt 的 isAreaAllowed 只在**拖动落点**处被
 *               消费（qmainwindowlayout.cpp:3121-3127）；
 *             - **addToolBar 校验区域参数**：非法 area（0 / 3）告警
 *               "QMainWindow::addToolBar: invalid 'area' argument"
 *               且不登记（toolBarArea 恒 0；qmainwindow.cpp:664-677）；
 *             - **topLevelChanged 不在 addToolBar/removeToolBar 触发**：
 *               探针实测 addToolBar 后 isWindow 由 1 变 0，但
 *               topLevelChanged 未发（Qt 只在浮/停切换的 setWindowState
 *               里发，qtoolbar.cpp:126-142）；removeToolBar 后 isWindow
 *               仍为 0（工具栏仍是主窗子控件）；
 *             - widgetForAction(普通动作) 返回呈现它的 QToolButton
 *               （qtoolbar.cpp:939-941 `if (QToolButton *button = ...)`；
 *               P0-84）；actionGeometry/actionAt 竖排按 y 轴（与
 *               relayout 同源，P0-82/83）；
 *             - **movable 是布局量**（QToolBarLayout::movable() =
 *               tb->isMovable() && 父是 QMainWindow，qtoolbarlayout.cpp:
 *               212-219）：handleExtent = movable() ? PM_ToolBarHandleExtent
 *               : 0（:234-235/415-416），条目主轴起点 = margins +
 *               handleExtent（:495）、sizeHint 主轴含 handleExtent（:302）
 *               ——setMovable 即 `d->layout->invalidate()`（qtoolbar.cpp:
 *               560-561）⇒ 条目起点/sizeHint 同步重算。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XTOOLBAR_ON && XACTION_ON && XTOOLBUTTON_ON

#include "XToolBar.h"
#include "XAction.h"
#include "XWidget.h"
#include "XObject.h"
#include "XString.h"
#include "XGeometry.h"
#include "XVarList.h"
#include "XClass.h"
#include "XStyle.h"
#if XMAINWINDOW_ON
#include "XMainWindow.h"
#endif

/** @brief movableChanged 到达计数。 */
static int g_xtbMovableChanged;

static void xtb_movableSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_xtbMovableChanged;
}

/** @brief allowedAreasChanged 到达计数与最新载荷。 */
static int g_xtbAllowedAreasChanged;
static int g_xtbAllowedAreasValue;

static void xtb_allowedAreasSlot(XObject* receiver, XVarList* args)
{
    int areas = -1;
    (void)receiver;
    if (args) {
        XVarList_args_1(args, int, areasArg);
        areas = areasArg;
    }
    g_xtbAllowedAreasValue = areas;
    ++g_xtbAllowedAreasChanged;
}

/** @brief topLevelChanged 到达计数与最新载荷。 */
static int g_xtbTopLevelChanged;
static bool g_xtbTopLevelValue;

static void xtb_topLevelSlot(XObject* receiver, XVarList* args)
{
    bool top = false;
    (void)receiver;
    if (args) {
        /* XVarList_args_1 自带声明（const type name），故用独立名再赋值。 */
        XVarList_args_1(args, bool, topArg);
        top = topArg;
    }
    g_xtbTopLevelValue = top;
    ++g_xtbTopLevelChanged;
}

/* ==================== ① 默认值 + 停靠区判定 ==================== */

XQ_TEST(XToolBar, defaultsAndAreaRules)
{
    XToolBar* bar = XToolBar_create(NULL, 0);

    XQ_REQUIRE(bar != NULL);

    /* qtoolbar_p.h:37-39 字段缺省。 */
    XQ_CHECK(XToolBar_isMovable(bar));
    XQ_CHECK(XToolBar_isFloatable(bar));
    XQ_EQ_I64(XToolBar_orientation(bar), 1); /* Qt::Horizontal */
    XQ_EQ_I64(XToolBar_allowedAreas(bar),
              (int)XToolBarArea_Left | (int)XToolBarArea_Right |
              (int)XToolBarArea_Top | (int)XToolBarArea_Bottom);
    /* isFloating == isWindow()（qtoolbar.cpp:599-602）：无父构造的工具栏
     * 是顶层窗口 ⇒ 浮动。挂在父控件下的工具栏不浮动。 */
    XQ_CHECK(XWidget_isWindow((XWidget*)bar));
    XQ_CHECK(XToolBar_isFloating(bar));
    {
        XWidget* host = XWidget_create(NULL, 0);
        XToolBar* childBar;
        XQ_REQUIRE(host != NULL);
        childBar = XToolBar_create(host, 0);
        XQ_REQUIRE(childBar != NULL);
        XQ_CHECK(!XWidget_isWindow((XWidget*)childBar));
        XQ_CHECK(!XToolBar_isFloating(childBar));
        XQ_CHECK(!XToolBar_isFloating(NULL));
        XClassDelete((XClass*)childBar);
        XClassDelete((XClass*)host);
    }
    /* 缺省按钮风格 IconOnly（qtoolbar_p.h:39；探针 toolButtonStyle()==0）。 */
    XQ_EQ_I64(XToolBar_toolButtonStyle(bar),
              (int)XToolButtonStyle_IconOnly);
    {
        int w = 0;
        int h = 0;
        XToolBar_iconSize_2(bar, &w, &h);
        /* P3-29：缺省 24×24（Qt PM_ToolBarIconSize，qcommonstyle.cpp:
         * 4797-4802；旧值 16 与 Qt 不符）。 */
        XQ_EQ_I64(w, 24);
        XQ_EQ_I64(h, 24);
        /* NULL 查询与 int 视图同口径（24×24），不是 (0,0)。 */
        w = -1;
        h = -1;
        XToolBar_iconSize_2(NULL, &w, &h);
        XQ_EQ_I64(w, 24);
        XQ_EQ_I64(h, 24);
        XQ_EQ_I64(XToolBar_iconSize(NULL), 24);
    }
    XQ_EQ_I64(XToolBar_actionCount(bar), 0);

    /* isAreaAllowed：(allowedAreas & area) == area（qtoolbar.h 内联）。 */
    XQ_CHECK(XToolBar_isAreaAllowed(bar, XToolBarArea_Top));
    XQ_CHECK(XToolBar_isAreaAllowed(bar, (int)XToolBarArea_Top |
                                            (int)XToolBarArea_Bottom));
    XToolBar_setAllowedAreas(bar, (int)XToolBarArea_Top);
    XQ_CHECK(XToolBar_isAreaAllowed(bar, XToolBarArea_Top));
    XQ_CHECK(!XToolBar_isAreaAllowed(bar, XToolBarArea_Bottom));
    /* 多位掩码只命中一位时**不放行**（旧实现按 !=0 会误判为允许）。 */
    XQ_CHECK(!XToolBar_isAreaAllowed(bar, (int)XToolBarArea_Top |
                                           (int)XToolBarArea_Bottom));
    XQ_CHECK(!XToolBar_isAreaAllowed(NULL, XToolBarArea_Top));

    XClassDelete((XClass*)bar);
}

/* ==================== ② 动作/控件管理与信号时机 ==================== */

XQ_TEST(XToolBar, actionWidgetManagement)
{
    XToolBar* bar = XToolBar_create(NULL, 0);
    XWidget* hosted;
    XAction* widgetAction;
    XAction* widgetAction2;
    XAction* textAction;
    XAction* sep;
    XAction* toggle;

    XQ_REQUIRE(bar != NULL);
    XWidget_resize((XWidget*)bar, 240, 32);

    /* addAction(text)：动作归工具栏所有，计入动作表。 */
    textAction = XToolBar_addAction_2(bar, "打开");
    XQ_REQUIRE(textAction != NULL);
    XQ_EQ_I64(XToolBar_actionCount(bar), 1);
    XQ_CHECK(XToolBar_action(bar, 0) == textAction);
    XQ_CHECK(XToolBar_action(bar, 99) == NULL);
    XQ_EQ_STR(XString_toUtf8((XString*)XAction_text_const(textAction)),
              "打开");

    /* addWidget：返回占位动作（Qt 返回 QWidgetAction*），
       widgetForAction 可反查控件。 */
    hosted = XWidget_create(NULL, 0);
    XQ_REQUIRE(hosted != NULL);
    widgetAction = XToolBar_addWidget(bar, hosted);
    XQ_CHECK_PTR(widgetAction);
    XQ_EQ_I64(XToolBar_actionCount(bar), 2);
    XQ_CHECK(XToolBar_widgetForAction(bar, widgetAction) == hosted);
    /* P0-84：普通动作返回呈现它的 QToolButton（旧实现恒 NULL 与 Qt
     * 相反，qtoolbar.cpp:939-941）。返回借用指针，不释放。 */
    {
        XWidget* plainBtn = XToolBar_widgetForAction(bar, textAction);
        XQ_CHECK_PTR(plainBtn);
        XQ_CHECK(XClassGetVtable((XObject*)plainBtn) ==
                 XToolButton_class_init());
    }
    /* 控件已归工具栏（Qt：The toolbar takes ownership of widget）。 */
    XQ_CHECK(XObject_parent((XObject*)hosted) == (XObject*)bar);
    XQ_CHECK(XToolBar_actionAt(NULL, NULL) == NULL);
    XQ_CHECK(XToolBar_actionGeometry(NULL, NULL).width == 0);

    /* insertWidget(before)：占位动作插到 before 之前并返回该动作。 */
    {
        XWidget* hosted2 = XWidget_create(NULL, 0);
        XQ_REQUIRE(hosted2 != NULL);
        widgetAction2 = XToolBar_insertWidget(bar, textAction, hosted2);
        XQ_CHECK_PTR(widgetAction2);
        XQ_EQ_I64(XToolBar_actionCount(bar), 3);
        XQ_CHECK(XToolBar_action(bar, 0) == widgetAction2);
        XQ_CHECK(XToolBar_widgetForAction(bar, widgetAction2) == hosted2);
        XQ_CHECK(XToolBar_widgetForAction(bar, widgetAction) == hosted);
    }

    /* addSeparator/insertSeparator：分隔动作。 */
    sep = XToolBar_addSeparator(bar);
    XQ_REQUIRE(sep != NULL);
    XQ_CHECK(XAction_isSeparator(sep));
    XQ_EQ_I64(XToolBar_actionCount(bar), 4);
    {
        XAction* insSep = XToolBar_insertSeparator(bar, textAction);
        XQ_CHECK_PTR(insSep);
        XQ_CHECK(XAction_isSeparator(insSep));
        XQ_EQ_I64(XToolBar_actionCount(bar), 5);
    }

    /* removeAction：只摘除，不删除动作（Qt QWidget::removeAction 语义；
       借用动作仍可用，工具栏自建动作也仍以工具栏为 QObject 父存活，
       随工具栏析构回收）。 */
    {
        XAction* external = XAction_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                             NULL, "外部");
        XQ_REQUIRE(external != NULL);
        XToolBar_addAction(bar, external);
        XQ_EQ_I64(XToolBar_actionCount(bar), 6);
        XToolBar_removeAction(bar, external);
        XQ_EQ_I64(XToolBar_actionCount(bar), 5);
        XAction_setText_2(external, "仍可写");
        XQ_EQ_STR(XString_toUtf8((XString*)XAction_text_const(external)),
                  "仍可写");
        XClassDelete((XClass*)external);
    }
    /* 摘除工具栏自建动作：动作表同步收缩，但**动作对象未被删除**
       （gaps 200：Qt 的 clear/removeAction 只移除动作，不 delete）。 */
    XToolBar_removeAction(bar, textAction);
    XQ_EQ_I64(XToolBar_actionCount(bar), 4);
    XQ_EQ_STR(XString_toUtf8((XString*)XAction_text_const(textAction)),
              "打开"); /* 对象仍存活，可继续读取 */

    /* toggleViewAction：可选中动作，触发切换工具栏可见性
       （QToolBarPrivate::_q_toggleView；checked ⟺ 显式显示）。顶层的
       工具栏构造后是"显式隐藏"（Qt 同：顶层控件未 show 前 isHidden），
       故初始 checked=false，触发一次后 show。 */
    toggle = XToolBar_toggleViewAction(bar);
    XQ_REQUIRE(toggle != NULL);
    XQ_CHECK(XToolBar_toggleViewAction(bar) == toggle); /* 缓存同一动作 */
    XQ_CHECK(XAction_isCheckable(toggle));
    XQ_CHECK(!XWidget_isVisible((XWidget*)bar));
    XQ_CHECK(!XAction_isChecked(toggle));
    XAction_trigger(toggle);
    XQ_CHECK(XAction_isChecked(toggle));
    XQ_CHECK(XWidget_isVisible((XWidget*)bar));
    XAction_trigger(toggle);
    XQ_CHECK(!XAction_isChecked(toggle));
    XQ_CHECK(!XWidget_isVisible((XWidget*)bar));

    /* 属性 setter 的同值早退 + 信号时机（qtoolbar.cpp:557-565）。 */
    g_xtbMovableChanged = 0;
    XObject_connect((XObject*)bar,
                      (size_t)XToolBar_movableChanged_signal(NULL, false),
                      (XObject*)bar, xtb_movableSlot,
                      XConnectionType_Direct);
    XToolBar_setMovable(bar, true); /* 同值：不发射 */
    XQ_EQ_I64(g_xtbMovableChanged, 0);
    XToolBar_setMovable(bar, false);
    XQ_EQ_I64(g_xtbMovableChanged, 1);
    XQ_CHECK(!XToolBar_isMovable(bar));
    XToolBar_setMovable(bar, false); /* 同值：不再发射 */
    XQ_EQ_I64(g_xtbMovableChanged, 1);

    XToolBar_setOrientation(bar, 2);
    XQ_EQ_I64(XToolBar_orientation(bar), 2);
    /* iconSize 是 QSize（宽高可不同，gaps 202）；int 版是方形视图。 */
    XToolBar_setIconSize(bar, 24);
    {
        int w = 0;
        int h = 0;
        XToolBar_iconSize_2(bar, &w, &h);
        XQ_EQ_I64(w, 24);
        XQ_EQ_I64(h, 24);
        XQ_EQ_I64(XToolBar_iconSize(bar), 24);
    }
    XToolBar_setIconSize_2(bar, 32, 20);
    {
        int w = 0;
        int h = 0;
        XToolBar_iconSize_2(bar, &w, &h);
        XQ_EQ_I64(w, 32);
        XQ_EQ_I64(h, 20);
        XQ_EQ_I64(XToolBar_iconSize(bar), 32); /* 非方形时 int 视图取宽 */
        /* 任一轴为 0 的 QSize **合法**（QSize::isValid 是 >=0，
         * qsize.h:127-128）：原样采纳、不回退（2026-12-10 订正：旧断言
         * 按「任一轴 <= 0 回退样式度量」锁定，与 Qt 不符）。 */
        XToolBar_setIconSize_2(bar, 0, 18);
        XToolBar_iconSize_2(bar, &w, &h);
        XQ_EQ_I64(w, 0);
        XQ_EQ_I64(h, 18);
        XToolBar_setIconSize_2(bar, 18, 0);
        XToolBar_iconSize_2(bar, &w, &h);
        XQ_EQ_I64(w, 18);
        XQ_EQ_I64(h, 0);
        XToolBar_setIconSize(bar, 0);
        XToolBar_iconSize_2(bar, &w, &h);
        XQ_EQ_I64(w, 0);
        XQ_EQ_I64(h, 0);
        XQ_CHECK(bar->m_explicitIconSize); /* 0×0 也是显式设置 */
        /* 负轴仍按 Qt 无效口径**回退**样式度量（无主窗父级 ⇒
         * PM_ToolBarIconSize）并清 explicit 位（qtoolbar.cpp:681-712）。 */
        XToolBar_setIconSize_2(bar, -1, 18);
        XToolBar_iconSize_2(bar, &w, &h);
        XQ_EQ_I64(w, 24);
        XQ_EQ_I64(h, 24);
        XQ_CHECK(!bar->m_explicitIconSize);
        XToolBar_iconSize_2(bar, NULL, NULL); /* 输出参数可为 NULL */
    }
    XToolBar_setFloatable(bar, false);
    XQ_CHECK(!XToolBar_isFloatable(bar));

    /* P3-29/30：iconSize 逐按钮下发（XAbstractButton_setIconSize）。
     * 此时动作表 [0]=widgetAction2(控件) [1]=insSep(按钮)
     * [2]=widgetAction(控件) [3]=sep(按钮)（textAction 已被摘除）。 */
    {
        XAbstractButton* sepBtn =
            (XAbstractButton*)XToolBar_widgetForAction(
                bar, XToolBar_action(bar, 1));
        XAction* late;
        XAbstractButton* lateBtn;
        XSize isz;
        XQ_REQUIRE(sepBtn != NULL);
        XToolBar_setIconSize(bar, 20);
        isz = XAbstractButton_iconSize(sepBtn);
        XQ_EQ_I64(isz.width, 20);
        XQ_EQ_I64(isz.height, 20);
        /* 追加动作：新建按钮按当前 iconSize 初始化（P3-29②）。 */
        late = XToolBar_addAction_2(bar, "迟来");
        XQ_REQUIRE(late != NULL);
        lateBtn = (XAbstractButton*)XToolBar_widgetForAction(bar, late);
        XQ_REQUIRE(lateBtn != NULL);
        isz = XAbstractButton_iconSize(lateBtn);
        XQ_EQ_I64(isz.width, 20);
        XQ_EQ_I64(isz.height, 20);
        XToolBar_removeAction(bar, late);
    }

    /* P0-82/P0-83：actionGeometry/actionAt 与按钮实几何一致（横竖两向，
     * 与 xtb_relayout 同一模型——旧实现竖排恒按 x 轴累加）。
     * 图标尺寸先归位到缺省 24，使下面的几何期望值可推算：按钮内在
     * 尺寸 = 图标 24 + 两侧留白 8 = 32。 */
    {
        XAction* entry = XToolBar_action(bar, 1);
        XWidget* btn = XToolBar_widgetForAction(bar, entry);
        XRect geo;
        XRect btnGeo;
        XQ_REQUIRE(entry != NULL);
        XQ_REQUIRE(btn != NULL);
        XToolBar_setIconSize(bar, 24);
        /* 横排（240×32：交叉可用高 = 32-6 = 26；条目主轴长度 = 按钮内在
         * 尺寸宽 32（图标 24 + 留白 8），交叉 = min(内在高 32, 26) = 26；
         * 矩形 (x,2,32,26)）。 */
        XWidget_resize((XWidget*)bar, 240, 32);
        XToolBar_setOrientation(bar, 1);
        geo = XToolBar_actionGeometry(bar, entry);
        btnGeo = XWidget_geometry(btn);
        XQ_EQ_I64(geo.x, btnGeo.x);
        XQ_EQ_I64(geo.y, btnGeo.y);
        XQ_EQ_I64(geo.width, btnGeo.width);
        XQ_EQ_I64(geo.height, btnGeo.height);
        {
            XPoint pin;
            XPoint_init(&pin, geo.x + geo.width / 2, 10);
            XQ_CHECK(XToolBar_actionAt(bar, &pin) == entry);
        }
        /* 竖排（40×240：交叉可用宽 = 40-6 = 34；条目主轴长度 = 按钮内在
         * 尺寸高 32（图标 24 + 留白 8），交叉 = min(内在宽 32, 34) = 32；
         * 矩形转置为 (2,y,32,32)）。 */
        XWidget_resize((XWidget*)bar, 40, 240);
        XToolBar_setOrientation(bar, 2);
        geo = XToolBar_actionGeometry(bar, entry);
        btnGeo = XWidget_geometry(btn);
        XQ_EQ_I64(geo.x, btnGeo.x);
        XQ_EQ_I64(geo.y, btnGeo.y);
        XQ_EQ_I64(geo.width, btnGeo.width);
        XQ_EQ_I64(geo.height, btnGeo.height);
        XQ_EQ_I64(geo.x, 2);
        XQ_EQ_I64(geo.width, 32);
        XQ_EQ_I64(geo.height, 32);
        {
            XPoint pin;
            XPoint pGap;
            XPoint_init(&pin, 5, geo.y + 10); /* 竖排命中按 y。 */
            XQ_CHECK(XToolBar_actionAt(bar, &pin) == entry);
            XPoint_init(&pGap, 5, geo.y + geo.height + 2); /* 条目间隙。 */
            XQ_CHECK(XToolBar_actionAt(bar, &pGap) == NULL);
        }
        XToolBar_setOrientation(bar, 1);
    }

    /* clear：动作表清空，但动作对象不删除（qtoolbar.cpp:743-748；
       gaps 200）。这里的动作仍以工具栏为 QObject 父，随工具栏析构。 */
    {
        XAction* kept = XToolBar_addAction_2(bar, "保留");
        XQ_REQUIRE(kept != NULL);
        XToolBar_clear(bar);
        XQ_EQ_I64(XToolBar_actionCount(bar), 0);
        XQ_CHECK(XToolBar_action(bar, 0) == NULL);
        XQ_EQ_STR(XString_toUtf8((XString*)XAction_text_const(kept)),
                  "保留"); /* 动作未被 delete */
    }

    XClassDelete((XClass*)bar);
}

/* ==================== ②b 条目显隐随动作 setVisible（addWidget 契约） ==
 * Qt 文档契约（qtoolbar.cpp:805-806）：widget 条目的显隐要用**返回动作**
 * 的 setVisible 改，QWidget::setVisible「does not work」；布局按
 * QToolBarItem::isEmpty（qtoolbarlayout.cpp:39-42）跳过不可见条目并把
 * 条目控件 hide/show（qtoolbarlayout.cpp:488-491/508-514/540-543），
 * ActionChanged ⇒ invalidate（qtoolbar.cpp:889-891）。 */
XQ_TEST(XToolBar, widgetItemVisibilityCollapsesLayout)
{
    XToolBar* bar = XToolBar_create(NULL, 0);
    XAction* actionA;
    XAction* actionW;
    XAction* actionB;
    XWidget* hosted;
    XWidget* btnA;
    XRect geoW;
    XRect geoB;
    XPoint pin;

    XQ_REQUIRE(bar != NULL);
    XWidget_resize((XWidget*)bar, 240, 40);

    /* 条目：按钮(32) + 附加控件(60) + 按钮(32)；顶层未挂主窗 ⇒ 把手 0，
     * 起点留白 2，条目间距 4 ⇒ 基线 前(2..34) 控件(38..98) 后(102..134)。 */
    actionA = XToolBar_addAction_2(bar, "前");
    XQ_REQUIRE(actionA != NULL);
    hosted = XWidget_create(NULL, 0);
    XQ_REQUIRE(hosted != NULL);
    XWidget_resize(hosted, 60, 24);
    actionW = XToolBar_addWidget(bar, hosted);
    XQ_CHECK_PTR(actionW);
    actionB = XToolBar_addAction_2(bar, "后");
    XQ_REQUIRE(actionB != NULL);

    /* addWidget 契约：登记动作可见 ⇒ 控件随首排布显示（不再带顶层
       构造的 Hidden 位）。 */
    XQ_CHECK(!XWidget_isHidden(hosted));
    geoW = XToolBar_actionGeometry(bar, actionW);
    XQ_EQ_I64(geoW.x, 38);
    geoB = XToolBar_actionGeometry(bar, actionB);
    XQ_EQ_I64(geoB.x, 102);

    /* 隐藏附加控件的动作 ⇒ 条目收拢：控件同步隐藏、后续条目前移、
       空条目几何归零、命中区让给后继条目（2026-12-10 前旧实现：控件
       恒显示、占位恒占宽、setVisible 无任何联动）。 */
    XAction_setVisible(actionW, false);
    XQ_CHECK(XWidget_isHidden(hosted));
    geoW = XToolBar_actionGeometry(bar, actionW);
    XQ_EQ_I64(geoW.width, 0);
    XQ_EQ_I64(geoW.height, 0);
    geoB = XToolBar_actionGeometry(bar, actionB);
    XQ_EQ_I64(geoB.x, 38);
    XPoint_init(&pin, 50, 10);
    XQ_CHECK(XToolBar_actionAt(bar, &pin) == actionB);

    /* 恢复可见 ⇒ 控件复显、几何回基线（动作 setVisible 是唯一开关）。 */
    XAction_setVisible(actionW, true);
    XQ_CHECK(!XWidget_isHidden(hosted));
    geoW = XToolBar_actionGeometry(bar, actionW);
    XQ_EQ_I64(geoW.x, 38);
    geoB = XToolBar_actionGeometry(bar, actionB);
    XQ_EQ_I64(geoB.x, 102);

    /* 普通动作的 setVisible 同样收拢条目（isEmpty 不分条目种类）：
       隐藏「前」⇒ 呈现按钮隐藏、控件与「后」前移。 */
    btnA = XToolBar_widgetForAction(bar, actionA);
    XQ_REQUIRE(btnA != NULL);
    XAction_setVisible(actionA, false);
    XQ_CHECK(XWidget_isHidden(btnA));
    geoW = XToolBar_actionGeometry(bar, actionW);
    XQ_EQ_I64(geoW.x, 2);
    geoB = XToolBar_actionGeometry(bar, actionB);
    XQ_EQ_I64(geoB.x, 66);
    XAction_setVisible(actionA, true);
    XQ_CHECK(!XWidget_isHidden(btnA));
    geoB = XToolBar_actionGeometry(bar, actionB);
    XQ_EQ_I64(geoB.x, 102);

    XClassDelete((XClass*)bar);
}

/* ==================== ③ iconSize 缺省取样式度量 ======================== */

XQ_TEST(XToolBar, defaultIconSizeFromStyleMetric)
{
    XToolBar* bar = XToolBar_create(NULL, 0);
    int w = 0;
    int h = 0;
    int metric;
    XQ_REQUIRE(bar != NULL);

    /* 缺省图标尺寸 = 样式度量 PM_ToolBarIconSize（对标 Qt
     * QToolBarPrivate::init，qtoolbar.cpp:65-66：
     *   `int e = style()->pixelMetric(QStyle::PM_ToolBarIconSize, nullptr, q);
     *    iconSize = QSize(e, e);`）。
     * 框架公共风格缺省 24（qcommonstyle.cpp:4797-4802 `ret = dpiScaled(24)`），
     * 与本机 Qt 6.8 探针 toolBar()->iconSize() == 24x24 同值。 */
    metric = XStyle_pixelMetric_base(XWidget_style((XWidget*)bar),
                                     XStylePM_ToolBarIconSize, NULL);
    if (metric <= 0) metric = 24; /* 样式无该度量 ⇒ 回落 24 */
    XQ_EQ_I64(metric, 24);
    XToolBar_iconSize_2(bar, &w, &h);
    XQ_EQ_I64(w, metric);
    XQ_EQ_I64(h, metric);
    XQ_EQ_I64(XToolBar_iconSize(bar), metric);
    /* 按钮侧的图标尺寸同源（新建按钮按当前尺寸初始化，P3-29）。 */
    {
        XAction* a = XToolBar_addAction_2(bar, "打开");
        XWidget* btn;
        XSize isz;
        XQ_REQUIRE(a != NULL);
        btn = XToolBar_widgetForAction(bar, a);
        XQ_REQUIRE(btn != NULL);
        isz = XAbstractButton_iconSize((XAbstractButton*)btn);
        XQ_EQ_I64(isz.width, metric);
        XQ_EQ_I64(isz.height, metric);
    }

    XClassDelete((XClass*)bar);
}

/* ==================== ④ iconSize 真消费：排布随图标尺寸变化 ============ */

XQ_TEST(XToolBar, iconSizeDrivesLayout)
{
    XToolBar* bar = XToolBar_create(NULL, 0);
    XAction* a;
    XWidget* btn;
    XRect geo;
    XRect btnGeo;
    XSize hint;
    XQ_REQUIRE(bar != NULL);

    a = XToolBar_addAction_2(bar, "打开");
    XQ_REQUIRE(a != NULL);
    btn = XToolBar_widgetForAction(bar, a);
    XQ_REQUIRE(btn != NULL);

    /* 缺省图标 24 ⇒ 按钮内在尺寸 = 24 + 两侧留白 8 = 32（Qt 探针同值：
     * 24px 图标 ⇒ QToolButton::sizeHint 32x31）。 */
    hint = XWidget_sizeHint_base((XWidget*)btn);
    XQ_EQ_I64(hint.width, 32);
    XQ_EQ_I64(hint.height, 32);

    /* 排布取内在尺寸（对标 Qt QToolBarLayout::layoutActions 按 item
     * sizeHint 定行高与条目几何，qtoolbarlayout.cpp:460/463/508，入口
     * setGeometry→layoutActions 见 346/365）：交叉可用高 =
     * 80-6 = 74 ⇒ 按钮盒 32x32。 */
    XWidget_resize((XWidget*)bar, 240, 80);
    geo = XToolBar_actionGeometry(bar, a);
    btnGeo = XWidget_geometry(btn);
    XQ_EQ_I64(geo.width, 32);
    XQ_EQ_I64(geo.height, 32);
    XQ_EQ_I64(btnGeo.width, geo.width);
    XQ_EQ_I64(btnGeo.height, geo.height);

    /* 放大图标 ⇒ 按钮内在尺寸与排布同步放大（iconSize 真消费）。 */
    XToolBar_setIconSize(bar, 48);
    XQ_EQ_I64(XToolBar_iconSize(bar), 48);
    {
        XSize isz = XAbstractButton_iconSize((XAbstractButton*)btn);
        XQ_EQ_I64(isz.width, 48);
        XQ_EQ_I64(isz.height, 48);
    }
    hint = XWidget_sizeHint_base((XWidget*)btn);
    XQ_EQ_I64(hint.width, 56); /* 48 + 留白 8 */
    XQ_EQ_I64(hint.height, 56);
    geo = XToolBar_actionGeometry(bar, a);
    btnGeo = XWidget_geometry(btn);
    XQ_EQ_I64(geo.width, 56);
    XQ_EQ_I64(geo.height, 56);
    XQ_EQ_I64(btnGeo.width, 56);
    XQ_EQ_I64(btnGeo.height, 56);

    /* 工具栏自身的 sizeHint 高度随图标高增长（承载布局据此给足行高，
     * 大图标不被写死行高裁掉）。 */
    {
        XSize th = XWidget_sizeHint_base((XWidget*)bar);
        XQ_EQ_I64(th.height, 48 + 6);
    }

    /* 缩回缺省 ⇒ 排布回落（几何回到 32x32）。 */
    XToolBar_setIconSize(bar, 24);
    geo = XToolBar_actionGeometry(bar, a);
    XQ_EQ_I64(geo.width, 32);
    XQ_EQ_I64(geo.height, 32);
    {
        XSize th = XWidget_sizeHint_base((XWidget*)bar);
        XQ_EQ_I64(th.height, 30); /* max(30, 24+6) */
    }

    XClassDelete((XClass*)bar);
}

/* ==================== ④b allowedAreas 先掩码后比较/存储/发射 ========== */

XQ_TEST(XToolBar, allowedAreasMasked)
{
    XToolBar* bar = XToolBar_create(NULL, 0);
    XQ_REQUIRE(bar != NULL);
    XQ_EQ_I64((int)XToolBarArea_Mask, 0xf);
    XQ_EQ_I64((int)XToolBarArea_AllToolBarAreas, 0xf);

    g_xtbAllowedAreasChanged = 0;
    g_xtbAllowedAreasValue = -1;
    XObject_connect((XObject*)bar,
                    (size_t)XToolBar_allowedAreasChanged_signal(NULL, 0),
                    (XObject*)bar, xtb_allowedAreasSlot,
                    XConnectionType_Direct);

    /* 对标 QToolBar::setAllowedAreas（qtoolbar.cpp:618-624）：
     * `areas &= Qt::ToolBarArea_Mask;` 先裁剪再比较/存储/发射。
     * 传入 Top|0x10 ⇒ 读回与信号载荷都只剩 Top。 */
    XToolBar_setAllowedAreas(bar, (int)XToolBarArea_Top | 0x10);
    XQ_EQ_I64(XToolBar_allowedAreas(bar), (int)XToolBarArea_Top);
    XQ_EQ_I64(g_xtbAllowedAreasChanged, 1);
    XQ_EQ_I64(g_xtbAllowedAreasValue, (int)XToolBarArea_Top);

    /* 同值判定用裁剪后的值：Top|0x20 == 已存的 Top ⇒ 不发信号。 */
    XToolBar_setAllowedAreas(bar, (int)XToolBarArea_Top | 0x20);
    XQ_EQ_I64(g_xtbAllowedAreasChanged, 1);
    XQ_EQ_I64(XToolBar_allowedAreas(bar), (int)XToolBarArea_Top);

    /* 全越界位 ⇒ 裁剪成 0（不是原值 0xF0）。 */
    XToolBar_setAllowedAreas(bar, 0xF0);
    XQ_EQ_I64(XToolBar_allowedAreas(bar), 0);
    XQ_EQ_I64(g_xtbAllowedAreasChanged, 2);
    XQ_EQ_I64(g_xtbAllowedAreasValue, 0);

    /* AllToolBarAreas|越界位 ⇒ 0xf。 */
    XToolBar_setAllowedAreas(bar,
                             (int)XToolBarArea_AllToolBarAreas | 0x100);
    XQ_EQ_I64(XToolBar_allowedAreas(bar), 0xf);
    XQ_EQ_I64(g_xtbAllowedAreasChanged, 3);
    XQ_EQ_I64(g_xtbAllowedAreasValue, 0xf);

    XClassDelete((XClass*)bar);
}

/* ==================== ④c iconSize 无效值回退 + explicitIconSize ======== */

XQ_TEST(XToolBar, iconSizeFallbackAndExplicit)
{
    XToolBar* bar = XToolBar_create(NULL, 0);
    int metric = 24;
    int w = 0;
    int h = 0;
    XQ_REQUIRE(bar != NULL);

    /* 构造取样式度量但不算显式设置（QToolBarPrivate::init +
     * explicitIconSize 缺省 false，qtoolbar.cpp:65-66/712）。 */
    XQ_CHECK(!bar->m_explicitIconSize);
    metric = XStyle_pixelMetric_base(XWidget_style((XWidget*)bar),
                                     XStylePM_ToolBarIconSize, NULL);
    if (metric <= 0) metric = 24;

    /* 无效尺寸回退到样式度量（qtoolbar.cpp:696-699），并清 explicit 位
     * （qtoolbar.cpp:712 按**入参**有效性置位）。 */
    XToolBar_setIconSize_2(bar, -1, -1);
    XToolBar_iconSize_2(bar, &w, &h);
    XQ_EQ_I64(w, metric);
    XQ_EQ_I64(h, metric);
    XQ_CHECK(!bar->m_explicitIconSize);
    /* 0×0 合法（QSize::isValid 是 >=0，qsize.h:127-128）：原样采纳 +
     * explicit 置位（2026-12-10 订正：旧断言按「0 回退样式度量」锁定，
     * 与 Qt 不符——Qt 对 {0,0} 采纳且 explicitIconSize=true）。 */
    XToolBar_setIconSize(bar, 0);
    XToolBar_iconSize_2(bar, &w, &h);
    XQ_EQ_I64(w, 0);
    XQ_EQ_I64(h, 0);
    XQ_CHECK(bar->m_explicitIconSize);

    /* 合法尺寸：读回两轴并置 explicit 位（主窗回填不再覆盖的依据）。 */
    XToolBar_setIconSize_2(bar, 30, 18);
    XToolBar_iconSize_2(bar, &w, &h);
    XQ_EQ_I64(w, 30);
    XQ_EQ_I64(h, 18);
    XQ_CHECK(bar->m_explicitIconSize);

    /* 之后一次无效调用：尺寸回退且显式位被清（Qt 同：
     * `d->explicitIconSize = iconSize.isValid();`）。 */
    XToolBar_setIconSize_2(bar, -3, 18);
    XToolBar_iconSize_2(bar, &w, &h);
    XQ_EQ_I64(w, metric);
    XQ_EQ_I64(h, metric);
    XQ_CHECK(!bar->m_explicitIconSize);

#if XMAINWINDOW_ON
    /* 回退优先取父主窗 iconSize（qtoolbar.cpp:682-694）。 */
    {
        XMainWindow* mw = XMainWindow_create(NULL, 0);
        XToolBar* docked = XToolBar_create(NULL, 0);
        XSize mwIcon;
        XQ_REQUIRE(mw != NULL);
        XQ_REQUIRE(docked != NULL);
        XMainWindow_addToolBar(mw, (int)XDockWidgetArea_Top,
                               (XWidget*)docked);
        XSize_init(&mwIcon, 40, 36);
        XMainWindow_setIconSize_2(mw, mwIcon);
        XToolBar_iconSize_2(docked, &w, &h);
        XQ_EQ_I64(w, 40);
        XQ_EQ_I64(h, 36);
        /* 无效入参（负轴）⇒ 回退主窗值（不是样式度量 24）。 */
        XToolBar_setIconSize_2(docked, -1, -1);
        XToolBar_iconSize_2(docked, &w, &h);
        XQ_EQ_I64(w, 40);
        XQ_EQ_I64(h, 36);
        XQ_CHECK(!docked->m_explicitIconSize);
        /* 0×0 合法 ⇒ 原样采纳（不回退主窗值，2026-12-10 订正：旧断言
         * 按「0 回退主窗」锁定，与 Qt 的 QSize::isValid 不符）。 */
        XToolBar_setIconSize_2(docked, 0, 0);
        XToolBar_iconSize_2(docked, &w, &h);
        XQ_EQ_I64(w, 0);
        XQ_EQ_I64(h, 0);
        XQ_CHECK(docked->m_explicitIconSize);
        XClassDelete((XClass*)mw); /* 工具栏随主窗级联释放 */
    }
#endif /* XMAINWINDOW_ON */

    XClassDelete((XClass*)bar);
}

/* ==================== ⑤ 允许区校验（挂载点拒收） ====================== */

#if XMAINWINDOW_ON
XQ_TEST(XToolBar, mainWindowRejectsDisallowedArea)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XToolBar* bar = XToolBar_create(NULL, 0);
    XQ_REQUIRE(mw != NULL);
    XQ_REQUIRE(bar != NULL);

    /* allowedAreas = Top：挂到 Bottom 被拒收（toolBarArea 保持 0）。
     * **与 Qt 的差异**：Qt 的 isAreaAllowed 只在拖动落点处消费
     * （qmainwindowlayout.cpp:3121-3127），addToolBar 本身不校验
     * （本机 Qt 6.8 探针：allowed=Top 时 addToolBar(Bottom) 成功、
     * toolBarArea 返回 8）；X 无工具栏拖动路径，allowedAreas 改在挂载点
     * 消费，否则该掩码只存位无消费。 */
    XToolBar_setAllowedAreas(bar, (int)XToolBarArea_Top);
    XMainWindow_addToolBar(mw, (int)XDockWidgetArea_Bottom, (XWidget*)bar);
    XQ_EQ_I64(XMainWindow_toolBarArea(mw, (XWidget*)bar), 0);
    XQ_CHECK(XToolBar_isAreaAllowed(bar, (int)XToolBarArea_Top));
    XQ_CHECK(!XToolBar_isAreaAllowed(bar, (int)XToolBarArea_Bottom));

    /* 允许区内 ⇒ 登记成功。 */
    XMainWindow_addToolBar(mw, (int)XDockWidgetArea_Top, (XWidget*)bar);
    XQ_EQ_I64(XMainWindow_toolBarArea(mw, (XWidget*)bar),
              (int)XDockWidgetArea_Top);

    /* 已登记后移动到不允许区同样被拒（区域保持原值）。 */
    XMainWindow_addToolBar(mw, (int)XDockWidgetArea_Left, (XWidget*)bar);
    XQ_EQ_I64(XMainWindow_toolBarArea(mw, (XWidget*)bar),
              (int)XDockWidgetArea_Top);

    /* 非法区域参数被拒（对标 Qt checkToolBarArea，qmainwindow.cpp:
     * 664-677；Qt 探针：非法 area 告警且 toolBarArea 恒 0）。 */
    {
        XWidget* plain = XWidget_create(NULL, 0);
        XQ_REQUIRE(plain != NULL);
        XMainWindow_addToolBar(mw, 0, plain);
        XQ_EQ_I64(XMainWindow_toolBarArea(mw, plain), 0);
        XMainWindow_addToolBar(mw, 3, plain);
        XQ_EQ_I64(XMainWindow_toolBarArea(mw, plain), 0);
        XClassDelete((XClass*)plain);
    }

    XClassDelete((XClass*)mw); /* 工具栏随主窗级联释放 */
}
#endif /* XMAINWINDOW_ON */

/* ==================== ⑥ 停靠状态变化发 topLevelChanged ================ */

#if XMAINWINDOW_ON
XQ_TEST(XToolBar, topLevelChangedOnDockStateChange)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XToolBar* bar = XToolBar_create(NULL, 0);
    XQ_REQUIRE(mw != NULL);
    XQ_REQUIRE(bar != NULL);

    /* 顶层构造的工具栏即浮动（isWindow 口径，qtoolbar.cpp:599-602）。 */
    XQ_CHECK(XToolBar_isFloating(bar));
    XObject_connect((XObject*)bar,
                    (size_t)XToolBar_topLevelChanged_signal(NULL, false),
                    (XObject*)bar, xtb_topLevelSlot,
                    XConnectionType_Direct);
    g_xtbTopLevelChanged = 0;
    g_xtbTopLevelValue = true;

    /* 挂到主窗口 ⇒ 由顶层窗口变子控件 ⇒ 停靠状态变化 ⇒ 发一次
     * topLevelChanged(false)（Qt 在浮/停切换时发同一信号，
     * qtoolbar.cpp:126-142；X 无用户拖动路径，以停靠状态变化为发射点）。 */
    XMainWindow_addToolBar(mw, (int)XDockWidgetArea_Top, (XWidget*)bar);
    XQ_EQ_I64(g_xtbTopLevelChanged, 1);
    XQ_CHECK(!g_xtbTopLevelValue);
    XQ_CHECK(!XToolBar_isFloating(bar));

    /* 同父重复挂载 ⇒ 状态未变 ⇒ 不再发（幂等）。 */
    XMainWindow_addToolBar(mw, (int)XDockWidgetArea_Top, (XWidget*)bar);
    XQ_EQ_I64(g_xtbTopLevelChanged, 1);

    /* 摘下后仍是子控件（Qt 探针：removeToolBar 后 isWindow 仍为 0）
     * ⇒ 停靠状态未变 ⇒ 不发。 */
    XMainWindow_removeToolBar(mw, (XWidget*)bar);
    XQ_EQ_I64(g_xtbTopLevelChanged, 1);
    XQ_CHECK(!XToolBar_isFloating(bar));

    XClassDelete((XClass*)mw); /* 工具栏随主窗级联释放 */
}
#endif /* XMAINWINDOW_ON */

/* ==================== ⑦ 主窗口行高随图标尺寸（端到端） ================ */

#if XMAINWINDOW_ON
XQ_TEST(XToolBar, mainWindowRowHeightFollowsIconSize)
{
    XMainWindow* mw = XMainWindow_create(NULL, 0);
    XToolBar* bar = XToolBar_create(NULL, 0);
    XQ_REQUIRE(mw != NULL);
    XQ_REQUIRE(bar != NULL);
    XMainWindow_addToolBar(mw, (int)XDockWidgetArea_Top, (XWidget*)bar);

    /* 缺省图标 24 ⇒ 工具栏行高 = max(30, 图标高+6) = 30（历史行高）。 */
    XQ_EQ_I64(XWidget_height((XWidget*)bar), 30);
    /* 放大图标 ⇒ 行高随 sizeHint 增长（工具栏订阅 iconSizeChanged 后
     * 主窗口重排；对标 Qt QToolBar::setIconSize 末尾 layout->invalidate，
     * qtoolbar.cpp:706）——大图标不被写死行高裁掉。 */
    XToolBar_setIconSize(bar, 48);
    XQ_EQ_I64(XWidget_height((XWidget*)bar), 48 + 6);
    /* 缩回缺省 ⇒ 行高回落。 */
    XToolBar_setIconSize(bar, 24);
    XQ_EQ_I64(XWidget_height((XWidget*)bar), 30);

    XClassDelete((XClass*)mw); /* 工具栏随主窗级联释放 */
}
#endif /* XMAINWINDOW_ON */

/* ==================== ⑧ movable 是布局量：把手空间收缩与跟随 ============ */

#if XMAINWINDOW_ON
XQ_TEST(XToolBar, handleExtentFollowsMovable)
{
    /* 对标 Qt QToolBarLayout::updateGeomArray/layoutActions：
     *   `const int handleExtent = movable()
     *       ? style->pixelMetric(PM_ToolBarHandleExtent, &opt, tb) : 0;`
     *   （qtoolbarlayout.cpp:234-235/415-416）
     *   条目主轴起点 `margins + handleExtent + a[j].pos`（:495）、
     *   sizeHint `rpick(o, that->hint) += handleExtent`（:302）。
     * movable() 的完整口径 = `tb->isMovable() && 父是 QMainWindow`
     * （qtoolbarlayout.cpp:212-219）——未挂主窗/浮动的工具栏不占把手
     * 空间。setMovable 即 `d->layout->invalidate()`（qtoolbar.cpp:
     * 560-561）⇒ 条目起点与 sizeHint 主轴长度同步重算。 */
    int metric;
    {
        XToolBar* bare = XToolBar_create(NULL, 0);
        XAction* a;
        XRect geo;
        XSize th;
        XQ_REQUIRE(bare != NULL);
        metric = XStyle_pixelMetric_base(XWidget_style((XWidget*)bare),
                                         XStylePM_ToolBarHandleExtent, NULL);
        if (metric <= 0) metric = 8; /* QCommonStyle 缺省 8（
                                        qcommonstyle.cpp:4681-4683）。 */
        /* ① 未挂主窗（Qt movable() 需 QMainWindow 父）⇒ movable=true
         *    也不占把手空间：条目起点 = 留白 2，sizeHint 宽 = 200。 */
        a = XToolBar_addAction_2(bare, "打开");
        XQ_REQUIRE(a != NULL);
        XToolBar_setMovable(bare, false);
        geo = XToolBar_actionGeometry(bare, a);
        XQ_EQ_I64(geo.x, 2);
        th = XWidget_sizeHint_base((XWidget*)bare);
        XQ_EQ_I64(th.width, 200);
        XToolBar_setMovable(bare, true);
        geo = XToolBar_actionGeometry(bare, a);
        XQ_EQ_I64(geo.x, 2);
        th = XWidget_sizeHint_base((XWidget*)bare);
        XQ_EQ_I64(th.width, 200);
        XClassDelete((XClass*)bare);
    }
    {
        /* ② 挂主窗缺省 movable ⇒ 条目起点 = 2 + 把手长度，sizeHint
         *    主轴（宽）= 200 + 把手长度；交叉轴（高）不含把手。 */
        XMainWindow* mw = XMainWindow_create(NULL, 0);
        XToolBar* docked;
        XAction* a;
        XRect geo;
        XSize th;
        XQ_REQUIRE(mw != NULL);
        XWidget_setGeometry((XWidget*)mw, 0, 0, 800, 600);
        docked = (XToolBar*)XMainWindow_addToolBar_3(mw, "tb");
        XQ_REQUIRE(docked != NULL);
        a = XToolBar_addAction_2(docked, "打开");
        XQ_REQUIRE(a != NULL);
        geo = XToolBar_actionGeometry(docked, a);
        XQ_EQ_I64(geo.x, 2 + metric);
        th = XWidget_sizeHint_base((XWidget*)docked);
        XQ_EQ_I64(th.width, 200 + metric);
        XQ_EQ_I64(th.height, 30);
        /* ③ movable=false ⇒ 把手空间收缩（真几何跟随，不是只翻状态位）：
         *    条目整体前移到留白 2，sizeHint 主轴收缩回净内容长。 */
        XToolBar_setMovable(docked, false);
        geo = XToolBar_actionGeometry(docked, a);
        XQ_EQ_I64(geo.x, 2);
        th = XWidget_sizeHint_base((XWidget*)docked);
        XQ_EQ_I64(th.width, 200);
        XQ_EQ_I64(th.height, 30);
        /* ④ 恢复 movable ⇒ 起点与 sizeHint 回到把手后。 */
        XToolBar_setMovable(docked, true);
        geo = XToolBar_actionGeometry(docked, a);
        XQ_EQ_I64(geo.x, 2 + metric);
        th = XWidget_sizeHint_base((XWidget*)docked);
        XQ_EQ_I64(th.width, 200 + metric);
        /* ⑤ actionAt 命中区间同一把尺：把手带内（留白 2 与把手后之间）
         *    不命中任何动作，把手后命中。 */
        {
            XPoint pin;
            XPoint_init(&pin, 2 + metric / 2, 10); /* 把手带内。 */
            XQ_CHECK(XToolBar_actionAt(docked, &pin) == NULL);
            XPoint_init(&pin, 2 + metric + 4, 10); /* 首个动作内。 */
            XQ_CHECK(XToolBar_actionAt(docked, &pin) == a);
        }
        XClassDelete((XClass*)mw); /* 工具栏随主窗级联释放 */
    }
}
#endif /* XMAINWINDOW_ON */

/* ==================== ⑨ 派生主窗宿主（qobject_cast 语义） ============== */

#if XMAINWINDOW_ON
/* 派生主窗：登记照 XClassAlignTest.c 的 XQClassDerived 现成套路——
 * 只加一层类表（XVTABLE_INHERIT_XCLASS(XMainWindow)），不带新状态。
 * 用途：Qt 的 QToolBarLayout::movable() 用
 * `qobject_cast<QMainWindow*>(tb->parentWidget())` 判宿主
 * （qtoolbarlayout.cpp:217-218），**派生主窗命中**；X 侧对齐面是
 * XObject_isA_class（沿父链比对类表指针，XObject.c:1997-2013，
 * XObject.h:287-293 明文对标 qobject_cast）——旧实现按
 * `XClassGetVtable(parent) == XMainWindow_class_init()` 全等判，
 * 派生宿主必漏（把手空间/iconSize 继承/plug 落点三路全断）。 */
XCLASS_DEFINE_BEGING(XTBDerivedMW)
XCLASS_DEFINE_EXTEND_END(XTBDerivedMW, XMainWindow)

typedef struct XTBDerivedMW
{
    XMainWindow m_base;
} XTBDerivedMW;

static XVtable* XTBDerivedMW_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XTBDerivedMW)
    XVTABLE_INHERIT_XCLASS(XMainWindow);
    return XVTABLE_DEFAULT;
}

static XTBDerivedMW* XTBDerivedMW_create(void)
{
    XTBDerivedMW* d = (XTBDerivedMW*)XMemory_malloc(
        sizeof(XTBDerivedMW), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!d) return NULL;
    XMainWindow_init(&d->m_base, NULL, 0);
    XClassGetVtable(d) = XTBDerivedMW_class_init();
    Set_Class_Memory(d, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(d, true);
    return d;
}

/** @brief 派生主窗宿主：把手空间/sizeHint/iconSize 继承与基类主窗同 Qt。 */
XQ_TEST(XToolBar, derivedMainWindowHostMovableAndIconSize)
{
    int metric;
    XTBDerivedMW* dmw = XTBDerivedMW_create();
    XToolBar* docked;
    XAction* a;
    XRect geo;
    XSize th;
    int w = 0;
    int h = 0;
    XQ_REQUIRE(dmw != NULL);
    /* 前置实证：派生类表沿父链命中 XMainWindow（isA 真），但表指针与
     * 基类表**不等**——这正是旧全等判据漏派生宿主的根因。 */
    XQ_CHECK(XObject_isA_class((XObject*)dmw, XMainWindow_class_init()));
    XQ_CHECK(XClassGetVtable((XObject*)dmw) != XMainWindow_class_init());
    XWidget_setGeometry((XWidget*)dmw, 0, 0, 800, 600);
    docked = (XToolBar*)XMainWindow_addToolBar_3((XMainWindow*)dmw, "tb");
    XQ_REQUIRE(docked != NULL);
    a = XToolBar_addAction_2(docked, "打开");
    XQ_REQUIRE(a != NULL);
    metric = XStyle_pixelMetric_base(XWidget_style((XWidget*)docked),
                                     XStylePM_ToolBarHandleExtent, NULL);
    if (metric <= 0) metric = 8; /* QCommonStyle 缺省 8（
                                    qcommonstyle.cpp:4681-4683）。 */

    /* ① 派生宿主 + 缺省 movable ⇒ 把手空间照给（handleExtent>0）：
     *    条目起点 = 2 + 把手长度（qtoolbarlayout.cpp:495）； */
    geo = XToolBar_actionGeometry(docked, a);
    XQ_EQ_I64(geo.x, 2 + metric);
    /* ② sizeHint 主轴含把手空间（qtoolbarlayout.cpp:302），交叉轴不含。 */
    th = XWidget_sizeHint_base((XWidget*)docked);
    XQ_EQ_I64(th.width, 200 + metric);
    XQ_EQ_I64(th.height, 30);
    /* ③ movable=false ⇒ 同一条闸收缩把手空间（真几何跟随）。 */
    XToolBar_setMovable(docked, false);
    geo = XToolBar_actionGeometry(docked, a);
    XQ_EQ_I64(geo.x, 2);
    th = XWidget_sizeHint_base((XWidget*)docked);
    XQ_EQ_I64(th.width, 200);
    XToolBar_setMovable(docked, true);
    geo = XToolBar_actionGeometry(docked, a);
    XQ_EQ_I64(geo.x, 2 + metric);

    /* ④ iconSize 继承（qtoolbar.cpp:682-694 的主窗分支，qobject_cast
     *    同语义）：主窗 iconSize=40x36 下无效（负轴，qsize.h:127-128
     *    `wd>=0 && ht>=0`）setIconSize 回退主窗值，不是样式度量 24。 */
    {
        XSize mwIcon;
        XSize_init(&mwIcon, 40, 36);
        XMainWindow_setIconSize_2((XMainWindow*)dmw, mwIcon);
    }
    XToolBar_setIconSize_2(docked, -1, -1);
    XToolBar_iconSize_2(docked, &w, &h);
    XQ_EQ_I64(w, 40);
    XQ_EQ_I64(h, 36);
    XQ_CHECK(!docked->m_explicitIconSize); /* 无效调用清显式位 */
    /* 0×0 合法 ⇒ 原样采纳、不回退主窗值（派生宿主与基类主窗同 Qt；
     * qtoolbar.cpp:704 `d->explicitIconSize = iconSize.isValid()`。
     * 2026-12-10 订正：旧断言按「0 回退主窗」锁定，与 Qt 的
     * QSize::isValid 不符）。 */
    XToolBar_setIconSize_2(docked, 0, 0);
    XToolBar_iconSize_2(docked, &w, &h);
    XQ_EQ_I64(w, 0);
    XQ_EQ_I64(h, 0);
    XQ_CHECK(docked->m_explicitIconSize); /* 0×0 也是显式设置 */

    XClassDelete((XClass*)dmw); /* 工具栏随主窗级联释放 */
}
#endif /* XMAINWINDOW_ON */

#endif /* XGUI_ON && XWIDGET_ON && XTOOLBAR_ON && XACTION_ON && XTOOLBUTTON_ON */
