/**
 * @file       XMenuBarAlignTest.c
 * @brief      XMenuBar × Qt 6.8 QMenuBar 对齐契约测试。
 * @details    对齐依据：/opt/Qt/6.8.3/gcc_64/include/QtWidgets/qmenubar.h
 *             与本机 Qt 6.8.3 源码
 *             /home/xinyue/Qt-src/6.8.3/Src/qtbase/src/widgets/widgets/qmenubar.cpp。
 *             关键行为用本机 Qt 6.8 探针（QT_QPA_PLATFORM=offscreen）实测：
 *             - 构造默认 defaultUp=false、isNativeMenuBar=false、动作表空；
 *             - addMenu(title) 后动作表 +1，动作文本 = 菜单标题；
 *             - addMenu(QMenu*) 返回该菜单的代表动作（qmenubar.cpp
 *               addMenu → addAction(menu->menuAction())）；
 *             - 对已在栏内的动作 insertAction 保持"先摘后插"顺序语义；
 *             - sizeHint 高 = minimumSizeHint 高（探针 23/23），
 *               heightForWidth 与宽度无关（探针恒 23）；
 *             - cornerWidget() 默认查 TopRightCorner，未设置返回 NULL。
 *             2026-11-11 台账整改同步（P0-37/P0-81/P3-23~28）：
 *             - clear 只摘表**不 delete**（Qt QWidget::clear 口径）：
 *               addAction 返回的动作在 clear 后仍存活、归调用方；
 *             - 增删动作联动几何失效（updateGeometry）⇒ sizeHint 随增删变化；
 *             - 无平台菜单栏后端 ⇒ setNativeMenuBar 无效果、读恒 false
 *               （qmenubar.cpp:1779-1783），旧「存储位往返」断言作废；
 *             - 角件接管：setCornerWidget 换父 + sizeHint/条目起点让位；
 *             2026-11-20 B17 defaultUp 上翻判定补齐：
 *             - 弹出桥按 Qt 6.8.3 qmenubar.cpp:308/:309/:331-332 逐字
 *               落位：defaultUp=true 无条件上翻（上方放不下钳屏顶）、
 *               defaultUp=false 仅 fitUp && !fitDown 自动上翻；
 *             - 四组合落位本体经自造屏幕（XScreen_register）+ 触发动作
 *               读 XMenu 弹出坐标在无头宿主断言（用例③），旧「落位
 *               本体需窗口平台、锁状态位」口径作废。
 *             2026-11-22 Qt 对齐补四口：
 *             - 角件显隐：显式隐藏的角件保持隐藏、不占条目区宽度，
 *               Show/Hide 事件触发重排（qmenubar.cpp:105-114、1441-1449、
 *               151-158）；
 *             - cornerWidget 非法角告警并返回 NULL（qmenubar.cpp:1750-1767）；
 *             - 普通 addAction/insertAction 动作触发转发栏 triggered
 *               （qmenubar.cpp:1239-1242 + 496-502）；
 *             - Alt 助记键：`&X` 登记为窗口级快捷键、快捷键事件激活
 *               （qmenubar.cpp:167-179、1389-1398、1670-1691）。
 *             2026-11-26 角件落位对齐（本文件用例⑤/⑤-b）：
 *             - setCornerWidget 与 Qt 6.8.3 qmenubar.cpp:1735-1738 逐行对齐：
 *               只 setParent + installEventFilter，**不代调用方 show/raise**
 *               ⇒ 换父后角件保持隐藏，显式 show 后才落位/占位；
 *             - 角件几何按 QMenuBarPrivate::updateGeometries（qmenubar.cpp:
 *               130-158）：hmargin/vmargin = PM_MenuBar{H,V}Margin +
 *               PM_MenuBarPanelWidth，左 x=hmargin / y=(h-sz.h)/2，右
 *               x=w-sz.w-hmargin / y=vmargin，RTL 经 QStyle::visualRect 镜像，
 *               高度取 sizeHint 原高（不裁到栏高）。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XMENUBAR_ON && XMENU_ON && XACTION_ON

#include "XMenuBar.h"
#include "XMenu.h"
#include "XPlatformMenu.h"
#include "XPlatformMenuBar.h"  /* QPA 平台菜单栏后端（继承 + 真同步用例）。 */
#include "XAction.h"
#include "XWidget.h"
#include "XWidget_Protected.h" /* XWidget_setSizeHint（P3-25 让位断言用；
                                  同目录 XGroupBox/Splitter 等用例同款）。 */
#include "XObject.h"
#include "XString.h"
#include "XGeometry.h"
#include "XClass.h"
#include "XScreen.h" /* B17 上翻判定用例自造屏幕（XScreen_register）。 */
#include "XCoreApplication.h" /* 局部刷新用例：投递 mouseMove/leave 事件。 */
#include "XEvent.h"
#include "XShortcut.h" /* Alt 助记键登记回读（XShortcut_match_2）。 */
#include "XVarList.h" /* 栏 triggered 槽解包 XVarList_args_1。 */
#include "XFusionStyle.h" /* 角件几何锁：换 Fusion 验证条距确实取自样式度量
                             （Qt QFusionStyle 的 PM_MenuBar{H,V}Margin/
                             PanelWidth 三项皆 0）。 */

/** @brief 动作文本（借用视图）。 */
static const char* xmb_text(const XAction* action)
{
    return XString_toUtf8((const XString*)XAction_text_const(action));
}

/** @brief 按左上到右下的扫描顺序取栏内第一个命中的动作（用于在只有
 *         actionAt 的公开面上验证条目排列）。 */
static XAction* xmb_firstHit(XMenuBar* bar, int width, int height)
{
    XPoint point;
    int y;
    int x;
    for (y = 1; y < height; y += 3) {
        for (x = 1; x < width; x += 3) {
            XAction* hit;
            XPoint_init(&point, x, y);
            hit = XMenuBar_actionAt(bar, &point);
            if (hit) return hit;
        }
    }
    return NULL;
}

/* ==================== ① 默认值 + 菜单注册 + 几何 ==================== */

XQ_TEST(XMenuBar, defaultsAndMenuRegistration)
{
    XMenuBar* bar = XMenuBar_create(NULL, 0);
    XMenu* menu;
    XAction* action;
    XSize hint;
    XRect geo;
    XPoint inside;
    XPoint outside;

    XQ_REQUIRE(bar != NULL);
    XWidget_resize((XWidget*)bar, 320, 24);

    /* 构造默认值（QMenuBar Q_PROPERTY 缺省）。 */
    XQ_CHECK(!XMenuBar_isDefaultUp(bar));
    XQ_CHECK(!XMenuBar_isNativeMenuBar(bar));
    XQ_EQ_I64(XMenuBar_actionCount(bar), 0);
    XQ_CHECK(XMenuBar_activeAction(bar) == NULL);
    XQ_CHECK(XMenuBar_cornerWidget(bar, XMenuBarCorner_TopRight) == NULL);
    XQ_CHECK(XMenuBar_platformMenuBar(bar) == NULL);

    /* addMenu(title)：`new QMenu(title, this)`——菜单以菜单栏为父（Qt
     * 持有，qmenubar.cpp:738-744）；加入的是 menu->menuAction()，
     * 动作文本 = 菜单标题（gaps 196/194）。 */
    menu = XMenuBar_addMenu_2(bar, "文件");
    XQ_REQUIRE(menu != NULL);
    XQ_CHECK(XObject_parent((XObject*)menu) == (XObject*)bar);
    XQ_EQ_I64(XMenuBar_actionCount(bar), 1);
    XQ_EQ_STR(xmb_text(xmb_firstHit(bar, 320, 24)), "文件");
    {
        XAction* menuAction = XMenu_menuAction(menu);
        XQ_REQUIRE(menuAction != NULL);
        XQ_CHECK(XMenuBar_actionGeometry(bar, menuAction).width > 0);
        /* 标题联动：菜单改标题 → 栏条目文本跟随（menuAction 文本同步）。 */
        XMenu_setTitle_2(menu, "文件2");
        XQ_EQ_STR(xmb_text(menuAction), "文件2");
        XQ_EQ_STR(xmb_text(xmb_firstHit(bar, 320, 24)), "文件2");
        XMenu_setTitle_2(menu, "文件");
    }

    /* addMenu(QMenu*)：外部菜单不转移所有权，返回其 menuAction。 */
    {
        XMenu* external = XMenu_create(); /* 无父：菜单栏不取得所有权 */
        XAction* ret;
        XQ_REQUIRE(external != NULL);
        XMenu_setTitle_2(external, "编辑");
        ret = XMenuBar_addMenu(bar, external);
        XQ_CHECK(ret == XMenu_menuAction(external));
        XQ_CHECK(XObject_parent((XObject*)external) == NULL);
        XQ_EQ_I64(XMenuBar_actionCount(bar), 2);
        /* 菜单先亡：menuAction 随之销毁，destroyed 槽自动从栏内摘除。 */
        XClassDelete((XClass*)external);
        XQ_EQ_I64(XMenuBar_actionCount(bar), 1);
    }

    /* addAction(text)：返回归菜单栏所有的动作，文本/几何/命中一致。 */
    action = XMenuBar_addAction_2(bar, "帮助");
    XQ_REQUIRE(action != NULL);
    XQ_EQ_I64(XMenuBar_actionCount(bar), 2);
    XQ_EQ_STR(xmb_text(action), "帮助");
    geo = XMenuBar_actionGeometry(bar, action);
    XQ_CHECK(geo.width > 0 && geo.height > 0);
    XPoint_init(&inside, geo.x + 1, geo.y + geo.height / 2);
    XQ_CHECK(XMenuBar_actionAt(bar, &inside) == action);
    XPoint_init(&outside, geo.x + geo.width + 500, geo.y);
    XQ_CHECK(XMenuBar_actionAt(bar, &outside) == NULL);

    /* 尺寸链条：sizeHint/最小尺寸正、heightForWidth 与宽度无关
       （Qt 探针：三种宽度都返回同一高度）。 */
    hint = XWidget_sizeHint_base((const XWidget*)bar);
    XQ_CHECK(hint.width > 0 && hint.height > 0);
    XQ_EQ_I64(XMenuBar_heightForWidth(bar, 100),
              XMenuBar_heightForWidth(bar, 1000));
    XQ_CHECK(XWidget_minimumSizeHint_base((const XWidget*)bar).height > 0);
    /* NULL 入口按基类 `*_base` 契约返回无效尺寸 (-1,-1)（原无后缀公开
     * 函数返回 (0,0)，收敛后统一走 XWidget_sizeHint_base 分派）。 */
    XQ_CHECK(XWidget_sizeHint_base(NULL).width == -1);
    XQ_EQ_I64(XMenuBar_actionCount(NULL), 0);
    XQ_CHECK(XMenuBar_actionAt(NULL, NULL) == NULL);
    XQ_CHECK(XMenuBar_actionGeometry(NULL, NULL).width == 0);

    /* P3-23/P3-24：defaultUp 方向状态往返。弹出落位本体（defaultUp 时
       菜单翻到动作矩形上方，qmenubar.cpp:289/:308/:330-332）经
       xmb_bridgeTriggeredSlot 生效——真弹窗需窗口平台，控制台宿主无头
       不弹窗（同 demo 口径），此处锁状态位与 getter。 */
    XMenuBar_setDefaultUp(bar, true);
    XQ_CHECK(XMenuBar_isDefaultUp(bar));
    XMenuBar_setDefaultUp(bar, false);
    XQ_CHECK(!XMenuBar_isDefaultUp(bar));

    /* P0-81：增删动作必须联动几何（sizeHint 随动作增删变化）——此前
       addAction 的 XWidget_updateGeometry 写在 return 之后（不可达），
       其余增删路径则完全没有。 */
    {
        XSize before = XWidget_sizeHint_base((const XWidget*)bar);
        XAction* extra;
        extra = XMenuBar_addAction_2(bar, "扩展");
        XQ_REQUIRE(extra != NULL);
        XQ_CHECK(XWidget_sizeHint_base((const XWidget*)bar).width > before.width);
        XMenuBar_removeAction(bar, extra);
        XQ_EQ_I64(XWidget_sizeHint_base((const XWidget*)bar).width, before.width);
        XClassDelete((XClass*)extra); /* removeAction 后归调用方 */
    }

    /* clear：动作表清空、激活动作复位。[P0-37 对标 QWidget::clear] 只
       摘表、**不 delete**：addAction 返回的动作在 clear 后仍存活、归
       调用方（此前实现直接 XClassDelete 自建动作 ⇒ 调用方指针悬垂）。 */
    XMenuBar_setActiveAction(bar, action);
    XQ_CHECK(XMenuBar_activeAction(bar) == action);
    XMenuBar_clear(bar);
    XQ_EQ_I64(XMenuBar_actionCount(bar), 0);
    XQ_CHECK(XMenuBar_activeAction(bar) == NULL);
    XQ_CHECK(xmb_firstHit(bar, 320, 24) == NULL);
    XAction_setText_2(action, "帮助2"); /* clear 未删除：对象仍可用 */
    XQ_EQ_STR(xmb_text(action), "帮助2");

    XClassDelete((XClass*)action); /* clear 后归调用方，先于菜单栏释放 */
    XClassDelete((XClass*)menu); /* addMenu(title) 的菜单归菜单栏，先删亦可 */
    XClassDelete((XClass*)bar);
}

/* ==================== ② 动作插入/摘除所有权 + 角落控件 ==================== */

XQ_TEST(XMenuBar, insertRemoveOwnershipAndCornerWidget)
{
    XMenuBar* bar = XMenuBar_create(NULL, 0);
    XAction* created;
    XAction* external;
    XWidget* corner;

    XQ_REQUIRE(bar != NULL);
    XWidget_resize((XWidget*)bar, 300, 24);

    /* insertAction 注入的是借用动作：removeAction 后对象仍存活
       （对标 QWidget::removeAction 不释放）。 */
    created = XMenuBar_addAction_2(bar, "内置");
    external = XAction_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, "外部");
    XQ_REQUIRE(created != NULL && external != NULL);
    XQ_EQ_I64(XMenuBar_actionCount(bar), 1);
    XQ_CHECK(XMenuBar_insertAction(bar, created, external) == external);
    XQ_EQ_I64(XMenuBar_actionCount(bar), 2);
    /* 插入在 before 之前：外部动作的条目几何应在内置动作左侧。 */
    {
        XRect geoIn = XMenuBar_actionGeometry(bar, created);
        XRect geoEx = XMenuBar_actionGeometry(bar, external);
        XQ_CHECK(geoEx.x < geoIn.x);
    }

    XMenuBar_removeAction(bar, external);
    XQ_EQ_I64(XMenuBar_actionCount(bar), 1);
    /* 外部动作仍可用（未被菜单栏销毁）。 */
    XAction_setText_2(external, "外部2");
    XQ_EQ_STR(xmb_text(external), "外部2");

    /* 已在栏内的动作再 insert：先摘后插的移动语义（Qt 同）。 */
    XQ_CHECK(XMenuBar_insertAction(bar, NULL, external) == external);
    XQ_EQ_I64(XMenuBar_actionCount(bar), 2);
    /* 摘除不存在的动作是无操作。 */
    XMenuBar_removeAction(bar, NULL);
    XMenuBar_removeAction(bar, external);
    XQ_EQ_I64(XMenuBar_actionCount(bar), 1);

    /* 角落控件：按 Qt::Corner 两角独立存放，清除传 NULL
       （qmenubar.h `setCornerWidget(QWidget*, Qt::Corner = TopRightCorner)`）。 */
    corner = XWidget_create(NULL, 0);
    XQ_REQUIRE(corner != NULL);
    XMenuBar_setCornerWidget(bar, corner, XMenuBarCorner_TopRight);
    XQ_CHECK(XMenuBar_cornerWidget(bar, XMenuBarCorner_TopRight) == corner);
    /* [P3-25 接管] 对标 qmenubar.cpp:1728-1730 `w->setParent(this)`：
       角件换父到菜单栏（此前「借用仅存储」的分歧按台账作废）。
       [角件不代 show 2026-11-26] 对标 qmenubar.cpp:1735-1738：
       setCornerWidget 不 show ⇒ 换父后保持隐藏，显式 show 后才参与让位。 */
    XQ_CHECK(XObject_parent((XObject*)corner) == (XObject*)bar);
    XQ_CHECK(XWidget_isHidden(corner));
    XWidget_show(corner);
    XQ_CHECK(!XWidget_isHidden(corner));
    XQ_CHECK(XMenuBar_cornerWidget(bar, XMenuBarCorner_TopLeft) == NULL);
    XMenuBar_setCornerWidget(bar, corner, XMenuBarCorner_TopLeft);
    XQ_CHECK(XMenuBar_cornerWidget(bar, XMenuBarCorner_TopLeft) == corner);
    /* Qt 6.8 的 setCornerWidget 只写目标角槽（qmenubar.cpp:1716-1741），
     * 不把控件从另一个角槽摘除：本机通配探针实测把同一控件依次设到
     * TopRight、TopLeft 后，cornerWidget(TopRight) 仍返回该控件（两槽
     * 同时持有）。旧断言按「搬移」写，与 Qt 不符。 */
    XQ_CHECK(XMenuBar_cornerWidget(bar, XMenuBarCorner_TopRight) == corner);
    XMenuBar_setCornerWidget(bar, NULL, XMenuBarCorner_TopLeft);
    XQ_CHECK(XMenuBar_cornerWidget(bar, XMenuBarCorner_TopLeft) == NULL);
    /* 清左槽不影响右槽（Qt 同：两角各自独立）。 */
    XQ_CHECK(XMenuBar_cornerWidget(bar, XMenuBarCorner_TopRight) == corner);
    XMenuBar_setCornerWidget(bar, NULL, XMenuBarCorner_TopRight);
    XQ_CHECK(XMenuBar_cornerWidget(bar, XMenuBarCorner_TopRight) == NULL);

    /* [P3-25 让位] 角件宽度计入 sizeHint、条目区起点左移同宽
       （对标 QMenuBarPrivate::calculateRects 的角件占位）。 */
    {
        XSize hintBefore = XWidget_sizeHint_base((const XWidget*)bar);
        XRect geoBefore = XMenuBar_actionGeometry(bar, created);
        XSize cornerHint;
        XRect geoAfter;
        XSize_init(&cornerHint, 50, 20);
        XWidget_setSizeHint(corner, &cornerHint);
        XMenuBar_setCornerWidget(bar, corner, XMenuBarCorner_TopLeft);
        XQ_EQ_I64(XWidget_sizeHint_base((const XWidget*)bar).width, hintBefore.width + 50);
        geoAfter = XMenuBar_actionGeometry(bar, created);
        XQ_EQ_I64(geoAfter.x, geoBefore.x + 50);
        /* 右角件同样计入提示宽度（两槽同时持有同一控件时叠加）。 */
        XMenuBar_setCornerWidget(bar, corner, XMenuBarCorner_TopRight);
        XQ_EQ_I64(XWidget_sizeHint_base((const XWidget*)bar).width, hintBefore.width + 100);
        XMenuBar_setCornerWidget(bar, NULL, XMenuBarCorner_TopLeft);
        XMenuBar_setCornerWidget(bar, NULL, XMenuBarCorner_TopRight);
        XQ_EQ_I64(XWidget_sizeHint_base((const XWidget*)bar).width, hintBefore.width);
    }

    /* defaultUp 往返（P3-23/24：方向经弹出桥真实生效，落位本体需窗口
       平台，控制台宿主无头不弹窗，状态位与 getter 在此锁定）。 */
    XMenuBar_setDefaultUp(bar, true);
    XQ_CHECK(XMenuBar_isDefaultUp(bar));
    XMenuBar_setDefaultUp(bar, false);
    XQ_CHECK(!XMenuBar_isDefaultUp(bar));
    /* [P3-27/P3-28 对标 Qt 无平台后端口径] qmenubar.cpp:1779-1783：
       「On other platforms, setting this attribute has no effect, and
       reading this attribute will always return false」——本库无平台菜单
       栏后端（platformMenuBar 恒 NULL），set 无效果、读恒 false；旧断言
       锁「存储位往返」锁的是反 Qt 行为，按台账同步作废。 */
    XMenuBar_setNativeMenuBar(bar, true);
    XQ_CHECK(!XMenuBar_isNativeMenuBar(bar));
    XQ_CHECK(XMenuBar_platformMenuBar(bar) == NULL);
    XMenuBar_setNativeMenuBar(bar, false);
    XQ_CHECK(!XMenuBar_isNativeMenuBar(bar));

    XClassDelete((XClass*)corner);
    XClassDelete((XClass*)external);
    XClassDelete((XClass*)bar);
}

/* ==================== ③ defaultUp × 屏幕空间 四组合弹出方向（B17） ======== */

/**
 * 弹出方向矩阵（本机 Qt 6.8.0 offscreen 探针实测 + Qt 6.8.3 原文逐字
 * 对齐，qmenubar.cpp:298/:307/:308/:309/:331-332）：
 *   :298  popup_size = activeMenu->sizeHint()
 *   :307  pos.y 先钳 screenRect.y()
 *   fitUp    = pos.y - popupH >= screenTop      （:308）
 *   fitDown  = pos.y + popupH <= screenBottom   （:309）
 *   if (!defaultPopDown || (fitUp && !fitDown)) （:331，defaultPopDown=
 *       !defaultUp，:871）→ pos.y = max(screenTop, actionTop - popupH)
 * 探针矩阵（QT_QPA_PLATFORM=offscreen，屏 800×800，menuH=500）：
 *   A 贴屏顶 up=false fitDown=true  → DOWN y=actionBot+1（25=24+1）
 *   A 贴屏顶 up=true  fitUp=false   → 上翻钳屏顶（y=2，菜单盖住菜单栏）
 *   M 屏中间 up=false fitDown=true  → DOWN y=145=144+1
 *   M 屏中间 up=true                → 上翻钳屏顶（y=2）
 *   B 贴屏底 up=false fitUp&&!fitDown → UP y=actionTop-H 精确（279=779-500；
 *                                       同位置 QMenu 内部钳制只给 300=
 *                                       bottom-H+1，两层可分）
 *   B 贴屏底 up=true                → UP y=actionTop-H（279）
 * 探针像素口径：Qt 公开 QMenuBar::actionGeometry 即 d->actionRect
 * （qmenubar.cpp:1522-1526），与 popupAction 内部 actionRect(:288)
 * 同源同函数；像素值为撰写者环境实测，他环境按公开 API 复测构造差
 * ±2px，四组合**方向**矩阵两环境全部吻合。
 * 贴屏顶钳制位 y=2（撰写者环境：直调 QMenu::popup(QPoint(8,0)) 得
 * (8,2)、popup(0,0) 得 (2,2)、非贴边 popup(100,100) 得 (100,100)
 * 精确——稳定复现）与他环境复测 y=0 属 offscreen 环境级分歧，属
 * Qt 6.8.0 内层 QMenu popup 钳制（非 menubar 层判定，:332 给出
 * qMax(screenRect.y(), ...) 后内层仍可再调），XGui 由 XMenu_popup
 * 屏幕钳制层承担，**不进本用例断言**（A2 格按 :332 公式直接断
 * y=0）。本框架下翻缺省落位 y=动作矩形底边（Qt 为
 * bottomLeft+(0,1) 隔 1px 的视觉细节，维持既有口径，XMenuAlignTest
 * popup_2 直落位同口径）。
 */
XQ_TEST(XMenuBar, defaultUpPopupPlacementMatrix)
{
    const int screenH = 600;
    XScreen* screen;
    XWidget* win;
    XMenuBar* bar;
    XMenu* menu;
    XAction* menuAction;
    XRect actionGeo;
    XRect geo;
    XSize menuHint;
    int winH;
    int menuH;
    int actionTopY; /* 动作矩形顶边的全局 Y（Qt actionRect.top() 的全局位） */
    int actionBotY; /* 动作矩形底边的全局 Y（下翻缺省落位） */
    int winY;
    int i;

    /* 自造屏幕（QtAlign 宿主无窗口平台，屏幕注册表为空；对标平台层
       「screenAdded 只登记借用」的所有权语义：screen 由本用例创建/
       注销/删除成对）。setGeometry 未显式设置可用区时自动跟随
       （XScreen.c:545），geometry==availableGeometry（Qt offscreen
       探针 screen available==geometry 同口径）。 */
    screen = XScreen_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    XQ_REQUIRE(screen != NULL);
    XRect_init(&geo, 0, 0, 800, screenH);
    XScreen_setGeometry(screen, &geo);
    XQ_REQUIRE(XScreen_register(screen));

    /* 菜单栏窗口 + 外部菜单：addMenu(XMenu*) 与 addMenu(title) 走同一
       弹出桥（XMenuBar.c XMenuBar_addMenu 内 xmb_bridgeCreate）；外部
       菜单无父归调用方，popup 口径与 XMenuAlignTest 无父菜单同款。 */
    win = XWidget_create(NULL, 0);
    XQ_REQUIRE(win != NULL);
    bar = XMenuBar_create(win, 0);
    XQ_REQUIRE(bar != NULL);
    XWidget_resize((XWidget*)bar, 320, 24);
    winH = XWidget_sizeHint_base((const XWidget*)bar).height;
    XWidget_resize(win, 320, winH);
    menu = XMenu_create();
    XQ_REQUIRE(menu != NULL);
    for (i = 0; i < 8; ++i)
        XMenu_addAction_2(menu, "菜单项");
    menuAction = XMenuBar_addMenu(bar, menu);
    XQ_REQUIRE(menuAction != NULL);
    menuHint = XWidget_sizeHint_base((const XWidget*)menu);
    menuH = menuHint.height > 0 ? (int)menuHint.height : 0;
    XQ_REQUIRE(menuH > 0);
    actionGeo = XMenuBar_actionGeometry(bar, menuAction);
    XQ_REQUIRE(actionGeo.height > 0);

    /* 桥全局坐标 = 窗口矩形 + 栏内矩形 + 动作矩形（xmb_bridgeTriggeredSlot
       的 m_windowRect 累加；win 无布局、bar 恒在窗口 (0,0)）。 */
    actionTopY = actionGeo.y;
    actionBotY = actionGeo.y + actionGeo.height;

    /* ---- A1：贴屏顶 + defaultUp=false + fitDown → 下方落位 ---- */
    /* 构造闸：上方放不下（!fitUp）、下方放得下（fitDown）。 */
    XWidget_move(win, 0, 0);
    XQ_REQUIRE(actionTopY - menuH < 0);
    XQ_REQUIRE(actionBotY + menuH <= screenH - 1);
    XMenuBar_setDefaultUp(bar, false);
    XAction_trigger(menuAction);
    geo = XWidget_geometry((XWidget*)menu);
    XQ_EQ_I64(geo.y, actionBotY); /* Qt: pos.y=bottom(+1)；XGui 口径=底边 */
    XWidget_hide((XWidget*)menu);

    /* ---- A2：贴屏顶 + defaultUp=true → 无条件上翻，y 钳屏顶 ---- */
    /* Qt :331 !defaultPopDown 分支不查 fitUp：上方放不下也翻，
       y=max(screenTop, actionTop-menuH)=0——菜单盖住菜单栏（探针
       A/M up=1 实测 OVERLAP）。旧口径「上方放不下保持下方落位」
       即本格打红的行为差异。 */
    XMenuBar_setDefaultUp(bar, true);
    XAction_trigger(menuAction);
    geo = XWidget_geometry((XWidget*)menu);
    XQ_EQ_I64(geo.y, 0); /* max(screenRect.y, actionTopY - menuH) */
    XWidget_hide((XWidget*)menu);

    /* ---- B1：贴屏底 + defaultUp=false → fitUp && !fitDown 自动上翻 ---- */
    /* 构造闸：上方放得下（fitUp）、下方放不下（!fitDown）。 */
    winY = screenH - winH;
    XWidget_move(win, 0, winY);
    actionTopY = winY + actionGeo.y;
    actionBotY = actionTopY + actionGeo.height;
    XQ_REQUIRE(actionTopY - menuH >= 0);
    XQ_REQUIRE(actionBotY + menuH > screenH - 1);
    XMenuBar_setDefaultUp(bar, false);
    XAction_trigger(menuAction);
    geo = XWidget_geometry((XWidget*)menu);
    /* Qt :331 fitUp && !fitDown 分支 → 上翻 y=actionTop-popupH
       （探针 B up=0 实测 279=779-500 精确；QMenu 内部钳制口径为
       bottom-H+1=300，可分两层）。 */
    XQ_EQ_I64(geo.y, actionTopY - menuH);
    XWidget_hide((XWidget*)menu);

    /* ---- B2：贴屏底 + defaultUp=true → 同一上翻公式 ---- */
    XMenuBar_setDefaultUp(bar, true);
    XAction_trigger(menuAction);
    geo = XWidget_geometry((XWidget*)menu);
    XQ_EQ_I64(geo.y, actionTopY - menuH);
    XWidget_hide((XWidget*)menu);

    /* 收尾：外部菜单/动作归调用方（menuAction 随菜单亡，destroyed 槽
       自动从栏内摘除——XMenuBarAlignTest 用例①同款）；屏幕注销+删除
       成对（deinit 自动退表，显式 unregister 表达平台层拆装意图）。 */
    XScreen_unregister(screen);
    XClassDelete((XClass*)screen);
    XClassDelete((XClass*)menu);
    XClassDelete((XClass*)bar);
    XClassDelete((XClass*)win);
}

/* ============ ④ 悬停高亮局部刷新：只标脏旧/新 actionRect（2026-11-22） ============ */

/**
 * 对齐依据（Qt 6.8.3 qmenubar.cpp:360-372）：
 *   QMenuBarPrivate::setCurrentAction 先对旧 currentAction 调
 *   `q->update(actionRect(currentAction))`（:367-368），写 currentAction
 *   后再对新 action `q->update(actionRect(action))`（:376）——菜单栏
 *   悬停换条目只重绘**两条**，不整条 update。
 *
 * 脏区断言口径同 XMenuAlignTest.activeActionPartialRepaint：无父窗口的
 * 控件脏区直接落在自身 m_dirty（控件局部坐标）；隐藏控件的 update 是
 * 空操作（Qt qwidget.cpp:11303 同闸）⇒ 先 show 再断言。
 * 结构面（addAction 增条目）必须仍整块 update，末尾反向锁定。
 */
XQ_TEST(XMenuBar, activeActionPartialRepaint)
{
    XMenuBar* bar = XMenuBar_create(NULL, 0);
    XWidget* widget;
    XAction* a1;
    XAction* a2;
    XAction* a3;
    XRect r1;
    XRect r2;
    XRect r3;
    XPoint pos;
    XMouseEvent move;
    XEvent leave;

    XQ_REQUIRE(bar != NULL);
    XWidget_resize((XWidget*)bar, 320, 24);
    a1 = XMenuBar_addAction_2(bar, "文件");
    a2 = XMenuBar_addAction_2(bar, "编辑");
    a3 = XMenuBar_addAction_2(bar, "帮助");
    XQ_REQUIRE(a1 != NULL && a2 != NULL && a3 != NULL);
    r1 = XMenuBar_actionGeometry(bar, a1);
    r2 = XMenuBar_actionGeometry(bar, a2);
    r3 = XMenuBar_actionGeometry(bar, a3);
    XQ_REQUIRE(r1.width > 0 && r2.width > 0 && r3.width > 0);
    widget = (XWidget*)bar;
    XWidget_show(widget);

    /* 空 → a2：只 a2 进脏区。 */
    XRegion_clear(&widget->m_dirty);
    XMenuBar_setActiveAction(bar, a2);
    XQ_CHECK_MSG(XRegion_contains(&widget->m_dirty, r2.x + 1, r2.y + 1),
                 "新高亮条目 a2 必须标脏");
    XQ_CHECK_MSG(!XRegion_contains(&widget->m_dirty, r1.x + 1, r1.y + 1),
                 "未变化条目 a1 不得标脏（整条 update 回归）");
    XQ_CHECK_MSG(!XRegion_contains(&widget->m_dirty, r3.x + 1, r3.y + 1),
                 "未变化条目 a3 不得标脏（整条 update 回归）");
#if XSTYLE_ON
    /* 样式接管路径的 CE_MenuBarItem 选项矩形按 `x - 8` 起
       （VX_menuBar_paintEvent 的 mr），比 actionRect 左移 8px：
       绘制矩形左缘必须在脏区内，否则高亮左缘一条漏刷。 */
    if (XWidget_style((const XWidget*)bar) != NULL) {
        XQ_CHECK_MSG(
            XRegion_contains(&widget->m_dirty, r2.x - 8, r2.y + 1),
            "样式路径条目绘制矩形左缘（actionRect.x-8）必须标脏");
    }
#endif

    /* a2 → a3：旧 + 新两条（qmenubar.cpp:367-368/:376）。 */
    XRegion_clear(&widget->m_dirty);
    XMenuBar_setActiveAction(bar, a3);
    XQ_CHECK_MSG(XRegion_contains(&widget->m_dirty, r2.x + 1, r2.y + 1),
                 "旧高亮条目 a2 必须标脏");
    XQ_CHECK_MSG(XRegion_contains(&widget->m_dirty, r3.x + 1, r3.y + 1),
                 "新高亮条目 a3 必须标脏");
    XQ_CHECK_MSG(!XRegion_contains(&widget->m_dirty, r1.x + 1, r1.y + 1),
                 "未变化条目 a1 不得标脏");

    /* → NULL：只旧行。 */
    XRegion_clear(&widget->m_dirty);
    XMenuBar_setActiveAction(bar, NULL);
    XQ_CHECK_MSG(XRegion_contains(&widget->m_dirty, r3.x + 1, r3.y + 1),
                 "清除高亮时旧条目 a3 必须标脏");
    XQ_CHECK_MSG(!XRegion_contains(&widget->m_dirty, r1.x + 1, r1.y + 1),
                 "清空高亮不得波及 a1");
    XQ_CHECK_MSG(!XRegion_contains(&widget->m_dirty, r2.x + 1, r2.y + 1),
                 "清空高亮不得波及 a2");

    /* 同值早退：零标脏。 */
    XRegion_clear(&widget->m_dirty);
    XMenuBar_setActiveAction(bar, NULL);
    XQ_CHECK_MSG(XRegion_isEmpty(&widget->m_dirty),
                 "同值 setActiveAction 必须零标脏");

    /* 悬停路径（mouseMove → 旧/新 actionRect）：移入 a1 只标新行；
       再移入 a2 标旧+新。 */
    XRegion_clear(&widget->m_dirty);
    XPoint_init(&pos, r1.x + 2, r1.y + r1.height / 2);
    XMouseEvent_init(&move, XEVENT_TYPE_MOUSE_MOVE,
                     XMouseButton_NoButton, XKeyboardModifier_NoModifier, pos);
    (void)XCoreApplication_sendEvent((XObject*)bar, (XEvent*)&move);
    XQ_CHECK_MSG(XRegion_contains(&widget->m_dirty, r1.x + 1, r1.y + 1),
                 "mouseMove 移入 a1 必须标脏 a1 条目");
    XQ_CHECK_MSG(!XRegion_contains(&widget->m_dirty, r2.x + 1, r2.y + 1),
                 "mouseMove 移入 a1 不得标脏 a2 条目");
    XRegion_clear(&widget->m_dirty);
    XPoint_init(&pos, r2.x + 2, r2.y + r2.height / 2);
    XMouseEvent_init(&move, XEVENT_TYPE_MOUSE_MOVE,
                     XMouseButton_NoButton, XKeyboardModifier_NoModifier, pos);
    (void)XCoreApplication_sendEvent((XObject*)bar, (XEvent*)&move);
    XQ_CHECK_MSG(XRegion_contains(&widget->m_dirty, r1.x + 1, r1.y + 1),
                 "mouseMove 换条目必须标脏旧条目 a1");
    XQ_CHECK_MSG(XRegion_contains(&widget->m_dirty, r2.x + 1, r2.y + 1),
                 "mouseMove 换条目必须标脏新条目 a2");
    XQ_CHECK_MSG(!XRegion_contains(&widget->m_dirty, r3.x + 1, r3.y + 1),
                 "mouseMove 换条目不得标脏无关条目 a3");

    /* 移出菜单栏（LEAVE）：清高亮只标旧行 a2。 */
    XRegion_clear(&widget->m_dirty);
    XEvent_init(&leave, XEVENT_TYPE_LEAVE);
    (void)XCoreApplication_sendEvent((XObject*)bar, &leave);
    XQ_CHECK_MSG(XRegion_contains(&widget->m_dirty, r2.x + 1, r2.y + 1),
                 "移出菜单栏必须标脏旧高亮条目 a2");
    XQ_CHECK_MSG(!XRegion_contains(&widget->m_dirty, r1.x + 1, r1.y + 1),
                 "移出菜单栏不得波及 a1");
    XQ_CHECK_MSG(!XRegion_contains(&widget->m_dirty, r3.x + 1, r3.y + 1),
                 "移出菜单栏不得波及 a3");

    /* 结构面保留整块 update：新增条目（增删/重排）必须整幅标脏。 */
    XRegion_clear(&widget->m_dirty);
    XQ_REQUIRE(XMenuBar_addAction_2(bar, "窗口") != NULL);
    XQ_CHECK_MSG(XRegion_contains(&widget->m_dirty, 0, 0),
                 "结构面变化必须整块标脏（左上角）");
    XQ_CHECK_MSG(XRegion_contains(&widget->m_dirty, 319, 23),
                 "结构面变化必须整块标脏（右下角）");

    XWidget_hide(widget);
    XClassDelete((XClass*)bar);
}

/* ============ ⑤ 角件显隐：保持隐藏 / 不占宽 / 非法角 NULL（2026-11-22） ============ */

/** @brief 栏 triggered 计数与末次动作（用例⑥/⑦共用）。 */
static int g_xmbBarTriggered;
static XAction* g_xmbLastTriggered;

static void xmb_barTriggeredSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    ++g_xmbBarTriggered;
    if (args) {
        XVarList_args_1(args, XAction*, action);
        g_xmbLastTriggered = (XAction*)action;
    }
}

/**
 * 对齐依据（Qt 6.8.3 qmenubar.cpp 原文）：
 *   - :105-119 menuRect：`if (leftWidget && leftWidget->isVisible())` /
 *     `if (rightWidget && rightWidget->isVisible())` 才从条目区扣除宽；
 *   - :130-158 updateGeometries：角件仅 isVisible() 时 setGeometry，
 *     落位公式 hmargin/vmargin = 样式边距 + PanelWidth、左 y=(h-sz.h)/2、
 *     右 x=w-sz.w-hmargin、y=vmargin、经 QStyle::visualRect 镜像；
 *   - :1441-1449 eventFilter：角件 ShowToParent/HideToParent →
 *     _q_updateLayout（显隐后重排）；
 *   - :1735-1738 setCornerWidget：只 setParent + installEventFilter，
 *     **不代调用方 show/raise**；
 *   - :1750-1767 cornerWidget：非 TopLeft/TopRight 告警并返回 nullptr。
 * X 侧落点：setCornerWidget 装 Show/Hide 过滤器（X 的显隐事件发到控件
 * 自身），xmb_layoutCornerWidgets **不再强制 show**、按 Qt 公式落位，
 * 条目起点按 XWidget_isHidden 让位（xmb_cornerWidgetLayoutWidth）。
 */
XQ_TEST(XMenuBar, cornerWidgetVisibilityAndCornerValidation)
{
    XMenuBar* bar = XMenuBar_create(NULL, 0);
    XAction* action;
    XWidget* cornerL;
    XWidget* cornerR;
    XWidget* outsider;
    XSize hint;
    XRect base;
    XRect geo;

    XQ_REQUIRE(bar != NULL);
    XWidget_resize((XWidget*)bar, 320, 24);
    /* 显隐事件只在「生效可见翻转」时派发：先 show 菜单栏，角件的
     * Hide→Show 才会走到事件过滤器。 */
    XWidget_show((XWidget*)bar);
    action = XMenuBar_addAction_2(bar, "文件");
    XQ_REQUIRE(action != NULL);
    base = XMenuBar_actionGeometry(bar, action);
    XQ_EQ_I64(base.x, 4); /* 无角件：左基线 4px（xmenubar_itemsStartX） */

    /* ---- 左角件：设置只换父、不代 show；显式 show 后按 Qt 公式落位 ---- */
    cornerL = XWidget_create(NULL, 0);
    XQ_REQUIRE(cornerL != NULL);
    XSize_init(&hint, 50, 20);
    XWidget_setSizeHint(cornerL, &hint);
    XMenuBar_setCornerWidget(bar, cornerL, XMenuBarCorner_TopLeft);
    /* [角件不代 show 2026-11-26] 对标 qmenubar.cpp:1735-1738：setCornerWidget
     * 只 setParent + installEventFilter；QWidget::setParent 使控件隐藏，
     * 显示与否归调用方（旧实现代 show/raise 属反 Qt）。 */
    XQ_CHECK_MSG(XWidget_isHidden(cornerL),
                 "setCornerWidget 不得代调用方 show（Qt 只 setParent）");
    XQ_EQ_I64(XMenuBar_actionGeometry(bar, action).x, base.x); /* 隐藏不占位 */
    XWidget_show(cornerL); /* Show 事件过滤器 → Qt 公式落位 */
    XQ_CHECK(!XWidget_isHidden(cornerL));
    geo = XWidget_geometry(cornerL);
    XQ_EQ_I64(geo.x, 2); /* hmargin = HMargin(0) + PanelWidth(2) */
    XQ_EQ_I64(geo.y, 2); /* (h - sz.h)/2 = (24 - 20)/2 */
    XQ_EQ_I64(geo.width, 50);
    XQ_EQ_I64(geo.height, 20);
    XQ_EQ_I64(XMenuBar_actionGeometry(bar, action).x, base.x + 50);

    /* ---- 显式隐藏：保持隐藏 + 不占条目区宽度 ---- */
    XWidget_hide(cornerL);
    XQ_CHECK(XWidget_isHidden(cornerL));
    XQ_EQ_I64(XMenuBar_actionGeometry(bar, action).x, base.x);

    /* 旧实现每次 paint/resize 的 xmb_layoutCornerWidgets 强制 show ⇒
     * 这里走同一条 resize→layout 路径，锁定「隐藏角件保持隐藏」。 */
    XWidget_resize((XWidget*)bar, 320, 25);
    XQ_CHECK_MSG(XWidget_isHidden(cornerL),
                 "隐藏角件不得被布局强制 show（Qt isVisible 闸）");
    XQ_EQ_I64(XMenuBar_actionGeometry(bar, action).x, base.x);

    /* ---- 重新显示：Show 事件过滤器重排（Qt 公式复位 + 让位恢复） ---- */
    XWidget_move(cornerL, 77, 5); /* 故意挪走，验证过滤器把它贴回 */
    XWidget_show(cornerL);
    XQ_CHECK(!XWidget_isHidden(cornerL));
    geo = XWidget_geometry(cornerL);
    XQ_EQ_I64(geo.x, 2); /* 栏高此处为 25：(25 - 20)/2 = 2 */
    XQ_EQ_I64(geo.y, 2);
    XQ_EQ_I64(geo.width, 50);
    XQ_EQ_I64(XMenuBar_actionGeometry(bar, action).x, base.x + 50);

    /* ---- 右角件：换父后隐藏、show 后贴右上（Qt 公式）、按当前栏宽重贴 ---- */
    cornerR = XWidget_create(NULL, 0);
    XQ_REQUIRE(cornerR != NULL);
    XSize_init(&hint, 60, 20);
    XWidget_setSizeHint(cornerR, &hint);
    XMenuBar_setCornerWidget(bar, cornerR, XMenuBarCorner_TopRight);
    XQ_CHECK_MSG(XWidget_isHidden(cornerR),
                 "setCornerWidget 不得代调用方 show（Qt 只 setParent）");
    XWidget_show(cornerR);
    geo = XWidget_geometry(cornerR);
    XQ_EQ_I64(geo.x, 320 - 60 - 2); /* w - sz.w - hmargin */
    XQ_EQ_I64(geo.y, 2);            /* vmargin */
    XQ_EQ_I64(geo.width, 60);
    XQ_EQ_I64(geo.height, 20);
    XWidget_hide(cornerR);
    XQ_CHECK(XWidget_isHidden(cornerR));
    XWidget_resize((XWidget*)bar, 300, 24);
    XQ_CHECK_MSG(XWidget_isHidden(cornerR),
                 "隐藏右角件不得被布局强制 show");
    XWidget_show(cornerR);
    geo = XWidget_geometry(cornerR);
    XQ_EQ_I64(geo.x, 300 - 60 - 2); /* Show 过滤器按新栏宽重贴 */

    /* ---- 非法角 getter：告警 + NULL（qmenubar.cpp:1750-1767） ---- */
    XQ_CHECK(XMenuBar_cornerWidget(bar, XMenuBarCorner_BottomLeft) == NULL);
    XQ_CHECK(XMenuBar_cornerWidget(bar, XMenuBarCorner_BottomRight) == NULL);
    XQ_CHECK(XMenuBar_cornerWidget(bar, 0) == NULL);
    XQ_CHECK(XMenuBar_cornerWidget(bar, 99) == NULL);
    /* 合法角不受影响（旧实现对任意非 TopLeft 都返回右槽）。 */
    XQ_CHECK(XMenuBar_cornerWidget(bar, XMenuBarCorner_TopLeft) == cornerL);
    XQ_CHECK(XMenuBar_cornerWidget(bar, XMenuBarCorner_TopRight) == cornerR);

    /* ---- 非法角 setter：告警、槽位不变、控件不换父 ---- */
    outsider = XWidget_create(NULL, 0);
    XQ_REQUIRE(outsider != NULL);
    XMenuBar_setCornerWidget(bar, outsider, XMenuBarCorner_BottomRight);
    XQ_CHECK(XMenuBar_cornerWidget(bar, XMenuBarCorner_TopLeft) == cornerL);
    XQ_CHECK(XMenuBar_cornerWidget(bar, XMenuBarCorner_TopRight) == cornerR);
    XQ_CHECK(XObject_parent((XObject*)outsider) == NULL);

    /* ---- 清除：槽位归 NULL、旧角件仍为菜单栏可见子件、不再让位 ---- */
    XMenuBar_setCornerWidget(bar, NULL, XMenuBarCorner_TopLeft);
    XQ_CHECK(XMenuBar_cornerWidget(bar, XMenuBarCorner_TopLeft) == NULL);
    XQ_CHECK(XObject_parent((XObject*)cornerL) == (XObject*)bar);
    XQ_CHECK(!XWidget_isHidden(cornerL));
    XQ_EQ_I64(XMenuBar_actionGeometry(bar, action).x, base.x);

    XClassDelete((XClass*)outsider);
    XClassDelete((XClass*)cornerR);
    XClassDelete((XClass*)cornerL);
    XClassDelete((XClass*)bar);
}

/* ============ ⑤-b 角件几何：Qt updateGeometries 公式（2026-11-26） ============ */

/**
 * 对齐依据（Qt 6.8.3 qmenubar.cpp:130-158 QMenuBarPrivate::updateGeometries）：
 *   - `int hmargin = pixelMetric(PM_MenuBarHMargin) + pixelMetric(PM_MenuBarPanelWidth);`
 *   - `int vmargin = pixelMetric(PM_MenuBarVMargin) + pixelMetric(PM_MenuBarPanelWidth);`
 *   - 左：`QPoint pos(hmargin, (q->height() - leftWidget->height()) / 2)`，
 *     size = leftWidget->sizeHint()；
 *   - 右：`QPoint pos(q->width() - sz.width() - hmargin, vmargin)`，
 *     size = rightWidget->sizeHint()；
 *   - `QRect vRect = QStyle::visualRect(q->layoutDirection(), q->rect(),
 *     QRect(pos, sz)); left/rightWidget->setGeometry(vRect);`
 *   ⇒ ① 高度取 sizeHint 原高、**不裁到栏高**；② RTL 经 visualRect 镜像；
 *      ③ 条距取样式度量（缺省 XCommonStyle 与 Qt QCommonStyle 同值：
 *      VMargin/HMargin=0、PanelWidth=2（qcommonstyle.cpp:4526-4529、:4660-4662）
 *      ⇒ hmargin=vmargin=2；Fusion 三项皆 0（qfusionstyle.cpp:2943-2947））。
 * setCornerWidget 只 setParent + installEventFilter、不代 show
 * （qmenubar.cpp:1735-1738）⇒ 每个角件先断言换父后隐藏，再显式 show
 * （Show 事件过滤器 → 重排）落位。
 */
XQ_TEST(XMenuBar, cornerWidgetQtUpdateGeometries)
{
    XMenuBar* bar = XMenuBar_create(NULL, 0);
    XWidget* cornerL;
    XWidget* cornerR;
    XSize hint;
    XRect geo;

    XQ_REQUIRE(bar != NULL);
    XWidget_resize((XWidget*)bar, 320, 40);
    XWidget_show((XWidget*)bar);

    /* 条距按字面值锁死：缺省 XCommonStyle 的 PM_MenuBarVMargin/HMargin=0、
     * PanelWidth=2（Qt QCommonStyle 逐值同源）⇒ hmargin=vmargin=2。
     * 度量取错项/漏加 PanelWidth 时下面的 x/y 立刻对不上。 */

    /* ---- 左角件（LTR）：x=hmargin、y=(h-sz.h)/2、size=sizeHint ---- */
    cornerL = XWidget_create(NULL, 0);
    XQ_REQUIRE(cornerL != NULL);
    XSize_init(&hint, 50, 11); /* 奇数高：与右角的 vmargin(=2) 可区分 */
    XWidget_setSizeHint(cornerL, &hint);
    XMenuBar_setCornerWidget(bar, cornerL, XMenuBarCorner_TopLeft);
    XQ_CHECK_MSG(XWidget_isHidden(cornerL),
                 "换父后角件保持隐藏（setCornerWidget 不代调用方 show）");
    XWidget_show(cornerL);
    geo = XWidget_geometry(cornerL);
    XQ_EQ_I64(geo.x, 2);  /* hmargin */
    XQ_EQ_I64(geo.y, 14); /* (40 - 11) / 2 */
    XQ_EQ_I64(geo.width, 50);
    XQ_EQ_I64(geo.height, 11);

    /* ---- 右角件（LTR）：x=w-sz.w-hmargin、y=vmargin ---- */
    cornerR = XWidget_create(NULL, 0);
    XQ_REQUIRE(cornerR != NULL);
    XSize_init(&hint, 60, 20);
    XWidget_setSizeHint(cornerR, &hint);
    XMenuBar_setCornerWidget(bar, cornerR, XMenuBarCorner_TopRight);
    XQ_CHECK_MSG(XWidget_isHidden(cornerR),
                 "换父后角件保持隐藏（setCornerWidget 不代调用方 show）");
    XWidget_show(cornerR);
    geo = XWidget_geometry(cornerR);
    XQ_EQ_I64(geo.x, 320 - 60 - 2); /* 258 */
    XQ_EQ_I64(geo.y, 2);            /* vmargin（与左角 y=14 不同式） */
    XQ_EQ_I64(geo.width, 60);
    XQ_EQ_I64(geo.height, 20);

    /* ---- 高度不裁：角件高于栏高时仍按 sizeHint 原高落位 ---- */
    XSize_init(&hint, 50, 40);
    XWidget_setSizeHint(cornerL, &hint);
    XWidget_resize((XWidget*)bar, 320, 12); /* resizeEvent → 重排 */
    geo = XWidget_geometry(cornerL);
    XQ_EQ_I64(geo.height, 40); /* 旧实现 `ch > h ? h : ch` 钳高 ⇒ 本断言红 */
    XQ_EQ_I64(geo.y, -14);     /* (12 - 40) / 2，Qt 不钳负偏移 */

    /* ---- RTL：QStyle::visualRect 镜像（qmenubar.cpp:145/153） ---- */
    XWidget_setLayoutDirection((XWidget*)bar,
                               XWidgetLayoutDirection_RightToLeft);
    XWidget_resize((XWidget*)bar, 300, 40); /* resizeEvent → 按新方向重排 */
    geo = XWidget_geometry(cornerL);
    XQ_EQ_I64(geo.x, 300 - 50 - 2); /* 逻辑 x=hmargin ⇒ 视觉贴右（248） */
    XQ_EQ_I64(geo.width, 50);
    geo = XWidget_geometry(cornerR);
    XQ_EQ_I64(geo.x, 2); /* 逻辑 x=w-sz.w-hmargin ⇒ 视觉贴左 */
    XQ_EQ_I64(geo.y, 2);
    XWidget_setLayoutDirection((XWidget*)bar,
                               XWidgetLayoutDirection_LeftToRight);

    /* ---- 条距确实取自样式度量：换 Fusion（三项皆 0）后重排贴边 ---- */
#if XSTYLE_ON
    {
        XFusionStyle* fusion = XFusionStyle_create();
        XQ_REQUIRE(fusion != NULL);
        XWidget_setStyle((XWidget*)bar, (XStyle*)fusion);
        XWidget_resize((XWidget*)bar, 321, 40); /* resizeEvent → 按新度量重排 */
        XQ_EQ_I64(XWidget_geometry(cornerL).x, 0);        /* hmargin=0 */
        XQ_EQ_I64(XWidget_geometry(cornerR).x, 321 - 60); /* w-sz.w-0 */
        XQ_EQ_I64(XWidget_geometry(cornerR).y, 0);        /* vmargin=0 */
        /* 还原应用缺省样式族（控件级样式为借用，setStyle(NULL) 不释放它）。 */
        XWidget_setStyle((XWidget*)bar, NULL);
        XClassDelete((XClass*)fusion);
        XWidget_resize((XWidget*)bar, 320, 40);
    }
#endif /* XSTYLE_ON */

    XClassDelete((XClass*)cornerR);
    XClassDelete((XClass*)cornerL);
    XClassDelete((XClass*)bar);
}

/* ============ ⑥ 普通 addAction/insertAction 的 triggered 转发（2026-11-22） ============ */

/**
 * 对齐依据（qmenubar.cpp）：
 *   - :1239-1240 `ActionAdded` 时对**每个**动作
 *     `connect(action, SIGNAL(triggered()), this, SLOT(_q_actionTriggered()))`；
 *   - :496-502 `_q_actionTriggered` 用 sender() 发 `emit q->triggered(action)`；
 *   - :1241-1242 `ActionRemoved` 时 `action->disconnect(this)`。
 *
 * X 落点：addAction/addAction_2/addSeparator/insertAction/insertSeparator
 * 接 xmb_actionTriggeredSlot；removeAction/clear 断开（xmb_untrackTriggered）；
 * addMenu/insertMenu 仍由 XMBBridge 发射一次（不重复连接）。
 */
XQ_TEST(XMenuBar, plainActionTriggeredForwarding)
{
    XMenuBar* bar = XMenuBar_create(NULL, 0);
    XAction* a;
    XAction* ext;

    XQ_REQUIRE(bar != NULL);
    g_xmbBarTriggered = 0;
    g_xmbLastTriggered = NULL;
    XObject_connect((XObject*)bar,
                    (size_t)XMenuBar_triggered_signal(NULL, NULL),
                    (XObject*)bar, xmb_barTriggeredSlot,
                    XConnectionType_Direct);

    /* addAction 的普通动作：trigger → 栏 triggered(action)。 */
    a = XMenuBar_addAction_2(bar, "动作");
    XQ_REQUIRE(a != NULL);
    XAction_trigger(a);
    XQ_EQ_I64(g_xmbBarTriggered, 1);
    XQ_CHECK(g_xmbLastTriggered == a);

    /* insertAction 注入的借用动作同样转发（Qt 对 ActionAdded 一视同仁）。 */
    ext = XAction_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, "外部");
    XQ_REQUIRE(ext != NULL);
    XQ_CHECK(XMenuBar_insertAction(bar, NULL, ext) == ext);
    XAction_trigger(ext);
    XQ_EQ_I64(g_xmbBarTriggered, 2);
    XQ_CHECK(g_xmbLastTriggered == ext);

    /* removeAction → ActionRemoved disconnect：摘出的动作再触发不转发。 */
    XMenuBar_removeAction(bar, ext);
    XAction_trigger(ext);
    XQ_EQ_I64(g_xmbBarTriggered, 2);

    /* 重新插入只保留一条连接：再触发恰好 +1（漏 disconnect 会 +2）。 */
    XQ_CHECK(XMenuBar_insertAction(bar, NULL, ext) == ext);
    XAction_trigger(ext);
    XQ_EQ_I64(g_xmbBarTriggered, 3);
    XQ_CHECK(g_xmbLastTriggered == ext);

    /* 自建动作摘表后同样不再转发（动作仍存活，removeAction 不 delete）。 */
    XMenuBar_removeAction(bar, a);
    XAction_trigger(a);
    XQ_EQ_I64(g_xmbBarTriggered, 3);

    XClassDelete((XClass*)ext);
    XClassDelete((XClass*)a); /* 先于菜单栏（摘表后归调用方） */
    XClassDelete((XClass*)bar);
}

/* ============ ⑦ Alt 助记键：登记 + 快捷键事件激活（2026-11-22） ============ */

/**
 * 对齐依据（qmenubar.cpp）：
 *   - :167-179 updateGeometries：逐动作
 *     `grabShortcut(QKeySequence::mnemonic(action->text()))`；
 *   - :1389-1398 event()：Shortcut 事件 → _q_internalShortcutActivated；
 *   - :1670-1691：有菜单弹菜单 / 无菜单 activateAction（enabled 闸见
 *     :482-484 activateAction）。
 * X 落点：XKeySequence_mnemonic + XWidget_grabShortcut（窗口上下文）登记；
 * XEVENT_TYPE_SHORTCUT 的 XKeyEvent 经 VX_menuBar_event 激活；歧义
 * （多动作同助记键）不动作（XShortcut 歧义按登记件广播，逐条激活会
 * 触发 N 次；差异已在 xmb_mnemonicActivate @note 登记）。
 */
XQ_TEST(XMenuBar, mnemonicShortcutActivation)
{
    XMenuBar* bar = XMenuBar_create(NULL, 0);
    XAction* a;
    XAction* b;
    XKeySequence seq;
    XKeyEvent evt;

    XQ_REQUIRE(bar != NULL);
    /* [2026-11-28 shortcut-context] Qt 6.8 correctWidgetContext 首闸
     * `if (!active_window) return false;`（qshortcut_widgets.cpp:103-104）
     * + 锚控件 visible（:106-123）⇒ 助记键登记的窗口上下文要可命中，
     * 菜单栏宿主必须 show + activateWindow（裸 qt-align 宿主的活动窗
     * 事实源是 XWidget_isActiveWindow(top)）。 */
    XWidget_show((XWidget*)bar);
    XWidget_activateWindow((XWidget*)bar);
    g_xmbBarTriggered = 0;
    g_xmbLastTriggered = NULL;
    XObject_connect((XObject*)bar,
                    (size_t)XMenuBar_triggered_signal(NULL, NULL),
                    (XObject*)bar, xmb_barTriggeredSlot,
                    XConnectionType_Direct);

    a = XMenuBar_addAction_2(bar, "&File");
    XQ_REQUIRE(a != NULL);

    /* 登记：mnemonic("&File") = Alt+F，且已挂进全局快捷键表（窗口上下文）。 */
    seq = XKeySequence_mnemonic("&File");
    XQ_CHECK(!XKeySequence_isEmpty(&seq));
    XQ_EQ_I64(seq.combos[0].key, 'F');
    XQ_CHECK(XShortcut_match_2(seq.combos[0].key, seq.combos[0].modifiers,
                               XShortcutContext_WindowShortcut,
                               (XWidget*)bar) != NULL);

    /* 快捷键事件（XShortcut 激活后投递的 XEVENT_TYPE_SHORTCUT XKeyEvent）：
     * 激活对应动作 + 栏 triggered + 当前高亮。 */
    XKeyEvent_init(&evt, XEVENT_TYPE_SHORTCUT, 'F',
                   XKeyboardModifier_AltModifier);
    XQ_CHECK(XCoreApplication_sendEvent((XObject*)bar, (XEvent*)&evt));
    XQ_EQ_I64(g_xmbBarTriggered, 1);
    XQ_CHECK(g_xmbLastTriggered == a);
    XQ_CHECK(XMenuBar_activeAction(bar) == a);

    /* 禁用动作：activateAction 的 isEnabled 闸（qmenubar.cpp:482-484）。 */
    XAction_setEnabled(a, false);
    XKeyEvent_init(&evt, XEVENT_TYPE_SHORTCUT, 'F',
                   XKeyboardModifier_AltModifier);
    (void)XCoreApplication_sendEvent((XObject*)bar, (XEvent*)&evt);
    XQ_EQ_I64(g_xmbBarTriggered, 1);
    XAction_setEnabled(a, true);

    /* 歧义：两个动作同助记键 → 不动作（见 xmb_mnemonicActivate @note）。 */
    b = XMenuBar_addAction_2(bar, "&File");
    XQ_REQUIRE(b != NULL);
    XKeyEvent_init(&evt, XEVENT_TYPE_SHORTCUT, 'F',
                   XKeyboardModifier_AltModifier);
    (void)XCoreApplication_sendEvent((XObject*)bar, (XEvent*)&evt);
    XQ_EQ_I64(g_xmbBarTriggered, 1);

    /* 移除歧义源 → 唯一助记键恢复。 */
    XMenuBar_removeAction(bar, b);
    XKeyEvent_init(&evt, XEVENT_TYPE_SHORTCUT, 'F',
                   XKeyboardModifier_AltModifier);
    XQ_CHECK(XCoreApplication_sendEvent((XObject*)bar, (XEvent*)&evt));
    XQ_EQ_I64(g_xmbBarTriggered, 2);

    /* 文本变化 → changed 监听重建助记键：Alt+F 失效、Alt+H 生效
     * （对标 ActionChanged → updateGeometries 的 shortcutIndexMap 重建）。 */
    XAction_setText_2(a, "&Help");
    XKeyEvent_init(&evt, XEVENT_TYPE_SHORTCUT, 'F',
                   XKeyboardModifier_AltModifier);
    (void)XCoreApplication_sendEvent((XObject*)bar, (XEvent*)&evt);
    XQ_EQ_I64(g_xmbBarTriggered, 2);
    XKeyEvent_init(&evt, XEVENT_TYPE_SHORTCUT, 'H',
                   XKeyboardModifier_AltModifier);
    XQ_CHECK(XCoreApplication_sendEvent((XObject*)bar, (XEvent*)&evt));
    XQ_EQ_I64(g_xmbBarTriggered, 3);

    XClassDelete((XClass*)a); /* 先于菜单栏（bar 仍持有并会级联） */
    XClassDelete((XClass*)bar);
}

/* ====== 平台菜单栏后端（QPA 镜像：真实对象 + 继承关系 + 真同步 + 真释放） ====== */
/**
 * 对齐依据：Qt 6.8 qmenubar.cpp:677-680（createPlatformMenuBar）、
 * :738-744（addMenu）、:1198-1233（insertMenu/removeMenu/syncMenu）、
 * :728-729（析构 delete platformMenuBar），以及 qpa/qplatformmenubar.h
 * 的 `class QPlatformMenuBar : public QObject`（XObject 派生继承关系）。
 *
 * 缺省 X 平台无原生菜单栏 ⇒ platformMenuBar==NULL、isNativeMenuBar==false；
 * 经 XMenuBar_ensurePlatformMenuBar 显式创建后返回真实 XObject 派生对象，
 * 增删菜单真同步子菜单数，delete 菜单栏后后端被释放（存活表可观测）。
 */
XQ_TEST(XMenuBar, platformMenuBarBackendObject)
{
    XMenuBar* bar = XMenuBar_create(NULL, 0);
    XPlatformMenuBar* pbar;
    XMenu* m1;
    XMenu* m2;

    XQ_REQUIRE(bar != NULL);

    /* ---- 缺省：无平台后端（对齐 Qt 非原生平台） ---- */
    XQ_CHECK(XMenuBar_platformMenuBar(bar) == NULL);
    XQ_CHECK(!XMenuBar_isNativeMenuBar(bar));

    /* ---- ① 真实对象 + XObject 派生的继承关系 ---- */
    pbar = XMenuBar_ensurePlatformMenuBar(bar);
    XQ_REQUIRE(pbar != NULL);
    XQ_CHECK(XPlatformMenuBar_isLive(pbar));
    XQ_EQ_STR(XObject_className((const XObject*)pbar), "XPlatformMenuBar");
    XQ_CHECK(XObject_inherits((const XObject*)pbar, "XObject"));
    XQ_CHECK(XObject_isA_class((const XObject*)pbar, XObject_class_init()));
    XQ_CHECK(!XObject_inherits((const XObject*)pbar, "XWidget"));
    /* getter 与类型化入口同源，且 isNativeMenuBar 随后端存在而变。 */
    XQ_CHECK(XMenuBar_platformMenuBar(bar) == (void*)pbar);
    XQ_CHECK(XMenuBar_platformMenuBar_typed(bar) == pbar);
    XQ_CHECK(XMenuBar_isNativeMenuBar(bar));
    /* 幂等：再次 ensure 返回同一对象。 */
    XQ_CHECK(XMenuBar_ensurePlatformMenuBar(bar) == pbar);

    /* setNativeMenuBar 在本平台仍是 no-op（对齐 Qt 文档），不改变后端。 */
    XMenuBar_setNativeMenuBar(bar, false);
    XQ_CHECK(XMenuBar_platformMenuBar_typed(bar) == pbar);

    /* ---- ② 真同步：增删菜单后平台子菜单数跟随 ---- */
    XQ_EQ_SIZE(XPlatformMenuBar_menuCount(pbar), 0);
    m1 = XMenuBar_addMenu_2(bar, "文件");
    XQ_REQUIRE(m1 != NULL);
    XQ_EQ_SIZE(XPlatformMenuBar_menuCount(pbar), 1);
    XQ_CHECK_PTR(XPlatformMenuBar_menuAt(pbar, 0));
    m2 = XMenuBar_addMenu_2(bar, "编辑");
    XQ_REQUIRE(m2 != NULL);
    XQ_EQ_SIZE(XPlatformMenuBar_menuCount(pbar), 2);
    XQ_CHECK_PTR(XPlatformMenuBar_menuAt(pbar, 1));

    XMenuBar_removeAction(bar, XMenu_menuAction(m1));
    XQ_EQ_SIZE(XPlatformMenuBar_menuCount(pbar), 1);
    XMenuBar_clear(bar);
    XQ_EQ_SIZE(XPlatformMenuBar_menuCount(pbar), 0);

    /* ---- ③ 真释放：delete XMenuBar 后平台后端被释放（存活表可观测） ---- */
    XQ_REQUIRE(XMenuBar_addMenu_2(bar, "视图") != NULL);
    XQ_EQ_SIZE(XPlatformMenuBar_menuCount(pbar), 1);
    XClassDelete((XClass*)bar);
    XQ_CHECK(!XPlatformMenuBar_isLive(pbar)); /* 析构后指针失效 */
}

#endif /* XGUI_ON && XWIDGET_ON && XMENUBAR_ON && XMENU_ON && XACTION_ON */
