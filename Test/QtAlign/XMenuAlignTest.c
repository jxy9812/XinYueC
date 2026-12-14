/**
 * @file       XMenuAlignTest.c
 * @brief      XMenu × Qt 6.8 QMenu 对齐契约测试。
 * @details    对齐依据：/opt/Qt/6.8.3/gcc_64/include/QtWidgets/qmenu.h
 *             与本机 Qt 6.8.3 源码
 *             /home/xinyue/Qt-src/6.8.3/Src/qtbase/src/widgets/widgets/qmenu.cpp：
 *             - 动作容器：addAction / addMenu / addSeparator / insert 族
 *               （insertAction/insertMenu/insertSeparator）/ removeAction /
 *               clear / actions（qmenu.cpp:1868-1990、2216-2225）；
 *             - isEmpty 判据是「没有可见且非分隔条的动作」
 *               （qmenu.cpp:2199-2211），不是"动作表为空"；
 *             - actionGeometry/actionAt 的条目矩形式排布
 *               （qmenu.cpp:…updateActionRects）；
 *             - clear 只销毁菜单拥有的动作，外部注入动作仅摘除
 *               （qmenu.cpp:2216-2225 的 parent()==this 判定）；
 *             - addMenu(QMenu*) 复用子菜单自己的 menuAction（标题联动）
 *               且**不取得子菜单所有权**（qmenu.cpp:1862-1867，借用子菜单
 *               的存活期归调用者，父菜单先亡由守卫槽清回链）；
 *             - separatorsCollapsible 缺省 true 且布局真正折叠（开头/
 *               相邻/尾部分隔条不占行，actionGeometry 返回空矩形）；
 *             - popup(const QPoint&, QAction*) 的 at 是定位锚（不改变
 *               activeAction，只把该条目对齐到给定点）。
 *             本机 Qt 6.8 探针（QT_QPA_PLATFORM=offscreen）实测：
 *             - 默认 title 为空、isEmpty()==true；
 *             - 两个动作的菜单 sizeHint 高 = 2×条目高（探针 120x50、条目高
 *               25）；actionGeometry(第二个动作).y == 条目高；
 *             - addSection 返回 isSeparator()==true 且 isEnabled()==true 的
 *               动作（带文本的分隔条）。
 *             2026-11-22 Qt 对齐补口：
 *             - setTearOffEnabled 可见中 resize(sizeHint())（qmenu.cpp:
 *               2093-2094）：撕离条带令窗口真长高，隐藏时不重定尺（用例⑧）。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XMENU_ON && XACTION_ON

#include "XMenu.h"
#include "XPlatformMenu.h"   /* QPA 平台菜单后端（继承关系 + 真同步用例⑨）。 */
#include "XAction.h"
#include "XActionGroup.h"    /* L5903：Exclusive 勾选类型的互斥组。 */
#include "XWidget.h"
#include "XObject.h"
#include "XString.h"
#include "XGeometry.h"
#include "XClass.h"
#include "XCoreApplication.h"
#include "XEvent.h"
#include "XVarList.h"        /* SP-07④：动作快捷键激活槽（receiver/args 形）。 */
#include "XImage.h"          /* L5903：勾选指示像素取证（离屏渲染）。 */
#include "XPainter.h"
#include "XMemory.h"         /* XMemset（离屏 image 零初始化）。 */
#include "XPrintf.h"         /* [L5909-B3-CLOSE ③] fail-closed 日志捕获
                              * （XPrintf_outputPush 线程级重定向）。 */
#if XSTYLE_ON
#include "XStyle.h"
#include "XStyleOption.h"
#include "XCommonStyle.h"    /* SP-07：样式分支 Palette/选中态配色取证。 */
#include "XFusionStyle.h"    /* SP-07③：Fusion CT_MenuItem 120px 最小条宽。 */
#include "XPalette.h"
#endif
#if XMENUBAR_ON
#include "XMenuBar.h"        /* SP-07②：menubar 弹出（非上下文菜单）标记。 */
#endif
#if XTOOLBAR_ON
#include "XToolBar.h"        /* clear 共享动作存活：动作被工具栏借用。 */
#endif

/** @brief 菜单动作文本（借用）。
 *  @note  XString_toUtf8 返回内码缓冲的 UTF-8 视图，仅在本表达式内有效。
 */
static const char* xmenu_text(const XAction* action)
{
    const XString* text = XAction_text_const(action);
    return XString_toUtf8((XString*)text);
}

/** @brief 动作表元素个数（借用）。 */
static int64_t xmenu_count(const XMenu* menu)
{
    const XVector* list = XMenu_actions(menu);
    return list ? (int64_t)XVector_size_base((const XContainer*)list) : 0;
}

/** @brief 离屏渲染整幅菜单，统计某条目行勾选列 [x+4, x+24) 内的
 *         非背景（深色）像素数（L5903 勾选指示取证）。
 *  @details 勾选条目行文本起点在勾选列之后（r.x+4+checkCol），窗口
 *           [x+4, x+24) 内只有勾选指示（空框/对勾/圆点），文本像素
 *           不入窗。背景为浅色（红通道 ≥200），深色笔画计数。
 *  @return 深色像素数；渲染失败返回 -1。 */
static int xmenu_countCheckColumnMarks(const XMenu* menu, const XAction* action)
{
    XRect cell;
    XImage image;
    XPainter painter;
    int width;
    int height;
    int count = 0;
    int x;
    int y;

    if (!menu || !action)
        return -1;
    cell = XMenu_actionGeometry(menu, (XAction*)action);
    width = XWidget_width((const XWidget*)menu);
    height = XWidget_height((const XWidget*)menu);
    if (cell.height <= 0 || width <= 0 || height <= 0)
        return -1;
    XMemset(&image, 0, sizeof(image));
    XImage_init_ex(&image, width, height, XImageFormat_ARGB32);
    XImage_fill(&image, 0xFFF0F0F0u);
    XPainter_init(&painter, NULL);
    if (!XPainter_begin_image(&painter, &image)) {
        XPainter_deinit(&painter);
        XClassDeinit(&image);
        return -1;
    }
    XMenu_drawContents((XMenu*)menu, &painter);
    XPainter_end(&painter);
    XPainter_deinit(&painter);
    for (y = cell.y + 1; y < cell.y + cell.height - 1; ++y)
        for (x = cell.x + 4; x < cell.x + 24 && x < width; ++x) {
            uint32_t p = XImage_pixel(&image, x, y);
            if (((p >> 16) & 0xffu) < 200u)
                ++count;
        }
    XClassDeinit(&image);
    return count;
}

/* ==================== ① 构造默认值 + 动作容器 + isEmpty ==================== */

XQ_TEST(XMenu, defaultsAndActionContainer)
{
    XMenu* menu = XMenu_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, "文件");
    XAction* a1;
    XAction* a2;
    XAction* sep;

    XQ_REQUIRE(menu != NULL);

    /* 构造默认值（qmenu.cpp 构造 + 探针）：标题来自 title 构造，
       动作表空、isEmpty 真、分隔条合并默认 true（QMenu 缺省）。 */
    XQ_EQ_STR(XString_toUtf8((XString*)XMenu_title_const(menu)), "文件");
    XQ_EQ_I64(xmenu_count(menu), 0);
    XQ_CHECK(XMenu_isEmpty(menu));
    XQ_CHECK(XMenu_separatorsCollapsible(menu));
    XQ_CHECK(!XMenu_toolTipsVisible(menu));
    XQ_CHECK(!XMenu_isTearOffEnabled(menu));
    XQ_CHECK(XMenu_activeAction(menu) == NULL);
    XQ_CHECK(XMenu_defaultAction(menu) == NULL);

    /* addAction_2：追加到末尾并返回归菜单所有的动作。 */
    a1 = XMenu_addAction_2(menu, "打开");
    XQ_REQUIRE(a1 != NULL);
    a2 = XMenu_addAction_2(menu, "另存为");
    XQ_REQUIRE(a2 != NULL);
    XQ_EQ_I64(xmenu_count(menu), 2);
    XQ_EQ_STR(xmenu_text(a1), "打开");
    XQ_CHECK(!XMenu_isEmpty(menu)); /* 有可见非分隔条动作 */

    /* 探针：isEmpty 只看「可见非分隔条」动作——只剩分隔条时为 true，
       动作全部隐藏时也为 true。 */
    XMenu_clear(menu);
    sep = XMenu_addSeparator(menu);
    XQ_REQUIRE(sep != NULL);
    XQ_CHECK(XAction_isSeparator(sep));
    XQ_EQ_I64(xmenu_count(menu), 1);
    XQ_CHECK(XMenu_isEmpty(menu)); /* 只有分隔条 → 空 */

    a1 = XMenu_addAction_2(menu, "打开");
    XQ_REQUIRE(a1 != NULL);
    XQ_CHECK(!XMenu_isEmpty(menu));
    XAction_setVisible(a1, false);
    XQ_CHECK(XMenu_isEmpty(menu)); /* 唯一动作被隐藏 → 空（Qt 同） */
    XAction_setVisible(a1, true);
    XQ_CHECK(!XMenu_isEmpty(menu));

    /* 动作归属：菜单自建动作随 clear 释放；外部注入动作只摘除。
       这里用 XMenu_actions 观察摘除结果，动作对象由本用例释放。 */
    {
        XAction* ext = XAction_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL,
                                        "外部");
        XQ_REQUIRE(ext != NULL);
        XMenu_addActionAction(menu, ext);
        XQ_EQ_I64(xmenu_count(menu), 3);
        XMenu_removeAction(menu, ext);
        XQ_EQ_I64(xmenu_count(menu), 2);
        XClassDelete((XClass*)ext);
    }

    /* addSection：对标 QMenu::addSection（qmenu.cpp:1936-1942）——
     * 带文本的**分隔条**且保持 enabled（本机 Qt 6.8 探针：
     * isSeparator=1/enabled=1/visible=1），gaps 192。 */
    {
        XAction* section = XMenu_addSection_2(menu, "分组");
        XQ_REQUIRE(section != NULL);
        XQ_CHECK(XAction_isSeparator(section));
        XQ_CHECK(XAction_isEnabled(section));   /* 不是「禁用普通动作」 */
        XQ_EQ_STR(xmenu_text(section), "分组");
        /* 节标题仍算分隔条 → 不改变 isEmpty 的「无可见非分隔条动作」判据。 */
        XQ_CHECK(XMenu_isEmpty(menu) == false); /* 还有 a1/a2 */
        XMenu_removeAction(menu, section);
        XClassDelete((XClass*)section);
        /* insertSection 同口径。 */
        section = XMenu_insertSection_2(menu, NULL, "插入节");
        XQ_REQUIRE(section != NULL);
        XQ_CHECK(XAction_isSeparator(section));
        XQ_CHECK(XAction_isEnabled(section));
        XMenu_removeAction(menu, section);
        XClassDelete((XClass*)section);
    }

    /* clear 清空动作表（菜单拥有的动作随之释放）。 */
    XMenu_clear(menu);
    XQ_EQ_I64(xmenu_count(menu), 0);
    XQ_CHECK(XMenu_isEmpty(menu));

    /* NULL 安全（头文件口径）。 */
    XQ_CHECK(XMenu_isEmpty(NULL));
    XQ_CHECK(XMenu_actions(NULL) == NULL);
    XQ_CHECK(XMenu_addAction_2(NULL, "x") == NULL);

    XClassDelete((XClass*)menu);
}

/* ==================== ①-3 addAction 便捷重载（图标/连接） + insertSection 图标形 ==================== */

/* 便捷 addActionConnect 的接线取证槽：旧代码无该入口 -> 本用例直接编不过
 * （最强的旧行为杀伤），运行期再以 XAction_trigger 断言信号确实接通。 */
static int g_xmenuConvTriggerCount;

static void xmenuConvTriggeredSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_xmenuConvTriggerCount;
}

/** @brief 动作图标路径（借用；未设图标返回 NULL）。 */
static const char* xmenu_icon(const XAction* action)
{
    const XString* icon = XAction_icon_const(action);
    return icon ? XString_toUtf8((XString*)icon) : NULL;
}

XQ_TEST(XMenu, actionConvenienceOverloads)
{
    XMenu* menu = XMenu_create();
    XString text;
    XString icon;
    XAction* ico;
    XAction* plain;
    XAction* wired;
    XAction* first;
    XAction* sec;
    XAction* sec2;
    XAction* item;

    XQ_REQUIRE(menu != NULL);
    XString_init(&text);
    XString_assign_utf8(&text, "保存");
    XString_init(&icon);
    XString_assign_utf8(&icon, "res/icons/save.png");

    /* --- addAction(icon,text)：qwidget.cpp:3258-3263 ---
     * 一步建动作+带图标，所有权归菜单，图标走既有路径字符串约定。 */
    ico = XMenu_addActionIcon(menu, &icon, &text);
    XQ_REQUIRE(ico != NULL);
    XQ_EQ_STR(xmenu_text(ico), "保存");
    XQ_EQ_STR(xmenu_icon(ico), "res/icons/save.png");
    XQ_EQ_I64(xmenu_count(menu), 1);

    /* UTF-8 重载：图标路径与文本均按 UTF-8 解码。 */
    ico = XMenu_addActionIcon_2(menu, "res/icons/open.png", "打开");
    XQ_REQUIRE(ico != NULL);
    XQ_EQ_STR(xmenu_text(ico), "打开");
    XQ_EQ_STR(xmenu_icon(ico), "res/icons/open.png");
    XQ_EQ_I64(xmenu_count(menu), 2);

    /* 空图标/空文本退化为普通动作，不崩（图标保持未设）。 */
    ico = XMenu_addActionIcon_2(menu, NULL, NULL);
    XQ_REQUIRE(ico != NULL);
    XQ_CHECK(XAction_icon_const(ico) == NULL);
    /* NULL 菜单安全。 */
    XQ_CHECK(XMenu_addActionIcon(NULL, &icon, &text) == NULL);
    XQ_CHECK(XMenu_addActionIcon_2(NULL, "x", "y") == NULL);

    /* --- addAction(text,receiver,member,type)：qwidget.cpp:3299-3305 ---
     * 对照组：普通 addAction 未接线，触发不得打到 receiver 的槽。 */
    plain = XMenu_addAction_2(menu, "普通");
    XQ_REQUIRE(plain != NULL);
    g_xmenuConvTriggerCount = 0;
    XAction_trigger(plain);
    XQ_EQ_I64(g_xmenuConvTriggerCount, 0);

    /* 便捷入口建动作并接通 triggered -> receiver 槽。 */
    wired = XMenu_addActionConnect(menu, &text, (XObject*)menu,
                                   xmenuConvTriggeredSlot,
                                   XConnectionType_Direct);
    XQ_REQUIRE(wired != NULL);
    XQ_EQ_STR(xmenu_text(wired), "保存");
    g_xmenuConvTriggerCount = 0;
    XAction_trigger(wired);
    XQ_EQ_I64(g_xmenuConvTriggerCount, 1);

    /* UTF-8 重载同样接线。 */
    wired = XMenu_addActionConnect_2(menu, "另存", (XObject*)menu,
                                     xmenuConvTriggeredSlot,
                                     XConnectionType_Direct);
    XQ_REQUIRE(wired != NULL);
    XQ_EQ_STR(xmenu_text(wired), "另存");
    g_xmenuConvTriggerCount = 0;
    XAction_trigger(wired);
    XQ_EQ_I64(g_xmenuConvTriggerCount, 1);

    /* receiver/slot 缺失 -> 退化为纯 addAction：仍返回动作、不接线、不崩 */
    wired = XMenu_addActionConnect(menu, &text, NULL, NULL,
                                   XConnectionType_Direct);
    XQ_REQUIRE(wired != NULL);
    g_xmenuConvTriggerCount = 0;
    XAction_trigger(wired);
    XQ_EQ_I64(g_xmenuConvTriggerCount, 0);
    XQ_CHECK(XMenu_addActionConnect(NULL, &text, (XObject*)menu,
                                    xmenuConvTriggeredSlot,
                                    XConnectionType_Direct) == NULL);
    XQ_CHECK(XMenu_addActionConnect_2(NULL, "x", (XObject*)menu,
                                      xmenuConvTriggeredSlot,
                                      XConnectionType_Direct) == NULL);

    /* --- insertSection(before,icon,text)：qmenu.cpp:2040-2046 ---
     * 节标题 = 带图标/文本的分隔条且保持 enabled，插在 before 之前。 */
    XMenu_clear(menu);
    first = XMenu_addAction_2(menu, "一");
    XQ_REQUIRE(first != NULL);
    sec = XMenu_insertSectionIcon(menu, first, &icon, &text);
    XQ_REQUIRE(sec != NULL);
    XQ_CHECK(XAction_isSeparator(sec));
    XQ_CHECK(XAction_isEnabled(sec));
    XQ_EQ_STR(xmenu_text(sec), "保存");
    XQ_EQ_STR(xmenu_icon(sec), "res/icons/save.png");
    XQ_EQ_I64(xmenu_count(menu), 2);
    item = XVector_At_Base(XMenu_actions(menu), 0, XAction*);
    XQ_CHECK(item == sec); /* 确实插在 before 之前，不是追加到末尾 */

    /* UTF-8 重载 + before=NULL（等价追加到末尾）。 */
    sec2 = XMenu_insertSectionIcon_2(menu, NULL,
                                     "res/icons/open.png", "打开");
    XQ_REQUIRE(sec2 != NULL);
    XQ_CHECK(XAction_isSeparator(sec2));
    XQ_CHECK(XAction_isEnabled(sec2));
    XQ_EQ_STR(xmenu_text(sec2), "打开");
    XQ_EQ_STR(xmenu_icon(sec2), "res/icons/open.png");
    XQ_EQ_I64(xmenu_count(menu), 3);
    item = XVector_At_Base(XMenu_actions(menu), 2, XAction*);
    XQ_CHECK(item == sec2);

    /* 空图标节标题不崩；NULL 菜单安全。 */
    sec = XMenu_insertSectionIcon_2(menu, first, NULL, "无图标节");
    XQ_REQUIRE(sec != NULL);
    XQ_CHECK(XAction_isSeparator(sec));
    XQ_CHECK(XAction_icon_const(sec) == NULL);
    XQ_CHECK(XMenu_insertSectionIcon(NULL, first, &icon, &text) == NULL);
    XQ_CHECK(XMenu_insertSectionIcon_2(NULL, NULL, "i", "t") == NULL);

    XClassDeinit(&text);
    XClassDeinit(&icon);
    XClassDelete((XClass*)menu);
}

/* ==================== ①-2 clear 的共享动作存活 ==================== */

/** @brief clear 销毁探针：统计动作对象被销毁的次数。 */
static int g_xmenuClearDestroyed;

static void xmenuClearDestroyedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_xmenuClearDestroyed;
}

/* clear 保留仍被其它动作容器借用的拥有动作（2026-12-10 lane
 * MAINWIN-MDI-MENU）：Qt qmenu.cpp:2216-2225 原文——
 *   `QList<QAction*> acts = actions();
 *    for (...) { removeAction(acts[i]);
 *        if (acts[i]->parent() == this &&
 *            acts[i]->d_func()->associatedObjects.isEmpty()) delete acts[i]; }`
 * 菜单拥有但**仍被工具栏/另一菜单展示**的动作必须保留，否则借用方
 * 悬垂（X 旧实现按 m_actionOwned 直接 XClassDelete）。
 * 关联计数由 XMenu/XToolBar 的动作列表 add/remove 维护
 * （XAction_add/removeAssociatedObject，对标 addAssociatedWidget）。
 * 工具栏借用时按 Qt 6.8 是**两次**登记：QToolBar 自身（qtoolbar.h:56
 * `using QWidget::addAction` → qwidget.cpp:3182-3183）与内部呈现按钮
 * （qtoolbutton.cpp:923-924 setDefaultAction → addAction），故菜单+工具栏
 * 三处登记；clear 时两处都必须归还（按钮随 removeAction 同步销毁）。 */
XQ_TEST(XMenu, clearKeepsOwnedActionStillShownElsewhere)
{
    XMenu* owner = XMenu_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, "拥有者");
    XMenu* borrower = XMenu_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL,
                                      "借用者");
    XAction* shared;

    XQ_REQUIRE(owner != NULL && borrower != NULL);
    shared = XMenu_addAction_2(owner, "共享");
    XQ_REQUIRE(shared != NULL);
    XQ_CHECK(XAction_associatedObjectCount(shared) == 1u);
    XMenu_addActionAction(borrower, shared); /* 借用（不取所有权） */
    XQ_CHECK(XAction_associatedObjectCount(shared) == 2u);

    /* 拥有者 clear：动作仍被 borrower 展示 ⇒ 保留（旧实现立即删除，
     * 借用者列表会经 destroyed 自摘成 0 项 ⇒ 下面两条断言即杀死旧行为）。 */
    XMenu_clear(owner);
    XQ_EQ_I64(xmenu_count(owner), 0);
    XQ_EQ_I64(xmenu_count(borrower), 1);
    {
        const XVector* acts = XMenu_actions(borrower);
        XQ_REQUIRE(acts != NULL);
        XQ_CHECK(XVector_At_Base(acts, 0, XAction*) == shared);
    }
    /* 存活证据：仍可读写属性（旧实现此处已是悬垂指针）。 */
    XAction_setText_2(shared, "存活");
    XQ_EQ_STR(xmenu_text(shared), "存活");

    /* 借用方 clear：外部动作只摘除、不删除。 */
    XMenu_clear(borrower);
    XQ_EQ_I64(xmenu_count(borrower), 0);
    XQ_CHECK(XAction_associatedObjectCount(shared) == 0u);
    XAction_setText_2(shared, "仍存活");
    XQ_EQ_STR(xmenu_text(shared), "仍存活");

#if XTOOLBAR_ON
    /* 同一场景换成工具栏借用：拥有者 clear 后动作存活且工具栏条目仍在。 */
    {
        XMenu* owner2 = XMenu_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL,
                                        "拥有者2");
        XToolBar* bar = XToolBar_create(NULL, 0);
        XAction* shared2;
        XQ_REQUIRE(owner2 != NULL && bar != NULL);
        shared2 = XMenu_addAction_2(owner2, "工具栏共享");
        XQ_REQUIRE(shared2 != NULL);
        XToolBar_addAction(bar, shared2); /* 借用 */
        /* 菜单 + 工具栏本体 + 工具栏内部呈现按钮 = 3 处登记（见本节头注释）。 */
        XQ_EQ_I64(XAction_associatedObjectCount(shared2), 3u);
        XMenu_clear(owner2);
        XQ_EQ_I64(XAction_associatedObjectCount(shared2), 2u); /* 菜单已摘除 */
        XQ_EQ_I64(xmenu_count(owner2), 0);
        XQ_EQ_I64(XToolBar_actionCount(bar), 1);
        XQ_CHECK(XToolBar_action(bar, 0) == shared2);
        XAction_setText_2(shared2, "工具栏存活");
        XQ_EQ_STR(xmenu_text(shared2), "工具栏存活");
        /* 工具栏 clear 只摘除借用条目（不删除动作）。 */
        XToolBar_clear(bar);
        XQ_EQ_I64(XToolBar_actionCount(bar), 0);
        XQ_EQ_I64(XAction_associatedObjectCount(shared2), 0u);
        XAction_setText_2(shared2, "工具栏仍存活");
        XQ_EQ_STR(xmenu_text(shared2), "工具栏仍存活");
        XClassDelete((XClass*)shared2);
        XClassDelete((XClass*)owner2);
        XClassDelete((XClass*)bar);
    }
#endif /* XTOOLBAR_ON */

    /* 对照（防「关联计数永不归零 ⇒ clear 永不删除」的过度保留）：
     * 独享拥有动作在 clear 时仍被销毁。 */
    {
        XMenu* soloMenu = XMenu_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL,
                                          "独占");
        XAction* solo;
        XObject* probe = XObject_create();
        XQ_REQUIRE(soloMenu != NULL && probe != NULL);
        solo = XMenu_addAction_2(soloMenu, "独占动作");
        XQ_REQUIRE(solo != NULL);
        g_xmenuClearDestroyed = 0;
        XQ_CHECK(XObject_connect((XObject*)solo,
                                 XSignal(XObject_destroyed_signal), probe,
                                 xmenuClearDestroyedSlot,
                                 XConnectionType_Direct) != NULL);
        XMenu_clear(soloMenu);
        XQ_EQ_I64(g_xmenuClearDestroyed, 1);
        XQ_EQ_I64(xmenu_count(soloMenu), 0);
        XClassDelete((XClass*)probe);
        XClassDelete((XClass*)soloMenu);
    }

    XClassDelete((XClass*)shared);
    XClassDelete((XClass*)borrower);
    XClassDelete((XClass*)owner);
}

/* ==================== ② 子菜单、几何与激活动作 ==================== */

XQ_TEST(XMenu, submenuGeometryAndActiveAction)
{
    XMenu* root = XMenu_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, "根");
    XMenu* sub;
    XAction* a1;
    XAction* a2;
    XAction* subAction;
    XRect geo1;
    XRect geo2;
    XPoint inside;
    XPoint outside;

    XQ_REQUIRE(root != NULL);
    XWidget_resize((XWidget*)root, 160, 120);

    a1 = XMenu_addAction_2(root, "一");
    a2 = XMenu_addAction_2(root, "二");
    XQ_REQUIRE(a1 != NULL && a2 != NULL);

    /* 几何：条目按索引竖向等距排布；actionAt 命中/未命中。 */
    geo1 = XMenu_actionGeometry(root, a1);
    geo2 = XMenu_actionGeometry(root, a2);
    XQ_CHECK(geo1.height > 0);
    XQ_EQ_I64(geo2.y - geo1.y, geo1.height);
    XPoint_init(&inside, geo2.x + 1, geo2.y + 1);
    XQ_CHECK(XMenu_actionAt(root, &inside) == a2);
    /* 所有条目之下（越界）→ 未命中。 */
    XPoint_init(&outside, geo2.x + 1, geo2.y + geo2.height + 100);
    XQ_CHECK(XMenu_actionAt(root, &outside) == NULL);
    /* 非成员动作 → 空矩形（Qt 同：actionGeometry 返回空 QRect）。 */
    {
        XAction* stranger = XAction_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                             NULL, "X");
        XQ_REQUIRE(stranger != NULL);
        XQ_CHECK(XMenu_actionGeometry(root, stranger).width == 0);
        XClassDelete((XClass*)stranger);
    }

    /* 子菜单：addMenu_2 建立父子关系并返回子菜单；代表动作可用
       menuInAction 反查（qmenu.cpp:1868-1873 的返回语义）。 */
    sub = XMenu_addMenu_2(root, "更多");
    XQ_REQUIRE(sub != NULL);
    XQ_CHECK(XObject_parent((XObject*)sub) == (XObject*)root);
    XQ_EQ_I64(xmenu_count(root), 3);
    {
        const XVector* list = XMenu_actions(root);
        /* 元素类型 XAction*：XVector_at_base 返回**元素槽地址**，必须按
         * XAction* 解引用（XVector_At_Base 宏封装）。此前把槽地址直接
         * 当动作指针，subAction 恒为野指针。 */
        subAction = XVector_At_Base(list, 2, XAction*);
    }
    XQ_CHECK_PTR(subAction);
    XQ_CHECK(XMenu_menuInAction(subAction) == sub);
    XQ_CHECK(XAction_menu(subAction) == sub);
    /* 对标 QMenu::addMenu(QMenu*)（qmenu.cpp:1866-1873）：加入的是子菜单
     * **自己的** menuAction（不是另建代表动作），gaps 194。 */
    XQ_CHECK(subAction == XMenu_menuAction(sub));
    /* 标题联动：子菜单 setTitle 写 menuAction 文本，父菜单条目随动。 */
    XMenu_setTitle_2(sub, "更多...");
    XQ_EQ_STR(xmenu_text(subAction), "更多...");
    /* addMenu 幂等：重复加入不新增动作。 */
    XQ_CHECK(XMenu_addMenu(root, sub) == subAction);
    XQ_EQ_I64(xmenu_count(root), 3);
    /* addMenu(NULL) 的容忍扩展：创建分隔占位（Qt 会解引用 NULL）。 */
    {
        XAction* placeholder = XMenu_addMenu(root, NULL);
        XQ_CHECK_PTR(placeholder);
        XQ_CHECK(XAction_isSeparator(placeholder));
        XClassDelete((XClass*)sub); /* 先摘掉子菜单，避免父析构再删一次 */
    }

    /* 激活/默认动作往返（qmenu.cpp:2055-2068、2171-2187）。 */
    XMenu_setActiveAction(root, a2);
    XQ_CHECK(XMenu_activeAction(root) == a2);
    XMenu_setActiveAction(root, NULL);
    XQ_CHECK(XMenu_activeAction(root) == NULL);
    XMenu_setDefaultAction(root, a1);
    XQ_CHECK(XMenu_defaultAction(root) == a1);

    /* menuAction：懒创建且缓存（QAction 归属菜单自身）。 */
    {
        XAction* own1 = XMenu_menuAction(root);
        XAction* own2 = XMenu_menuAction(root);
        XQ_CHECK_PTR(own1);
        XQ_CHECK(own1 == own2);
        XQ_EQ_STR(xmenu_text(own1), "根");
        /* setTitle 同步代表动作文本（qmenu.cpp:2230+ setTitle → menuAction）。 */
        XMenu_setTitle_2(root, "根2");
        XQ_EQ_STR(xmenu_text(XMenu_menuAction(root)), "根2");
        XQ_EQ_STR(XString_toUtf8((XString*)XMenu_title_const(root)), "根2");
    }

    XClassDelete((XClass*)root);
}

/* ============ ③ separatorsCollapsible 折叠 + popup(pos, at) 定位锚 ============ */

XQ_TEST(XMenu, separatorsCollapsibleAndPopupAnchor)
{
    XMenu* menu;
    XAction* lead;
    XAction* a;
    XAction* s1;
    XAction* s2;
    XAction* b;
    XAction* trail;
    XRect base;
    XRect ra;
    XRect rb;
    XSize hint;
    XPoint p;
    int ah;

    menu = XMenu_create();
    XQ_REQUIRE(menu != NULL);
    XWidget_resize((XWidget*)menu, 180, 200);

    /* 本机 Qt 6.8 探针（QT_QPA_PLATFORM=offscreen）布局：
     * 开头分隔条 0x0；a 占第 0 行；相邻两个分隔条只保留第一个（第二个
     * 0x0）；b 紧随；尾部分隔条 0x0（qmenu.cpp:392-403 + 487-502）。 */
    lead = XMenu_addSeparator(menu);
    a = XMenu_addAction_2(menu, "A");
    s1 = XMenu_addSeparator(menu);
    s2 = XMenu_addSeparator(menu);
    b = XMenu_addAction_2(menu, "B");
    trail = XMenu_addSeparator(menu);
    XQ_REQUIRE(lead && a && s1 && s2 && b && trail);

    XQ_CHECK(XMenu_separatorsCollapsible(menu)); /* 缺省 true */
    base = XWidget_rect((XWidget*)menu);
    ah = XMenu_actionGeometry(menu, a).height;
    XQ_CHECK(ah > 0);
    XQ_EQ_I64(XMenu_actionGeometry(menu, lead).height, 0);
    XQ_EQ_I64(XMenu_actionGeometry(menu, s2).height, 0);
    XQ_EQ_I64(XMenu_actionGeometry(menu, trail).height, 0);
    ra = XMenu_actionGeometry(menu, a);
    rb = XMenu_actionGeometry(menu, b);
    XQ_EQ_I64(ra.y, base.y);
    XQ_EQ_I64(XMenu_actionGeometry(menu, s1).y, ra.y + ah);
    XQ_EQ_I64(rb.y, ra.y + 2 * ah); /* 折叠后 b 只隔「a+第一个分隔条」两行 */
    hint = XWidget_sizeHint_base((const XWidget*)menu);
    XQ_EQ_I64(hint.height, 3 * ah); /* 3 个可见行 */

    /* 命中按视觉行反查：b 的行返回 b，被折叠的 s2 没有独立命中行。 */
    {
        XPoint hit;
        XPoint_init(&hit, rb.x + 2, rb.y + ah / 2);
        XQ_CHECK(XMenu_actionAt(menu, &hit) == b);
    }

    /* 关闭折叠：所有分隔条各占一行（本机 Qt 6.8 探针 nocol 全为 2px 行，
     * 本库统一条目高模型）。 */
    XMenu_setSeparatorsCollapsible(menu, false);
    XQ_CHECK(!XMenu_separatorsCollapsible(menu));
    XQ_CHECK(XMenu_actionGeometry(menu, lead).height > 0);
    XQ_CHECK(XMenu_actionGeometry(menu, s1).height > 0);
    XQ_CHECK(XMenu_actionGeometry(menu, s2).height > 0);
    XQ_CHECK(XMenu_actionGeometry(menu, trail).height > 0);
    XQ_EQ_I64(XMenu_actionGeometry(menu, b).y - XMenu_actionGeometry(menu, a).y,
              3 * ah); /* a 行 1 → b 行 4 */
    XQ_EQ_I64(XWidget_sizeHint_base((const XWidget*)menu).height, 6 * ah);

    /* popup(pos, at)：at 是**定位锚**——菜单上移 at 之前各布局行高度，
     * 使该条目落在 pos（qmenu.cpp:2426-2450；本机 Qt 6.8 探针：
     * popup((100,100), second) 后菜单 y=75、第二行 y=25）。 */
    XPoint_init(&p, 120, 300);
    XMenu_popup_2(menu, &p, b);
    /* XWidget_rect 是控件局部矩形（恒 0,0,w,h，对标 QWidget::rect）；
     * 屏幕锚点要看父/全局坐标系里的 geometry（对标 QWidget::geometry）。 */
    XQ_EQ_I64(XWidget_geometry((XWidget*)menu).y, 300 - 4 * ah);
    /* popup 不改高亮（Qt 同：activeAction 仍为 null）。 */
    XQ_CHECK(XMenu_activeAction(menu) == NULL);
    XWidget_hide((XWidget*)menu);

    /* at 为 NULL → 原位弹出；不在菜单内的 at 同（不偏移）。 */
    XMenu_popup_2(menu, &p, NULL);
    XQ_EQ_I64(XWidget_geometry((XWidget*)menu).y, 300);
    XWidget_hide((XWidget*)menu);

    XClassDelete((XClass*)menu);
}

/* ============ ④ exec(pos, at) 阻塞至关闭（P0-15 前置 XMenu_exec_2） ============ */

XQ_TEST(XMenu, execPositionalBlocksUntilClose)
{
    XMenu* menu;
    XAction* a1;
    XPoint p;
    XAction* result;
    XRect geo;

    menu = XMenu_create();
    XQ_REQUIRE(menu != NULL);
    a1 = XMenu_addAction_2(menu, "打开");
    XQ_REQUIRE(a1 != NULL);
    XPoint_init(&p, 40, 60);

    /* exec 的阻塞循环须有人收口（P0-15 风险栏：「无人关闭菜单的环境会
       永久挂住」）——无应用实例的宿主不跑本段，避免挂死。 */
    if (!XCoreApplication_instance()) {
        XClassDelete((XClass*)menu);
        return;
    }

    /* 预投递 HIDE（postEvent 接管所有权）：exec_2 的阻塞循环内被派发 →
       VXMenu_hideEvent → xmenu_close → 循环退出，阻塞语义达成。 */
    {
        XEvent* closeEvt = XEvent_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                            XEVENT_TYPE_HIDE);
        XQ_REQUIRE(closeEvt != NULL);
        XCoreApplication_postEvent((XObject*)menu, closeEvt, 0);
    }
    result = XMenu_exec_2(menu, &p, NULL);
    XQ_CHECK(result == NULL);           /* 关闭未选择 → NULL */
    XQ_CHECK(!menu->m_popupActive);     /* 阻塞至菜单关闭才返回 */
    /* exec_2 → popup_2(pos, at)：落点与 popup_2 同源（对标
       exec(const QPoint&, QAction*) 的 popup(p, at) 前置）。 */
    geo = XWidget_geometry((XWidget*)menu);
    XQ_EQ_I64(geo.x, 40);
    XQ_EQ_I64(geo.y, 60);

    XClassDelete((XClass*)menu);
}

/* ====== ⑤ 图标列几何 + icon/menuAction 镜像 + defaultAction + 提示位 ====== */

XQ_TEST(XMenu, iconColumnAndMenuActionMirror)
{
    XMenu* menu;
    XAction* a1;
    XAction* a2;
    XSize hintPlain;
    XSize hintIcon;

    menu = XMenu_create();
    XQ_REQUIRE(menu != NULL);
    a1 = XMenu_addAction_2(menu, "打开");
    a2 = XMenu_addAction_2(menu, "保存");
    XQ_REQUIRE(a1 != NULL && a2 != NULL);

    /* P3-18③ 基线：无「菜单中可见」图标 → 图标列 0。 */
    hintPlain = XWidget_sizeHint_base((const XWidget*)menu);
    XQ_CHECK(hintPlain.width > 0);

    /* P3-18①/P3-19：setIcon 写 menuAction（qmenu.cpp:1112-1115），getter
       以 menuAction 为准（qmenu.cpp:1107-1110）。 */
    XMenu_setIcon_2(menu, "res/icons/open.png");
    XQ_EQ_STR(XString_toUtf8((XString*)XMenu_icon(menu)),
              "res/icons/open.png");
    {
        const XString* mirror = XAction_icon_const(XMenu_menuAction(menu));
        XQ_CHECK(mirror != NULL);
        XQ_EQ_STR(XString_toUtf8((XString*)mirror), "res/icons/open.png");
    }
    /* 外部直接写 menuAction 的图标同样可见（Qt 同口径）。 */
    XAction_setIcon_2(XMenu_menuAction(menu), "res/icons/other.png");
    XQ_EQ_STR(XString_toUtf8((XString*)XMenu_icon(menu)),
              "res/icons/other.png");

    /* P3-18③：条目带「菜单中可见」图标 → 整列右移 16+4=20
       （qmenu.cpp:376-380 的 icone+4 口径）。 */
    XAction_setIconVisibleInMenu(a1, true);
    XAction_setIcon_2(a1, "res/icons/open.png");
    hintIcon = XWidget_sizeHint_base((const XWidget*)menu);
    XQ_EQ_I64(hintIcon.width - hintPlain.width, 20);
    /* 门控：iconVisibleInMenu 关闭不占列（台账 P3-18 定案）。 */
    XAction_setIconVisibleInMenu(a1, false);
    XQ_EQ_I64(XWidget_sizeHint_base((const XWidget*)menu).width, hintPlain.width);
    /* 图标清空 → 列消失。 */
    XAction_setIconVisibleInMenu(a1, true);
    XAction_setIcon_2(a1, NULL);
    XQ_EQ_I64(XWidget_sizeHint_base((const XWidget*)menu).width, hintPlain.width);

    /* setter 清图标（NULL）同步 menuAction，getter 归一为 NULL。 */
    XMenu_setIcon_2(menu, NULL);
    XQ_CHECK(XMenu_icon(menu) == NULL);
    {
        const XString* mirror = XAction_icon_const(XMenu_menuAction(menu));
        XQ_CHECK(mirror == NULL || XString_length_base(mirror) == 0);
    }

    /* P3-16/P3-17：defaultAction 往返（视觉线索=粗体由绘制层消费：
       样式层 CE_MenuItem 读 m_menuItemType 为 B2 串行项；setter 变更
       即触发重绘）。 */
    XMenu_setDefaultAction(menu, a2);
    XQ_CHECK(XMenu_defaultAction(menu) == a2);
    XMenu_setDefaultAction(menu, NULL);
    XQ_CHECK(XMenu_defaultAction(menu) == NULL);

    /* P3-20/P3-21：toolTipsVisible 往返（消费路径为条目悬停驱动，
       Qt 走 ToolTip 事件的口径差异见 XMenu_setToolTipsVisible @details）。 */
    XMenu_setToolTipsVisible(menu, true);
    XQ_CHECK(XMenu_toolTipsVisible(menu));
    XMenu_setToolTipsVisible(menu, false);
    XQ_CHECK(!XMenu_toolTipsVisible(menu));

    XClassDelete((XClass*)menu);
}

/* ====== ⑥ NoMouseReplay：枚举落位 + 弹出清残留 + release 见置位忽略 ====== */

XQ_TEST(XMenu, noMouseReplayAttributeContract)
{
    XMenu* menu;
    XAction* a1;
    XRect geo1;
    XPoint relPos;
    XMouseEvent rel;
    XPoint p;

    menu = XMenu_create();
    XQ_REQUIRE(menu != NULL);
    a1 = XMenu_addAction_2(menu, "打开");
    XQ_REQUIRE(a1 != NULL);

    /* P3-22 枚举落位契约：镜像本机 Qt 6.8.3 qnamespace.h:321 的
       WA_NoMouseReplay = 54（整改台账原文记 19 系笔误，按源码修正）。 */
    XQ_EQ_I64((int)XWidgetAttribute_NoMouseReplay, 54);

    /* 卫生位：重新弹出清掉上一轮残留的置位（新的一轮点击序）。 */
    XWidget_setAttribute((XWidget*)menu, XWidgetAttribute_NoMouseReplay,
                         true);
    XQ_CHECK(XWidget_testAttribute((XWidget*)menu,
                                   XWidgetAttribute_NoMouseReplay));
    XPoint_init(&p, 100, 200);
    XMenu_popup(menu, &p);
    XQ_CHECK(!XWidget_testAttribute((XWidget*)menu,
                                    XWidgetAttribute_NoMouseReplay));

    /* release 见置位即忽略（不触发动作、不关菜单）并清位——台账 P3-22
       的 X 侧承载（Qt 由内核在收到新鼠标事件时清位）。 */
    geo1 = XMenu_actionGeometry(menu, a1);
    XPoint_init(&relPos, geo1.x + 2, geo1.y + 2);
    XMouseEvent_init(&rel, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                     XMouseButton_LeftButton, XKeyboardModifier_NoModifier,
                     relPos);
    XWidget_setAttribute((XWidget*)menu, XWidgetAttribute_NoMouseReplay,
                         true);
    XQ_CHECK(XCoreApplication_sendEvent((XObject*)menu, (XEvent*)&rel));
    XQ_CHECK(menu->m_popupActive);      /* 忽略：未关闭 */
    XQ_CHECK(menu->m_execResult == NULL);   /* 忽略：未触发 */
    XQ_CHECK(!XWidget_testAttribute((XWidget*)menu,
                                    XWidgetAttribute_NoMouseReplay));

    /* 清位后的同点 release 正常触发 + 关闭。 */
    XMouseEvent_init(&rel, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                     XMouseButton_LeftButton, XKeyboardModifier_NoModifier,
                     relPos);
    XQ_CHECK(XCoreApplication_sendEvent((XObject*)menu, (XEvent*)&rel));
    XQ_CHECK(menu->m_execResult == a1);
    XQ_CHECK(!menu->m_popupActive);

    XClassDelete((XClass*)menu);
}

/* ============ ⑦ 悬停高亮局部刷新：只标脏旧/新 actionRect（2026-11-22） ============ */

/**
 * 对齐依据（Qt 6.8.3 qmenu.cpp:725-726 + :742）：
 *   QMenuPrivate::setCurrentAction 先对旧 currentAction 调
 *   `q->update(actionRect(currentAction))`，写 currentAction 后再对新高亮
 *   动作 `q->update(actionRect(action))`——悬停换条目只重绘**两条**，
 *   绝不整菜单 update。对应 X 侧 XMenu_setActiveAction 由整块
 *   XWidget_update 改为 XMenu_actionGeometry 旧/新两矩形 updateRect。
 *
 * 脏区断言口径：XWidget_addDirtyRegion 把控件局部矩形并入顶层脏区
 * （无父且 Popup ⇒ 顶层即菜单自己，坐标即局部坐标）；隐藏控件的
 * update 是空操作（对齐 Qt 6.8 qwidget.cpp:11303 `!q->isVisible()` 早退，
 * XWidget_addDirtyRegion 同闸）⇒ 先 XWidget_show 再断言，与
 * XGraphicsEffectAlignTest.updateMarksSourceRect 同款。
 * 结构面（如 setSeparatorsCollapsible 折叠重排）必须仍整块 update——
 * 本用例末尾用「整幅两角都在脏区」反向锁定，防止局部刷新改过头。
 */
XQ_TEST(XMenu, activeActionPartialRepaint)
{
    XMenu* menu = XMenu_create();
    XWidget* widget;
    XAction* a1;
    XAction* a2;
    XAction* a3;
    XRect r1;
    XRect r2;
    XRect r3;
    XPoint pos;
    XMouseEvent move;

    XQ_REQUIRE(menu != NULL);
    XWidget_resize((XWidget*)menu, 180, 120);
    a1 = XMenu_addAction_2(menu, "一");
    a2 = XMenu_addAction_2(menu, "二");
    a3 = XMenu_addAction_2(menu, "三");
    XQ_REQUIRE(a1 != NULL && a2 != NULL && a3 != NULL);
    r1 = XMenu_actionGeometry(menu, a1);
    r2 = XMenu_actionGeometry(menu, a2);
    r3 = XMenu_actionGeometry(menu, a3);
    XQ_REQUIRE(r1.height > 0 && r2.height > 0 && r3.height > 0);
    widget = (XWidget*)menu;
    XWidget_show(widget); /* 可见性闸：隐藏控件的 update 不入脏区。 */

    /* 空 → a1：只有 a1 行进脏区；a2/a3 行不得进（旧实现整菜单 update
       会把三点全标脏）。 */
    XRegion_clear(&widget->m_dirty);
    XMenu_setActiveAction(menu, a1);
    XQ_CHECK_MSG(XRegion_contains(&widget->m_dirty, r1.x + 1, r1.y + 1),
                 "新高亮条目 a1 必须标脏");
    XQ_CHECK_MSG(!XRegion_contains(&widget->m_dirty, r2.x + 1, r2.y + 1),
                 "未变化条目 a2 不得标脏（整菜单 update 回归）");
    XQ_CHECK_MSG(!XRegion_contains(&widget->m_dirty, r3.x + 1, r3.y + 1),
                 "未变化条目 a3 不得标脏（整菜单 update 回归）");

    /* a1 → a2：旧 actionRect + 新 actionRect（qmenu.cpp:725-726 + :742）。 */
    XRegion_clear(&widget->m_dirty);
    XMenu_setActiveAction(menu, a2);
    XQ_CHECK_MSG(XRegion_contains(&widget->m_dirty, r1.x + 1, r1.y + 1),
                 "旧高亮条目 a1 必须标脏（失去高亮）");
    XQ_CHECK_MSG(XRegion_contains(&widget->m_dirty, r2.x + 1, r2.y + 1),
                 "新高亮条目 a2 必须标脏");
    XQ_CHECK_MSG(!XRegion_contains(&widget->m_dirty, r3.x + 1, r3.y + 1),
                 "未变化条目 a3 不得标脏");

    /* a2 → NULL（移出菜单）：只旧行。 */
    XRegion_clear(&widget->m_dirty);
    XMenu_setActiveAction(menu, NULL);
    XQ_CHECK_MSG(XRegion_contains(&widget->m_dirty, r2.x + 1, r2.y + 1),
                 "清除高亮时旧条目 a2 必须标脏");
    XQ_CHECK_MSG(!XRegion_contains(&widget->m_dirty, r1.x + 1, r1.y + 1),
                 "清空高亮不得波及未高亮条目 a1");
    XQ_CHECK_MSG(!XRegion_contains(&widget->m_dirty, r3.x + 1, r3.y + 1),
                 "清空高亮不得波及未高亮条目 a3");

    /* 同值早退：再清一次不产生任何脏区（对齐 Qt setCurrentAction 的
       `currentAction == action && popup == popupState` 早退）。 */
    XRegion_clear(&widget->m_dirty);
    XMenu_setActiveAction(menu, NULL);
    XQ_CHECK_MSG(XRegion_isEmpty(&widget->m_dirty),
                 "同值 setActiveAction 必须零标脏");

    /* 悬停路径（mouseMove → XMenu_setActiveAction）：移入 a1 只标新行；
       再移入 a2 标旧+新。 */
    XRegion_clear(&widget->m_dirty);
    XPoint_init(&pos, r1.x + 2, r1.y + r1.height / 2);
    XMouseEvent_init(&move, XEVENT_TYPE_MOUSE_MOVE,
                     XMouseButton_NoButton, XKeyboardModifier_NoModifier, pos);
    (void)XCoreApplication_sendEvent((XObject*)menu, (XEvent*)&move);
    XQ_CHECK_MSG(XRegion_contains(&widget->m_dirty, r1.x + 1, r1.y + 1),
                 "mouseMove 移入 a1 必须标脏 a1 行");
    XQ_CHECK_MSG(!XRegion_contains(&widget->m_dirty, r2.x + 1, r2.y + 1),
                 "mouseMove 移入 a1 不得标脏 a2 行");
    XRegion_clear(&widget->m_dirty);
    XPoint_init(&pos, r2.x + 2, r2.y + r2.height / 2);
    XMouseEvent_init(&move, XEVENT_TYPE_MOUSE_MOVE,
                     XMouseButton_NoButton, XKeyboardModifier_NoModifier, pos);
    (void)XCoreApplication_sendEvent((XObject*)menu, (XEvent*)&move);
    XQ_CHECK_MSG(XRegion_contains(&widget->m_dirty, r1.x + 1, r1.y + 1),
                 "mouseMove 换条目必须标脏旧行 a1");
    XQ_CHECK_MSG(XRegion_contains(&widget->m_dirty, r2.x + 1, r2.y + 1),
                 "mouseMove 换条目必须标脏新行 a2");
    XQ_CHECK_MSG(!XRegion_contains(&widget->m_dirty, r3.x + 1, r3.y + 1),
                 "mouseMove 换条目不得标脏无关行 a3");

    /* 结构面保留整块 update：折叠开关改变全菜单重排，必须整幅标脏
       （两角都命中）——局部刷新不得蔓延到结构性路径。 */
    XRegion_clear(&widget->m_dirty);
    XMenu_setSeparatorsCollapsible(menu, false);
    XQ_CHECK_MSG(XRegion_contains(&widget->m_dirty, 0, 0),
                 "结构面变化必须整块标脏（左上角）");
    XQ_CHECK_MSG(XRegion_contains(&widget->m_dirty, 179, 119),
                 "结构面变化必须整块标脏（右下角）");

    XWidget_hide(widget);
    XClassDelete((XClass*)menu);
}

/* ====== ⑧ setTearOffEnabled 可见时 resize(sizeHint)（2026-11-22） ====== */

/**
 * 对齐依据（Qt 6.8.3 qmenu.cpp:2083-2096 原文）：
 *   if (d->tearoff == b) return;            // 同值早退
 *   if (!b) hideTearOffMenu();
 *   d->tearoff = b;
 *   d->itemsDirty = true;
 *   if (isVisible()) resize(sizeHint());    // 可见中**真 resize**
 * 撕离条带（QStyle::PM_MenuTearoffHeight 缺省 10）令 sizeHint 长高；XMenu
 * 是 Popup 顶层窗、无父布局代劳 ⇒ 只 updateGeometry/update 时窗口不长高，
 * 末行被挤出窗口/被裁（旧实现）。本用例：先 show 再 setTearOffEnabled，
 * 断言窗高 = 新 sizeHint = 旧高 + 10。
 */
XQ_TEST(XMenu, tearOffResizeWhileVisible)
{
    XMenu* menu = XMenu_create();
    XWidget* widget;
    XSize hint0;
    XSize hint1;
    int hBefore;

    XQ_REQUIRE(menu != NULL);
    XQ_REQUIRE(XMenu_addAction_2(menu, "一") != NULL);
    XQ_REQUIRE(XMenu_addAction_2(menu, "二") != NULL);
    widget = (XWidget*)menu;

    /* 基线：先按「无条带」的 sizeHint 定尺并显示。 */
    hint0 = XWidget_sizeHint_base((const XWidget*)widget);
    XQ_REQUIRE(hint0.width > 0 && hint0.height > 0);
    XWidget_resize(widget, hint0.width, hint0.height);
    XWidget_show(widget);
    XQ_REQUIRE(XWidget_isVisible((const XWidget*)widget));
    hBefore = XWidget_height(widget);
    XQ_EQ_I64(hBefore, hint0.height);

    /* 可见中启用：resize 到含 10px 条带的 sizeHint ⇒ 窗口真长高。 */
    XMenu_setTearOffEnabled(menu, true);
    XQ_CHECK(XMenu_isTearOffEnabled(menu));
    hint1 = XWidget_sizeHint_base((const XWidget*)widget);
    XQ_EQ_I64(hint1.height, hBefore + 10); /* XMENU_TEAROFF_HEIGHT */
    XQ_EQ_I64(XWidget_height(widget), hint1.height);

    /* 关闭撕离：qmenu.cpp:2093-2094 的 `if (isVisible()) resize(sizeHint())`
     * 在启用/关闭两分支都执行（不在 `if (b)` 内）⇒ 可见中关闭也按新
     * sizeHint（无条带）收缩回旧高。 */
    XMenu_setTearOffEnabled(menu, false);
    XQ_CHECK(!XMenu_isTearOffEnabled(menu));
    XQ_EQ_I64(XWidget_height(widget), hint0.height);

    /* 隐藏中启用：不重定尺（Qt `if (isVisible())` 闸）——手动尺寸保持。 */
    XWidget_hide(widget);
    XWidget_resize(widget, hint0.width, 60);
    XMenu_setTearOffEnabled(menu, true);
    XQ_EQ_I64(XWidget_height(widget), 60);

    XClassDelete((XClass*)menu);
}

/* ====== ⑨ 平台菜单后端（QPA 镜像：真实对象 + 继承关系 + 真同步 + 真释放） ====== */
/**
 * 对齐依据：Qt 6.8 qmenu.cpp:3720-3732（platformMenu/setPlatformMenu）、
 * :182-188（createPlatformMenu）、:204-215（syncPlatformMenu），以及
 * qpa/qplatformmenu.h 的 `class QPlatformMenu : public QObject`、
 * `class QPlatformMenuItem : public QObject`（XObject 派生继承关系）。
 *
 * 本用例锁四条真实语义（非假对象/空壳）：
 *  ① XPlatformMenu/XPlatformMenuItem 是 XObject 派生的真实对象（继承关系）；
 *  ② setPlatformMenu 后 getter 非空、类型正确，XMenu 取得所有权；
 *  ③ 增删 action 后平台菜单项真同步（数量 + 文本 + tag + 分隔条）；
 *  ④ delete XMenu 后平台菜单被释放（存活表可观测）。
 */
XQ_TEST(XMenu, platformMenuBackendObject)
{
    XMenu* menu;
    XPlatformMenu* pm;
    XPlatformMenuItem* item;
    XAction* a1;
    XAction* a2;

    /* ---- 缺省：未挂后端 ---- */
    menu = XMenu_create();
    XQ_REQUIRE(menu != NULL);
    XQ_CHECK(XMenu_platformMenu(menu) == NULL);
    XQ_CHECK(XMenu_platformMenu_typed(menu) == NULL);

    /* ---- ① 真实对象 + XObject 派生的继承关系 ---- */
    pm = XPlatformMenu_create();
    XQ_REQUIRE(pm != NULL);
    XQ_CHECK(XPlatformMenu_isLive(pm));                 /* 创建即可观测 */
    XQ_EQ_STR(XObject_className((const XObject*)pm), "XPlatformMenu");
    XQ_CHECK(XObject_inherits((const XObject*)pm, "XObject"));
    XQ_CHECK(XObject_isA_class((const XObject*)pm, XObject_class_init()));
    XQ_CHECK(!XObject_inherits((const XObject*)pm, "XWidget")); /* 非控件 */
    /* 菜单项同样是 XObject 派生（对齐 QPlatformMenuItem : QObject）。 */
    item = XPlatformMenu_createItem(pm);
    XQ_REQUIRE(item != NULL);
    XQ_CHECK(XObject_inherits((const XObject*)item, "XObject"));
    XQ_EQ_STR(XObject_className((const XObject*)item), "XPlatformMenuItem");
    XPlatformMenu_clearItems(pm); /* 清掉单独创建的项，下面同步会重建 */
    XQ_EQ_SIZE(XPlatformMenu_itemCount(pm), 0);

    /* ---- ② setPlatformMenu：getter 非空、类型正确、菜单级可见性真实 ---- */
    XPlatformMenu_setVisible(pm, false);
    XQ_CHECK(!XPlatformMenu_isVisible(pm));
    XPlatformMenu_setVisible(pm, true);
    XQ_CHECK(XPlatformMenu_isVisible(pm));

    XMenu_setPlatformMenu(menu, (void*)pm);
    XQ_CHECK(XMenu_platformMenu(menu) == (void*)pm);
    XQ_CHECK(XMenu_platformMenu_typed(menu) == pm);
    /* 空动作表 → 同步后平台菜单项数为 0。 */
    XQ_EQ_SIZE(XPlatformMenu_itemCount(pm), 0);

    /* ---- ③ 真同步：增删 action 后平台菜单项数/文本/tag/分隔条跟随 ---- */
    a1 = XMenu_addAction_2(menu, "打开");
    XQ_REQUIRE(a1 != NULL);
    XQ_EQ_SIZE(XPlatformMenu_itemCount(pm), 1);
    item = XPlatformMenu_itemAt(pm, 0);
    XQ_REQUIRE(item != NULL);
    XQ_EQ_STR(XString_toUtf8((XString*)XPlatformMenuItem_text_const(item)),
              "打开");
    XQ_CHECK(XPlatformMenuItem_tag(item) == (void*)a1);
    XQ_CHECK(XPlatformMenuItem_isVisible(item));
    XQ_CHECK(XPlatformMenuItem_isEnabled(item));
    XQ_CHECK(!XPlatformMenuItem_isSeparator(item));

    a2 = XMenu_addSeparator(menu);
    XQ_REQUIRE(a2 != NULL);
    XQ_EQ_SIZE(XPlatformMenu_itemCount(pm), 2);
    item = XPlatformMenu_itemAt(pm, 1);
    XQ_REQUIRE(item != NULL);
    XQ_CHECK(XPlatformMenuItem_isSeparator(item)); /* 分隔条状态真同步 */

    XMenu_removeAction(menu, a1);
    XQ_EQ_SIZE(XPlatformMenu_itemCount(pm), 1);
    /* removeAction 是借用语义（不释放动作）：测试自管其生命周期，
     * 否则对齐底座的零泄漏门会判红。 */
    XClassDelete((XClass*)a1);
    XMenu_clear(menu);
    XQ_EQ_SIZE(XPlatformMenu_itemCount(pm), 0);

    /* ---- ④ 所有权：delete XMenu 后平台菜单被释放（存活表可观测） ---- */
    XQ_REQUIRE(XMenu_addAction_2(menu, "退出") != NULL);
    XQ_EQ_SIZE(XPlatformMenu_itemCount(pm), 1);
    XClassDelete((XClass*)menu);
    XQ_CHECK(!XPlatformMenu_isLive(pm)); /* 析构后指针失效，不再存活 */
}

/* ====== ⑩ 勾选列宽 + 勾选指示绘制（L5903 QMenu::sizeHint 勾选列） ====== */

/**
 * 对齐依据（Qt 6.8.3）：
 *  - qmenu.cpp:371-380（updateActionRects 预扫）：
 *    `if (action->isSeparator() || !action->isVisible() ...) continue;
 *     hasCheckableItems |= action->isCheckable();` —— 菜单级旗标；
 *  - qmenu.cpp:1590-1620（initStyleOption）：menuHasCheckableItems 装
 *    选项；checkType = NotCheckable / (组互斥 ? Exclusive : NonExclusive)；
 *    checked 仅可勾选条目装 isChecked()；
 *  - qcommonstyle.cpp:4936-4962（CT_MenuItem sizeFromContents）：
 *    `if (checkable && maxpmw < 20) width += 20 - maxpmw;` —— 任一条目
 *    可勾选 ⇒ **所有**条目加宽（勾选列与图标列 20−maxIconWidth 折算：
 *    图标列 20 在位时勾选列折为 0，不叠加）；
 *  - qfusionstyle.cpp:1447-1500（CE_MenuItem 勾选分支）：checkType==
 *    Exclusive 且选中 → 实心圆点（未选中不画）；非独占 →
 *    PE_IndicatorCheckBox（未选中画空框、选中画对勾）。
 * X 侧：勾选列宽计入 sizeHint（同图标列的菜单级旗标口径）；指示随
 * XAction_isChecked 切换（点击翻转由既有 XAction_trigger 承载）。
 * 既有用例全部无勾选菜单 ⇒ 宽度不含勾选列，旧断言不受影响。
 */
XQ_TEST(XMenu, checkableColumnAndIndicator)
{
    XMenu* menu;
    XAction* a1;
    XAction* a2;
    XSize hintPlain;
    XSize hintCheck;
    XSize hintIcon;
    XActionGroup* group;
    int offMarks;
    int onMarks;

    menu = XMenu_create();
    XQ_REQUIRE(menu != NULL);
    a1 = XMenu_addAction_2(menu, "打开");
    a2 = XMenu_addAction_2(menu, "保存");
    XQ_REQUIRE(a1 != NULL && a2 != NULL);

    /* 基线：无可勾选条目 → 无勾选列。 */
    hintPlain = XWidget_sizeHint_base((const XWidget*)menu);
    XQ_CHECK(hintPlain.width > 0);

    /* 任一条目可勾选 → 菜单级旗标 ⇒ 整菜单加宽一列（qcommonstyle
     * :4957-4958 的 20−maxIconWidth，maxIconWidth=0 ⇒ 列宽 20）。 */
    XAction_setCheckable(a2, true);
    hintCheck = XWidget_sizeHint_base((const XWidget*)menu);
    XQ_EQ_I64(hintCheck.width - hintPlain.width, 20);

    /* 选中位不参与宽度（宽度只跟 checkable 旗标，Qt 同）。 */
    XAction_setChecked(a2, true);
    XQ_EQ_I64(XWidget_sizeHint_base((const XWidget*)menu).width,
              hintCheck.width);
    XAction_setChecked(a2, false);

    /* 隐藏的可勾选条目不贡献列宽（预扫 isVisible 门，qmenu.cpp:371）。 */
    XAction_setVisible(a2, false);
    XQ_EQ_I64(XWidget_sizeHint_base((const XWidget*)menu).width,
              hintPlain.width);
    XAction_setVisible(a2, true);
    XQ_EQ_I64(XWidget_sizeHint_base((const XWidget*)menu).width,
              hintCheck.width);

    /* 20−maxIconWidth 折算：图标列（20）在位时勾选列折为 0，不叠加。 */
    XAction_setIconVisibleInMenu(a1, true);
    XAction_setIcon_2(a1, "res/icons/open.png");
    hintIcon = XWidget_sizeHint_base((const XWidget*)menu);
    XQ_EQ_I64(hintIcon.width - hintPlain.width, 20); /* 只有图标列 */
    XAction_setCheckable(a1, true);
    XQ_EQ_I64(XWidget_sizeHint_base((const XWidget*)menu).width,
              hintIcon.width); /* 勾选列折算为 0：宽不叠加 */
    XAction_setCheckable(a1, false);
    XAction_setIconVisibleInMenu(a1, false);
    XAction_setIcon_2(a1, NULL);

    /* ---- 指示绘制（样式层 CE_MenuItem 勾选分支）：非独占（无组）----
     * 未选中画空框（PE_IndicatorCheckBox State_Off），选中画对勾：
     * 选中态深色像素必须多于未选中态（空框像素 > 0 且增量 > 0）。 */
    XAction_setChecked(a2, false);
    offMarks = xmenu_countCheckColumnMarks(menu, a2);
    XAction_setChecked(a2, true);
    onMarks = xmenu_countCheckColumnMarks(menu, a2);
    XQ_CHECK_MSG(offMarks > 0, "未选中勾选条目必须画空框（Fusion State_Off）");
    XQ_CHECK_MSG(onMarks > offMarks, "选中态必须出现对勾笔画（像素增多）");
    /* 选中指示跟随 isChecked：翻回未选中即回到空框口径。 */
    XAction_setChecked(a2, false);
    XQ_EQ_I64(xmenu_countCheckColumnMarks(menu, a2), offMarks);

    /* ---- 互斥组 → Exclusive 勾选类型：未选中不画、选中实心圆点 ----
     * （qfusionstyle.cpp:1476-1489：仅 On/checked/sunken 才画椭圆）。 */
    group = XActionGroup_create(NULL);
    XQ_REQUIRE(group != NULL);
    XActionGroup_addAction(group, a2);
    XAction_setChecked(a2, false);
    XQ_EQ_I64(xmenu_countCheckColumnMarks(menu, a2), 0);
    XAction_setChecked(a2, true);
    XQ_CHECK_MSG(xmenu_countCheckColumnMarks(menu, a2) > 0,
                 "Exclusive 选中必须画实心圆点");
    /* 脱组（组销毁自动置空，XAction.h m_group 契约）→ 回非独占空框。 */
    XClassDelete((XClass*)group);
    XAction_setChecked(a2, false);
    XQ_EQ_I64(xmenu_countCheckColumnMarks(menu, a2), offMarks);

    XClassDelete((XClass*)menu);
}

/* ====== ⑪ 快捷键列：sizeHint 预留 + 右对齐绘制（SP-07 2026-12-04） ====== */

/**
 * 对齐依据（Qt 6.8.3）：
 *  - qmenu.cpp:417-426（updateActionRects 预扫）：每条目取
 *    `action->shortcut().toString(NativeText)` 的文本宽，`tabWidth` 取最大值；
 *  - qmenu.cpp:456：`max_column_width += tabWidth` —— 快捷键列直接加进
 *    菜单列宽；:405 的 initStyleOption 早于 :419/:425 的累计 ⇒ 每条只拿到
 *    「上一条为止」的 partial reservedShortcutWidth（顺序相关的逐条加宽）；
 *  - qmenu.cpp:1634-1644（initStyleOption）：`textAndAccel` 追加 `\t` +
 *    快捷键文本、`reservedShortcutWidth = tabWidth`；
 *  - qfusionstyle.cpp:1567-1589（CE_MenuItem）：文本矩形宽度扣除
 *    reservedShortcutWidth，快捷键文本画在文本区右侧的预留列；:1605-1607
 *    标题用 ElideMiddle 截断；:1548-1551/:1589 快捷键与标题同一 pen
 *    （选中 HighlightedText / 否则 WindowText）。
 * X 侧形状差异：XAction 只存快捷键**显示文本**（QKeySequence→UTF-8，
 * 见 XAction.h 头注「SP-07」），本用例锁显示面（列宽/绘制），激活不在本行。
 */

/** @brief 离屏渲染整幅菜单，统计某条目行 [x0, x1) 内的像素数。
 *  @param light true 统计亮像素（红通道 >200），false 统计暗像素（<200）。
 *  @return 像素数；渲染失败返回 -1。 */
static int xmenu_countRowPixels(const XMenu* menu, const XAction* action,
                                int x0, int x1, bool light)
{
    XRect cell;
    XImage image;
    XPainter painter;
    int width;
    int height;
    int count = 0;
    int x;
    int y;

    if (!menu || !action)
        return -1;
    cell = XMenu_actionGeometry(menu, (XAction*)action);
    width = XWidget_width((const XWidget*)menu);
    height = XWidget_height((const XWidget*)menu);
    if (cell.height <= 0 || width <= 0 || height <= 0)
        return -1;
    if (x0 < 0)
        x0 = 0;
    if (x1 > width)
        x1 = width;
    if (x1 <= x0)
        return 0;
    XMemset(&image, 0, sizeof(image));
    XImage_init_ex(&image, width, height, XImageFormat_ARGB32);
    XImage_fill(&image, 0xFFF0F0F0u);
    XPainter_init(&painter, NULL);
    if (!XPainter_begin_image(&painter, &image)) {
        XPainter_deinit(&painter);
        XClassDeinit(&image);
        return -1;
    }
    XMenu_drawContents((XMenu*)menu, &painter);
    XPainter_end(&painter);
    XPainter_deinit(&painter);
    for (y = cell.y + 1; y < cell.y + cell.height - 1; ++y)
        for (x = x0; x < x1; ++x) {
            uint32_t p = XImage_pixel(&image, x, y);
            uint32_t red = (p >> 16) & 0xffu;
            if (light ? (red > 200u) : (red < 200u))
                ++count;
        }
    XClassDeinit(&image);
    return count;
}

/** @brief 统计快捷键预留列内的笔画像素（右缘 = 宽 - 18，与 XMenu.c 同源）。 */
static int xmenu_countShortcutPixels(const XMenu* menu, const XAction* action,
                                     const char* utf8, bool light)
{
    XFont font;
    int textW;
    int width;
    int x1;

    if (!menu || !action || !utf8 || !utf8[0])
        return -1;
    width = XWidget_width((const XWidget*)menu);
    if (width <= 0)
        return -1;
    font = XWidget_font((XWidget*)menu);
    textW = XPainter_textWidth(&font, utf8);
    XClassDeinit(&font);
    if (textW <= 0)
        return -1;
    x1 = width - 18;
    return xmenu_countRowPixels(menu, action, x1 - textW, x1, light);
}

/** @brief 两整数取大（测试期望公式用）。 */
static int xmenu_maxInt(int a, int b)
{
    return a > b ? a : b;
}

XQ_TEST(XMenu, shortcutColumn)
{
    XMenu* menu;
    XAction* a1;
    XAction* a2;
    XSize hintPlain;
    XSize hintCtrlS;
    XSize hintLong;
    XFont font;
    int wCtrlS;
    int wLong;
    int wCtrlM;
    int t1;
    int t2;

    menu = XMenu_create();
    XQ_REQUIRE(menu != NULL);
    a1 = XMenu_addAction_2(menu, "打开");
    a2 = XMenu_addAction_2(menu, "保存");
    XQ_REQUIRE(a1 != NULL && a2 != NULL);
    /* SP-07②：独立菜单按 Qt `QMenuPrivate::isContextMenu()`（qmenu.cpp:
     * 324-330，topCausedWidget 非 QMenuBar ⇒ 上下文菜单）的缺省口径是
     * **上下文菜单**；XAction 的 `shortcutVisibleInContextMenu` 缺省已改
     * true（[L5909-B3-CLOSE ①] 对齐 Qt：qaction.cpp:1291-1298 未设位回读
     * !AA_DontShowShortcutsInContextMenus、qplatformtheme.cpp 缺省表 =
     * true）⇒ 本用例的显式 set(true) 保留为「与缺省同值」的自述门（同值
     * 早退不发 changed），显式声明不依赖缺省，防缺省口径再变。 */
    XAction_setShortcutVisibleInContextMenu(a1, true);
    XAction_setShortcutVisibleInContextMenu(a2, true);

    font = XWidget_font((XWidget*)menu);
    wCtrlS = XPainter_textWidth(&font, "Ctrl+S");
    wLong = XPainter_textWidth(&font, "Ctrl+Shift+Enter");
    wCtrlM = XPainter_textWidth(&font, "Ctrl+M");
    t1 = XPainter_textWidth(&font, "打开");
    t2 = XPainter_textWidth(&font, "保存");
    XQ_CHECK(wCtrlS > 0);
    XQ_CHECK(wLong > wCtrlS);
    XQ_CHECK(wCtrlM > 16);
    XQ_CHECK(t1 > 0 && t2 > 0);

    /* 基线：无快捷键 → 不含快捷键列。 */
    hintPlain = XWidget_sizeHint_base((const XWidget*)menu);
    XQ_EQ_I64(hintPlain.width, xmenu_maxInt(t1, t2) + 24);

    /* 一项设置 'Ctrl+S'：sizeHint 宽增加 = 菜单字体实测的快捷键文本宽
     * （qmenu.cpp:417-426 的 tabWidth + :456 的整列加宽）；高度不变。 */
    XAction_setShortcutText_utf8(a1, "Ctrl+S");
    {
        XString* copy = XAction_shortcutText(a1);
        XQ_REQUIRE(copy != NULL);
        XQ_EQ_STR(XString_toUtf8(copy), "Ctrl+S");
        XClassDelete((XClass*)copy);
    }
    XQ_EQ_STR(XString_toUtf8((XString*)XAction_shortcutText_const(a1)),
              "Ctrl+S");
    hintCtrlS = XWidget_sizeHint_base((const XWidget*)menu);
    XQ_EQ_I64(hintCtrlS.width - hintPlain.width, wCtrlS);
    XQ_EQ_I64(hintCtrlS.width, xmenu_maxInt(t1, t2) + wCtrlS + 24);
    XQ_EQ_I64(hintCtrlS.height, hintPlain.height);

    /* 两项不同长度取最宽；且 Qt 的 per-item partial reservedShortcutWidth
     * 使第二条（已有累计 wCtrlS）加宽 = t2 + wCtrlS（qmenu.cpp:405 早于
     * :419/:425 的累计），最后整列再加 wLong（:456）。 */
    XAction_setShortcutText_utf8(a2, "Ctrl+Shift+Enter");
    hintLong = XWidget_sizeHint_base((const XWidget*)menu);
    XQ_EQ_I64(hintLong.width,
              xmenu_maxInt(t1, t2 + wCtrlS) + wLong + 24);
    XQ_CHECK(hintLong.width > hintCtrlS.width);

    /* 隐藏条目的快捷键不贡献列宽（预扫 isVisible 门，qmenu.cpp:394-397）。 */
    XAction_setVisible(a2, false);
    XQ_EQ_I64(XWidget_sizeHint_base((const XWidget*)menu).width,
              hintCtrlS.width);
    XAction_setVisible(a2, true);

    /* 清空较长者 → 回落到剩余最宽者；全部清空 → 回落基线。 */
    XAction_setShortcutText_utf8(a2, NULL);
    XQ_EQ_I64(XWidget_sizeHint_base((const XWidget*)menu).width,
              hintCtrlS.width);
    XAction_setShortcutText_utf8(a1, "");
    XQ_EQ_I64(XWidget_sizeHint_base((const XWidget*)menu).width,
              hintPlain.width);

    /* 绘制面：快捷键文本右对齐画在预留列内（非空有笔画、清空后无笔画）。
     * 先按含快捷键列的宽定尺；清空后窗口不缩（只 sizeHint 回落——回落
     * 断言已在上面），预留列区域必须恢复为纯背景。 */
    XAction_setShortcutText_utf8(a1, "Ctrl+S");
    hintCtrlS = XWidget_sizeHint_base((const XWidget*)menu);
    XWidget_resize((XWidget*)menu, hintCtrlS.width, hintCtrlS.height);
    XQ_CHECK_MSG(xmenu_countShortcutPixels(menu, a1, "Ctrl+S", false) > 0,
                 "快捷键文本必须画在条目右侧预留列");
    XAction_setShortcutText_utf8(a1, NULL);
    XQ_EQ_I64(xmenu_countShortcutPixels(menu, a1, "Ctrl+S", false), 0);

    /* 子菜单条目与快捷键列「二选一」（Qt CT_MenuItem：有快捷文本不再叠
     * 箭头宽，qfusionstyle.cpp:3056-3059）⇒ 设快捷键后宽度增量 =
     * 快捷键文本宽 − 16（原箭头预留）。 */
    {
        XMenu* other = XMenu_create();
        XAction* subAct = XAction_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL,
                                            "子菜单");
        XSize hSub0;
        XSize hSub1;
        XQ_REQUIRE(other != NULL && subAct != NULL);
        XAction_setMenu(subAct, other); /* 有条目菜单 ⇒ 箭头分支。 */
        XMenu_addActionAction(menu, subAct); /* 借用注入：菜单不拥有。 */
        XAction_setShortcutVisibleInContextMenu(subAct, true);
        hSub0 = XWidget_sizeHint_base((const XWidget*)menu);
        XAction_setShortcutText_utf8(subAct, "Ctrl+M");
        hSub1 = XWidget_sizeHint_base((const XWidget*)menu);
        XQ_EQ_I64(hSub1.width - hSub0.width, wCtrlM - 16);
        XQ_EQ_I64(hSub1.height, hSub0.height);
        XMenu_removeAction(menu, subAct);
        XAction_setMenu(subAct, NULL);
        XClassDelete((XClass*)subAct);
        XClassDelete((XClass*)other);
    }

    /* Qt 的 per-item partial reservedShortcutWidth 使菜单宽随动作顺序变化
     * （qmenu.cpp:405 initStyleOption 早于 :419/:425 的累计；:456 最后整列
     * 加最终 tabWidth）。同一集合两种顺序的期望宽不同。 */
    {
        XMenu* mA = XMenu_create();
        XMenu* mB = XMenu_create();
        XAction* a;
        const char* longLabel =
            "MMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMM";
        int tS = XPainter_textWidth(&font, "B");
        int tL = XPainter_textWidth(&font, longLabel);
        int expA;
        int expB;

        XQ_REQUIRE(mA != NULL && mB != NULL);
        XQ_CHECK(tL > tS);
        /* A：短标签+短快捷键 在前，长标签+长快捷键 在后。 */
        a = XMenu_addAction_2(mA, "B");
        XQ_REQUIRE(a != NULL);
        XAction_setShortcutVisibleInContextMenu(a, true);
        XAction_setShortcutText_utf8(a, "Ctrl+S");
        a = XMenu_addAction_2(mA, longLabel);
        XQ_REQUIRE(a != NULL);
        XAction_setShortcutVisibleInContextMenu(a, true);
        XAction_setShortcutText_utf8(a, "Ctrl+Shift+Enter");
        /* B：同一集合反序（长+长 在前）。 */
        a = XMenu_addAction_2(mB, longLabel);
        XQ_REQUIRE(a != NULL);
        XAction_setShortcutVisibleInContextMenu(a, true);
        XAction_setShortcutText_utf8(a, "Ctrl+Shift+Enter");
        a = XMenu_addAction_2(mB, "B");
        XQ_REQUIRE(a != NULL);
        XAction_setShortcutVisibleInContextMenu(a, true);
        XAction_setShortcutText_utf8(a, "Ctrl+S");

        expA = xmenu_maxInt(tS, tL + wCtrlS) + wLong + 24;
        expB = xmenu_maxInt(tL, tS + wLong) + wLong + 24;
        XQ_EQ_I64(XWidget_sizeHint_base((const XWidget*)mA).width, expA);
        XQ_EQ_I64(XWidget_sizeHint_base((const XWidget*)mB).width, expB);
        XQ_CHECK_MSG(expA != expB,
                     "逐条 partial 预留必须使宽随动作顺序变化");
        XClassDelete((XClass*)mA);
        XClassDelete((XClass*)mB);
    }

    /* 窄窗（屏幕钳窄/运行期文本变长）：标题必须 ElideMiddle，不得压进
     * 快捷键预留列（qfusionstyle.cpp:1567-1569 收窄 + :1605-1607 省略）。
     * 行1 自身快捷键 'S' 比列宽（Ctrl+Shift+Enter）窄 ⇒
     * [标题区右缘, 自身快捷键左缘) 本应为纯背景。 */
#if XSTYLE_ON
    {
        XMenu* narrow = XMenu_create();
        XAction* longAct;
        XAction* wideAct;
        int wS;
        int wL;
        int width = 150;
        int gap0;
        int gap1;
        XSize hintNarrow;

        XQ_REQUIRE(narrow != NULL);
        longAct = XMenu_addAction_2(
            narrow, "MMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMM");
        wideAct = XMenu_addAction_2(narrow, "B");
        XQ_REQUIRE(longAct != NULL && wideAct != NULL);
        XAction_setShortcutVisibleInContextMenu(longAct, true);
        XAction_setShortcutVisibleInContextMenu(wideAct, true);
        XAction_setShortcutText_utf8(longAct, "S");
        XAction_setShortcutText_utf8(wideAct, "Ctrl+Shift+Enter");
        wS = XPainter_textWidth(&font, "S");
        wL = XPainter_textWidth(&font, "Ctrl+Shift+Enter");
        hintNarrow = XWidget_sizeHint_base((const XWidget*)narrow);
        XWidget_resize((XWidget*)narrow, width, hintNarrow.height);
        gap0 = width - 18 - wL; /* 标题区右缘（列左缘） */
        gap1 = width - 18 - wS; /* 行1 自身快捷键左缘 */
        XQ_CHECK_MSG(gap0 >= 0 && gap0 < gap1,
                     "窄窗用例前提：列宽 < 窗口宽-18 且自身快捷键更短");
        XQ_CHECK_MSG(xmenu_countRowPixels(narrow, longAct, gap0, gap1,
                                          false) == 0,
                     "窄窗标题必须省略，不得压进快捷键预留列");
        XQ_CHECK_MSG(xmenu_countRowPixels(narrow, longAct, gap1,
                                          width - 18, false) > 0,
                     "窄窗下行1快捷键仍必须画在预留列");
        XClassDelete((XClass*)narrow);
    }
#endif

    /* 颜色：快捷键与样式层标题同一 pen（qfusionstyle.cpp:1548-1551/:1589）
     * ——选中 HighlightedText（缺省白）、否则 WindowText；深色调色板
     * WindowText=(240,240,240)（XPalette.c:217），旧硬编码黑字在此为 0
     * 亮像素。 */
#if XSTYLE_ON && XPALETTE_ON
    {
        XCommonStyle* style = XCommonStyle_create();
        XPalette palette;
        XQ_REQUIRE(style != NULL);
        XWidget_setStyle((XWidget*)menu, (XStyle*)style);
        XAction_setShortcutText_utf8(a1, "Ctrl+S");
        hintCtrlS = XWidget_sizeHint_base((const XWidget*)menu);
        XWidget_resize((XWidget*)menu, hintCtrlS.width, hintCtrlS.height);
        /* 选中态：HighlightedText（缺省浅色调色板为白）。 */
        XMenu_setActiveAction(menu, a1);
        XQ_CHECK_MSG(xmenu_countShortcutPixels(menu, a1, "Ctrl+S", true) > 0,
                     "选中行快捷键必须用 HighlightedText");
        XMenu_setActiveAction(menu, NULL);
        /* 深色调色板未选中：WindowText 亮色。 */
        XPalette_init_dark(&palette);
        XWidget_setPalette((XWidget*)menu, &palette);
        XQ_CHECK_MSG(xmenu_countShortcutPixels(menu, a1, "Ctrl+S", true) > 0,
                     "深色方案快捷键必须用 WindowText（不可黑字落深底）");
        XPalette_init_default(&palette);
        XWidget_setPalette((XWidget*)menu, &palette);
        XAction_setShortcutText_utf8(a1, NULL);
        XWidget_setStyle((XWidget*)menu, NULL);
        XClassDelete((XClass*)style);
    }
#endif

    /* ====== ① action->text 内嵌 '\t'（SP-07 残差①，qmenu.cpp:417-420） ======
     * Qt 口径：text 含 '\t' ⇒ tab 后为快捷键显示文本、tab 前为条目标题；
     * 该分支是 updateActionRects 的 if/else-if **首支**（:417-420），显式
     * shortcut 不再附加（initStyleOption 的 `textAndAccel.indexOf('\t')
     * == -1` 门，:1636-1640）。本机 Qt 6.8.3 探针（QProxyStyle 抓
     * QStyleOptionMenuItem.text）实证：text="A\tCtrl+A" + shortcut=Ctrl+B
     * 时选项文本仍为 "A\tCtrl+A"、快捷键列画 Ctrl+A（tab 优先）。 */
    {
        XMenu* tabMenu = XMenu_create();
        XAction* tabAct;
        XSize h0;
        XSize h1;
        XSize h2;
        int advLabel;
        int advTab;

        XQ_REQUIRE(tabMenu != NULL);
        tabAct = XMenu_addAction_2(tabMenu, "A");
        XQ_REQUIRE(tabAct != NULL);
        XAction_setShortcutVisibleInContextMenu(tabAct, true);
        h0 = XWidget_sizeHint_base((const XWidget*)tabMenu);
        advLabel = XPainter_textWidth(&font, "A");
        advTab = XPainter_textWidth(&font, "Ctrl+A");
        XQ_CHECK(advLabel > 0 && advTab > 0);
        XQ_EQ_I64(h0.width, advLabel + 24);

        /* tab 后缀作快捷键列文本；tab 前仅 "A" 计正文宽。 */
        XAction_setText_2(tabAct, "A\tCtrl+A");
        h1 = XWidget_sizeHint_base((const XWidget*)tabMenu);
        XQ_EQ_I64(h1.width, advLabel + advTab + 24);
        XQ_EQ_I64(h1.height, h0.height);

        /* 显式 shortcutText 与 tab 并存：Qt 以 tab 后缀为准。 */
        XAction_setShortcutText_utf8(tabAct, "Ctrl+Shift+Enter");
        h2 = XWidget_sizeHint_base((const XWidget*)tabMenu);
        XQ_EQ_I64(h2.width, advLabel + advTab + 24);

        /* 绘制面：tab 后缀画进右侧快捷键预留列。 */
        XWidget_resize((XWidget*)tabMenu, h2.width, h2.height);
        XQ_CHECK_MSG(xmenu_countShortcutPixels(tabMenu, tabAct, "Ctrl+A",
                                               false) > 0,
                     "tab 后缀必须画进快捷键预留列");
        XClassDelete((XClass*)tabMenu);
    }

    /* ====== ② 上下文菜单门控（SP-07 残差②，qmenu.cpp:422/:1636） ======
     * Qt：显示快捷键 ⇐ `isShortcutVisibleInContextMenu() ||
     * !isContextMenu()`；isContextMenu = topCausedWidget 非 QMenuBar
     * （qmenu.cpp:324-330）。tab 内嵌分支不受该门控（:417-420 无判定）。 */
    {
        XMenu* ctx = XMenu_create();
        XAction* act;
        XSize ctxPlain;
        XSize ctxShown;
        XSize ctxTab;
        int tCopy;
        int wCtrlC;

        XQ_REQUIRE(ctx != NULL);
        act = XMenu_addAction_2(ctx, "复制");
        XQ_REQUIRE(act != NULL);
        tCopy = XPainter_textWidth(&font, "复制");
        wCtrlC = XPainter_textWidth(&font, "Ctrl+C");
        XQ_CHECK(tCopy > 0 && wCtrlC > 0);
        XAction_setShortcutText_utf8(act, "Ctrl+C");
        /* 独立菜单 = 上下文菜单；动作位缺省 true（[L5909-B3-CLOSE ①] 改齐
         * Qt：qaction.cpp:1291-1298 未设位回读
         * !AA_DontShowShortcutsInContextMenus，平台缺省表 = true）⇒
         * 缺省即显示快捷键列。 */
        ctxPlain = XWidget_sizeHint_base((const XWidget*)ctx);
        XQ_EQ_I64(ctxPlain.width, tCopy + wCtrlC + 24);
        /* 动作位显式 false ⇒ 门控隐藏（qmenu.cpp:422 表达式的
         * `!isShortcutVisibleInContextMenu() && isContextMenu()` 分支）。 */
        XAction_setShortcutVisibleInContextMenu(act, false);
        ctxPlain = XWidget_sizeHint_base((const XWidget*)ctx);
        XQ_EQ_I64(ctxPlain.width, tCopy + 24);
        /* 动作位 true ⇒ 显示（门控表达式第一项）。 */
        XAction_setShortcutVisibleInContextMenu(act, true);
        ctxShown = XWidget_sizeHint_base((const XWidget*)ctx);
        XQ_EQ_I64(ctxShown.width, tCopy + wCtrlC + 24);
        /* 回 false；换 tab 内嵌 ⇒ 不受上下文门控，仍显示。 */
        XAction_setShortcutVisibleInContextMenu(act, false);
        XAction_setShortcutText_utf8(act, NULL);
        XAction_setText_2(act, "复制\tCtrl+C");
        ctxTab = XWidget_sizeHint_base((const XWidget*)ctx);
        XQ_EQ_I64(ctxTab.width, tCopy + wCtrlC + 24);
        XAction_setText_2(act, "复制");

#if XMENUBAR_ON
        /* menubar 弹出 = 非上下文菜单：Qt 在 QMenuBarPrivate::popupAction
         * 里 `causedPopup.widget = q`（qmenubar.cpp:285-286）之后才算
         * sizeHint；菜单关闭即清（qmenu.cpp:619-622）。 */
        {
            XMenuBar* bar = XMenuBar_create(NULL, 0);
            XQ_REQUIRE(bar != NULL);
            XAction_setShortcutText_utf8(act, "Ctrl+C");
            XQ_REQUIRE(XMenuBar_addMenu(bar, ctx) != NULL);
            /* 未弹出前：与 Qt 一致仍按上下文菜单（causedPopup 未置位）。 */
            XQ_CHECK_MSG(XMenu_isContextMenu(ctx),
                         "菜单栏菜单未弹出时 Qt 仍判上下文菜单");
            XQ_EQ_I64(XWidget_sizeHint_base((const XWidget*)ctx).width,
                      tCopy + 24);
            /* 走菜单栏弹出路径：bridge 先置 causedPopup 再算 sizeHint。 */
            XAction_trigger(XMenu_menuAction(ctx));
            XQ_CHECK_MSG(!XMenu_isContextMenu(ctx),
                         "菜单栏弹出的菜单不得判为上下文菜单");
            XQ_EQ_I64(XWidget_sizeHint_base((const XWidget*)ctx).width,
                      tCopy + wCtrlC + 24);
            XWidget_hide((XWidget*)ctx); /* hideEvent → xmenu_close 清位 */
            XQ_CHECK_MSG(XMenu_isContextMenu(ctx),
                         "菜单关闭后回到上下文菜单缺省");
            XClassDelete((XClass*)bar);
        }
#endif
        XClassDelete((XClass*)ctx);
    }

    /* ====== ③ Fusion CT_MenuItem 120px 最小条宽（qfusionstyle.cpp:3087） ======
     * `newSize.setWidth(qMax<int>(newSize.width(), dpiScaled(120)))` 只在
     * QFusionStyle::sizeFromContents 的 CT_MenuItem 分支；QCommonStyle 无
     * 下限。Qt 探针（Fusion）：单条 "A" = 120、加 Ctrl+S = 154。 */
#if XSTYLE_ON
    {
        XMenu* fusionMenu = XMenu_create();
        XAction* fusionAct;
        XFusionStyle* fusion = XFusionStyle_create();
        int minCol = XStyle_dpiScaled(120, NULL);
        int advCtrlS2 = XPainter_textWidth(&font, "Ctrl+S");
        XQ_REQUIRE(fusionMenu != NULL && fusion != NULL);
        fusionAct = XMenu_addAction_2(fusionMenu, "A");
        XQ_REQUIRE(fusionAct != NULL);
        XAction_setShortcutVisibleInContextMenu(fusionAct, true);
        XWidget_setStyle((XWidget*)fusionMenu, (XStyle*)fusion);
        XQ_EQ_I64(XWidget_sizeHint_base((const XWidget*)fusionMenu).width,
                  minCol);
        XAction_setShortcutText_utf8(fusionAct, "Ctrl+S");
        XQ_EQ_I64(XWidget_sizeHint_base((const XWidget*)fusionMenu).width,
                  minCol + advCtrlS2);
        XWidget_setStyle((XWidget*)fusionMenu, NULL);
        XClassDelete((XClass*)fusion);
        XClassDelete((XClass*)fusionMenu);
    }
    /* 非 Fusion（缺省 XCommonStyle）不套 120px 下限。 */
    XQ_CHECK(hintPlain.width < XStyle_dpiScaled(120, NULL));
#endif

    /* ====== ⑥ 订阅 XAction_changed_signal（SP-07，qmenu.cpp actionEvent） ======
     * Qt `QMenu::actionEvent` 收尾：`if (isVisible()) { resize(sizeHint());
     * update(); }` —— 菜单打开期间改快捷键文本即时 resize/重绘。 */
    {
        XMenu* live = XMenu_create();
        XAction* liveAct;
        XSize before;
        XSize after;

        XQ_REQUIRE(live != NULL);
        liveAct = XMenu_addAction_2(live, "A");
        XQ_REQUIRE(liveAct != NULL);
        XAction_setShortcutVisibleInContextMenu(liveAct, true);
        XAction_setShortcutText_utf8(liveAct, "Ctrl+S");
        before = XWidget_sizeHint_base((const XWidget*)live);
        XWidget_resize((XWidget*)live, before.width, before.height);
        XWidget_show((XWidget*)live);
        XQ_CHECK(XWidget_isVisible((const XWidget*)live));
        XAction_setShortcutText_utf8(liveAct, "Ctrl+Shift+Enter");
        after = XWidget_sizeHint_base((const XWidget*)live);
        XQ_CHECK(after.width > before.width);
        XQ_EQ_I64(XWidget_width((const XWidget*)live), after.width);
        XAction_setShortcutText_utf8(liveAct, "Ctrl+S");
        XQ_EQ_I64(XWidget_width((const XWidget*)live), before.width);
        XWidget_hide((XWidget*)live);
        XClassDelete((XClass*)live);
    }

    /* ====== ⑤ XPlatformMenuItem 同步快捷键显示文本 ======
     * 对标 QMenu::actionEvent(ActionChanged) 的 copyActionToPlatformItem +
     * syncMenuItem（qmenu.cpp:3596-3600）：本用例**不**手调同步入口，
     * 由⑥的 changed 订阅驱动平台镜像更新（锁订阅链路）。 */
    {
        XPlatformMenu* pm = XMenu_ensurePlatformMenu(menu);
        XPlatformMenuItem* item;
        XQ_REQUIRE(pm != NULL);
        XAction_setShortcutText_utf8(a1, "Ctrl+S");
        item = XPlatformMenu_itemAt(pm, 0);
        XQ_REQUIRE(item != NULL);
        XQ_EQ_STR(XString_toUtf8(
                      (XString*)XPlatformMenuItem_shortcutText_const(item)),
                  "Ctrl+S");
        XAction_setShortcutText_utf8(a1, NULL);
    }

    /* 生命周期：快捷键显示文本随拷贝复制、随移动转移（源复位为 NULL）。 */
    {
        XAction* src = XAction_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL,
                                         "临时");
        XAction* copy;
        XAction* moved;
        XQ_REQUIRE(src != NULL);
        XAction_setShortcutText_utf8(src, "Alt+X");
        copy = XAction_create_copy(src);
        XQ_REQUIRE(copy != NULL);
        XQ_EQ_STR(XString_toUtf8((XString*)XAction_shortcutText_const(copy)),
                  "Alt+X");
        XClassDelete((XClass*)copy);
        moved = XAction_create_move(src);
        XQ_REQUIRE(moved != NULL);
        XQ_EQ_STR(XString_toUtf8((XString*)XAction_shortcutText_const(moved)),
                  "Alt+X");
        XQ_CHECK(XAction_shortcutText_const(src) == NULL);
        XClassDelete((XClass*)moved);
        XClassDelete((XClass*)src);
    }

    /* NULL 安全（头文件口径）。 */
    XQ_CHECK(XAction_shortcutText(NULL) == NULL);
    XQ_CHECK(XAction_shortcutText_const(NULL) == NULL);
    XAction_setShortcutText_utf8(NULL, "Ctrl+S");

    XClassDeinit(&font);
    XClassDelete((XClass*)menu);
}

/* ====== ④ 快捷键激活（SP-07 2026-12-07/08，对标 Qt QShortcutMap） ======
 * Qt 实现链：
 *  - `QActionPrivate::redoGrab` 把 action->shortcuts() 逐条登记进
 *    QShortcutMap（qaction.cpp:81-108；context 缺省 Qt::WindowShortcut）；
 *  - 可达性由 ContextMatcher 决定：菜单动作只经
 *    associatedObjects（QMenu）→ menu->menuAction() → 菜单栏控件 的链
 *    判定（qshortcut_widgets.cpp:251-297）⇒ 只有挂在菜单栏的菜单，其动作
 *    快捷键才随菜单栏所在窗口激活而可达；standalone/上下文菜单动作不可达；
 *  - 按键匹配/歧义由 QShortcutMap::dispatch 处理：歧义只派发
 *    activatedAmbiguously、**不** activate（QAction::event 对 ambiguous
 *    只 qWarning，qaction.cpp:1038-1049）；
 *  - 禁用动作在 `QActionPrivate::setEnabled` 里 setShortcutEnabled(false)
 *    （qaction.cpp:940-956）⇒ 禁用条目不参与匹配/歧义。
 * 本库复用 XShortcut（QShortcutMap 等价物）承载匹配/歧义/启用位；XMenu
 * 用 XKeySequence_fromString 解析快捷键显示文本，按「菜单挂到哪个菜单栏」
 * 以菜单栏控件为锚登记（XMenu.c 的 xmenu_actionShortcutSync）。
 */

static int g_xmenuTriggeredCount;

static void xmenu_activationTriggeredSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_xmenuTriggeredCount;
}

/** @brief 向桥接窗口投递按键（快捷键表只在原生窗口事件链参与匹配）。 */
static void xmenu_sendShortcutKey(XWidget* host, int key,
                                  XKeyboardModifiers modifiers)
{
    XKeyEvent ev;

    XKeyEvent_init(&ev, XEVENT_TYPE_KEY_PRESS, key, modifiers);
    XCoreApplication_sendEvent((XObject*)XWidget_nativeWindow(host),
                               (XEvent*)&ev);
    XClassDeinit((XClass*)&ev);
}

static void xmenu_sendCtrlKey(XWidget* host, int key)
{
    xmenu_sendShortcutKey(host, key, XKeyboardModifier_ControlModifier);
}

#if XMENUBAR_ON
XQ_TEST(XMenu, shortcutActivation)
{
    XWidget* host;
    XMenuBar* bar;
    XMenu* menu;
    XAction* a;
    XAction* b;
    XMenu* lone;
    XAction* loneAct;

    host = XWidget_create(NULL, 0);
    XQ_REQUIRE(host != NULL);
    XWidget_resize(host, 200, 120);
    XWidget_show(host);
    XWidget_activateWindow(host);
    XQ_REQUIRE(XWidget_nativeWindow(host) != NULL);
    bar = XMenuBar_create(host, 0);
    XQ_REQUIRE(bar != NULL);
    XWidget_show((XWidget*)bar);

    /* ⑥-1 standalone（未挂菜单栏）菜单动作快捷键不可达：Qt
     * correctActionContext 的 QMenu 分支只沿 menuAction→菜单栏 的关联
     * （qshortcut_widgets.cpp:251-297），没有菜单栏即 false。 */
    lone = XMenu_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, host, NULL);
    XQ_REQUIRE(lone != NULL);
    loneAct = XMenu_addAction_2(lone, "复制");
    XQ_REQUIRE(loneAct != NULL);
    XObject_connect((XObject*)loneAct, XSignal(XAction_triggered_signal),
                      (XObject*)loneAct, xmenu_activationTriggeredSlot,
                      XConnectionType_Direct);
    XAction_setShortcutText_utf8(loneAct, "Ctrl+L");
    g_xmenuTriggeredCount = 0;
    xmenu_sendCtrlKey(host, (int)XKey_L);
    XQ_EQ_I64(g_xmenuTriggeredCount, 0);
    XClassDelete((XClass*)lone);

    menu = XMenuBar_addMenu_2(bar, "文件");
    XQ_REQUIRE(menu != NULL);
    a = XMenu_addAction_2(menu, "保存");
    XQ_REQUIRE(a != NULL);
    XObject_connect((XObject*)a, XSignal(XAction_triggered_signal),
                      (XObject*)a, xmenu_activationTriggeredSlot,
                      XConnectionType_Direct);
    XAction_setShortcutText_utf8(a, "Ctrl+S");

    /* ① 菜单栏菜单动作（菜单关闭亦可）：宿主窗活动时 Ctrl+S 触发一次。 */
    g_xmenuTriggeredCount = 0;
    xmenu_sendCtrlKey(host, (int)XKey_S);
    XQ_EQ_I64(g_xmenuTriggeredCount, 1);

    /* ② 同键两动作 ⇒ 歧义：都不触发。 */
    b = XMenu_addAction_2(menu, "另存");
    XQ_REQUIRE(b != NULL);
    XObject_connect((XObject*)b, XSignal(XAction_triggered_signal),
                      (XObject*)b, xmenu_activationTriggeredSlot,
                      XConnectionType_Direct);
    XAction_setShortcutText_utf8(b, "Ctrl+S");
    g_xmenuTriggeredCount = 0;
    xmenu_sendCtrlKey(host, (int)XKey_S);
    XQ_EQ_I64(g_xmenuTriggeredCount, 0);

    /* ③ 禁用其一 ⇒ 禁用条目不参与匹配/歧义，另一个照常触发。 */
    XAction_setEnabled(b, false);
    g_xmenuTriggeredCount = 0;
    xmenu_sendCtrlKey(host, (int)XKey_S);
    XQ_EQ_I64(g_xmenuTriggeredCount, 1);

    /* ④ 唯一条目也禁用 ⇒ 不触发；重新启用 ⇒ 恢复。 */
    XAction_setEnabled(a, false);
    g_xmenuTriggeredCount = 0;
    xmenu_sendCtrlKey(host, (int)XKey_S);
    XQ_EQ_I64(g_xmenuTriggeredCount, 0);
    XAction_setEnabled(a, true);
    XAction_setEnabled(b, true);
    g_xmenuTriggeredCount = 0;
    xmenu_sendCtrlKey(host, (int)XKey_S);
    XQ_EQ_I64(g_xmenuTriggeredCount, 0); /* 两条同键仍歧义 */

    /* ⑤ 摘除菜单条目即注销（动作对象仍存活、归调用方）。 */
    XMenu_removeAction(menu, a);
    XMenu_removeAction(menu, b);
    g_xmenuTriggeredCount = 0;
    xmenu_sendCtrlKey(host, (int)XKey_S);
    XQ_EQ_I64(g_xmenuTriggeredCount, 0);

    XClassDelete((XClass*)a);
    XClassDelete((XClass*)b);
    XClassDelete((XClass*)bar);   /* 级联菜单 */
    XClassDelete((XClass*)host);

    /* ⑥-2 菜单先创建（无 widget 父）后挂菜单栏：addMenu 设锚并刷新登记，
     * 快捷键可达（Qt QMenuBar::addMenu(QMenu*) 对等形状）；菜单栏禁用时
     * 上下文闸拒绝（correctWidgetContext 的 enabled 闸）。 */
    {
        XWidget* host2 = XWidget_create(NULL, 0);
        XMenuBar* bar2;
        XMenu* menu2;
        XAction* act;

        XQ_REQUIRE(host2 != NULL);
        XWidget_resize(host2, 200, 120);
        XWidget_show(host2);
        XWidget_activateWindow(host2);
        bar2 = XMenuBar_create(host2, 0);
        XQ_REQUIRE(bar2 != NULL);
        XWidget_show((XWidget*)bar2);
        menu2 = XMenu_create(); /* 无 widget 父 */
        XQ_REQUIRE(menu2 != NULL);
        act = XMenu_addAction_2(menu2, "打开");
        XQ_REQUIRE(act != NULL);
        XObject_connect((XObject*)act, XSignal(XAction_triggered_signal),
                          (XObject*)act, xmenu_activationTriggeredSlot,
                          XConnectionType_Direct);
        XAction_setShortcutText_utf8(act, "Ctrl+O");
        /* 挂栏前无锚 ⇒ 不登记/不可达。 */
        g_xmenuTriggeredCount = 0;
        xmenu_sendCtrlKey(host2, (int)XKey_O);
        XQ_EQ_I64(g_xmenuTriggeredCount, 0);
        XQ_REQUIRE(XMenuBar_addMenu(bar2, menu2) != NULL);
        g_xmenuTriggeredCount = 0;
        xmenu_sendCtrlKey(host2, (int)XKey_O);
        XQ_EQ_I64(g_xmenuTriggeredCount, 1);
        XWidget_setEnabled((XWidget*)bar2, false);
        g_xmenuTriggeredCount = 0;
        xmenu_sendCtrlKey(host2, (int)XKey_O);
        XQ_EQ_I64(g_xmenuTriggeredCount, 0);
        XWidget_setEnabled((XWidget*)bar2, true);
        g_xmenuTriggeredCount = 0;
        xmenu_sendCtrlKey(host2, (int)XKey_O);
        XQ_EQ_I64(g_xmenuTriggeredCount, 1);
        /* ⑥-2b 无父子菜单后挂到已挂栏的菜单：挂父后沿父链继承菜单栏锚
         * ⇒ 快捷键可达（对标 QMenu::addMenu(QMenu*) 后子菜单 menuAction
         * 经父菜单关联到 QMenuBar，qshortcut_widgets.cpp:251-297 的
         * correctActionContext 走通；挂父前无锚不可达）。 */
        {
            XMenu* sub = XMenu_create(); /* 无父子菜单 */
            XAction* subAct;
            XQ_REQUIRE(sub != NULL);
            subAct = XMenu_addAction_2(sub, "插入");
            XQ_REQUIRE(subAct != NULL);
            XObject_connect((XObject*)subAct, XSignal(XAction_triggered_signal),
                              (XObject*)subAct, xmenu_activationTriggeredSlot,
                              XConnectionType_Direct);
            XAction_setShortcutText_utf8(subAct, "Ctrl+I");
            g_xmenuTriggeredCount = 0;
            xmenu_sendCtrlKey(host2, (int)XKey_I);
            XQ_EQ_I64(g_xmenuTriggeredCount, 0); /* 挂父前无锚 */
            XQ_REQUIRE(XMenu_addMenu(menu2, sub) != NULL);
            g_xmenuTriggeredCount = 0;
            xmenu_sendCtrlKey(host2, (int)XKey_I);
            XQ_EQ_I64(g_xmenuTriggeredCount, 1);
            /* addMenu(QMenu*) 不取得所有权（qmenu.cpp:1862-1867）：借用
             * 子菜单由调用者释放（旧实现随 menu2 级联删除，借用契约下
             * 这里不再隐式清理，须显式删防泄漏）。 */
            XClassDelete((XClass*)sub);
        }
        XClassDelete((XClass*)bar2);
        XClassDelete((XClass*)menu2);
        XClassDelete((XClass*)host2);
    }

    /* ⑥-3 同一动作共享进两个窗口的菜单栏菜单：两锚各登记一次，只有活动
     * 窗口触发；摘除一处不影响另一处；锚窗口销毁不留下悬垂锚（动作仍由
     * 另一菜单引用时快捷键照常）。 */
    {
        XWidget* h1 = XWidget_create(NULL, 0);
        XWidget* h2 = XWidget_create(NULL, 0);
        XMenuBar* barA;
        XMenuBar* barB;
        XMenu* m1;
        XMenu* m2;
        XAction* shared;

        XQ_REQUIRE(h1 != NULL && h2 != NULL);
        XWidget_resize(h1, 200, 120);
        XWidget_resize(h2, 200, 120);
        XWidget_show(h1);
        XWidget_show(h2);
        barA = XMenuBar_create(h1, 0);
        barB = XMenuBar_create(h2, 0);
        XQ_REQUIRE(barA != NULL && barB != NULL);
        XWidget_show((XWidget*)barA);
        XWidget_show((XWidget*)barB);
        m1 = XMenuBar_addMenu_2(barA, "文件");
        m2 = XMenuBar_addMenu_2(barB, "文件");
        XQ_REQUIRE(m1 != NULL && m2 != NULL);
        shared = XAction_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, "保存");
        XQ_REQUIRE(shared != NULL);
        XObject_connect((XObject*)shared, XSignal(XAction_triggered_signal),
                          (XObject*)shared, xmenu_activationTriggeredSlot,
                          XConnectionType_Direct);
        XMenu_addActionAction(m1, shared); /* 借用 */
        XMenu_addActionAction(m2, shared); /* 借用 */
        XAction_setShortcutText_utf8(shared, "Ctrl+W");

        /* 窗口1 触发。 */
        XWidget_hide(h2);
        XWidget_activateWindow(h1);
        g_xmenuTriggeredCount = 0;
        xmenu_sendCtrlKey(h1, (int)XKey_W);
        XQ_EQ_I64(g_xmenuTriggeredCount, 1);
        /* 窗口2 触发（不是「最后锚独占」）。 */
        XWidget_hide(h1);
        XWidget_show(h2);
        XWidget_activateWindow(h2);
        g_xmenuTriggeredCount = 0;
        xmenu_sendCtrlKey(h2, (int)XKey_W);
        XQ_EQ_I64(g_xmenuTriggeredCount, 1);
        /* 回窗口1 仍触发。 */
        XWidget_hide(h2);
        XWidget_show(h1);
        XWidget_activateWindow(h1);
        g_xmenuTriggeredCount = 0;
        xmenu_sendCtrlKey(h1, (int)XKey_W);
        XQ_EQ_I64(g_xmenuTriggeredCount, 1);
        /* 从 m2 摘除：窗口2 不再触发，窗口1 照常（Qt 摘除后仍由另一
         * 关联菜单触发）。 */
        XMenu_removeAction(m2, shared);
        XWidget_hide(h1);
        XWidget_show(h2);
        XWidget_activateWindow(h2);
        g_xmenuTriggeredCount = 0;
        xmenu_sendCtrlKey(h2, (int)XKey_W);
        XQ_EQ_I64(g_xmenuTriggeredCount, 0);
        XWidget_hide(h2);
        XWidget_show(h1);
        XWidget_activateWindow(h1);
        g_xmenuTriggeredCount = 0;
        xmenu_sendCtrlKey(h1, (int)XKey_W);
        XQ_EQ_I64(g_xmenuTriggeredCount, 1);
        /* 重新挂回 m2 后窗口2 恢复。 */
        XMenu_addActionAction(m2, shared);
        XWidget_hide(h1);
        XWidget_show(h2);
        XWidget_activateWindow(h2);
        g_xmenuTriggeredCount = 0;
        xmenu_sendCtrlKey(h2, (int)XKey_W);
        XQ_EQ_I64(g_xmenuTriggeredCount, 1);
        /* 销毁窗口2（连带 barB/m2，shared 仍被 m2 借用）：m1 的登记不受
         * 影响、不崩溃（锚窗口销毁 ⇒ 其登记件随锚析构并自动注销）。 */
        XClassDelete((XClass*)h2);
        XWidget_show(h1);
        XWidget_activateWindow(h1);
        g_xmenuTriggeredCount = 0;
        xmenu_sendCtrlKey(h1, (int)XKey_W);
        XQ_EQ_I64(g_xmenuTriggeredCount, 1);
        /* 从 m1 摘除后全灭。 */
        XMenu_removeAction(m1, shared);
        g_xmenuTriggeredCount = 0;
        xmenu_sendCtrlKey(h1, (int)XKey_W);
        XQ_EQ_I64(g_xmenuTriggeredCount, 0);
        XClassDelete((XClass*)shared);
        XClassDelete((XClass*)barA);  /* 级联 m1 */
        XClassDelete((XClass*)h1);
    }
}

/* ====== [L5909-B3-CLOSE ④] 激活用例三条（独立聚焦版，2026-12-08） ======
 * 上轮复核指出缺可独立隔离运行的激活用例；复合用例 shortcutActivation
 * 保留不动，这里补三条最小形状（命名即判据，单用例可
 * --filter= 定位）：
 *  - 注册 Ctrl+S → 合成按键 → 触发计数=1；
 *  - 同一快捷键挂两个 action ⇒ 歧义不触发（计数=0）；
 *  - 禁用 action 按键不触发（重新启用恢复）。
 * 语义与 shortcutActivation ①~④ 同源（登记经 XMenu.c
 * xmenu_actionShortcutSync；歧义只广播 activatedAmbiguously 不激活；
 * 禁用位经 XShortcut_setEnabled 同步，qaction.cpp:940-956 同口径）。 */

/** @brief 搭「宿主窗 + 菜单栏 + 菜单」最小激活环境并激活宿主窗。
 *  @return 成功返回 true（失败已记断言，调用方以 XQ_REQUIRE 收口）。 */
static bool xmenu_activationSetup(XWidget** hostOut, XMenuBar** barOut,
                                  XMenu** menuOut)
{
    XWidget* host;
    XMenuBar* bar;
    XMenu* menu;

    host = XWidget_create(NULL, 0);
    if (!host) {
        xq_fail_simple("host != NULL", __FILE__, __LINE__);
        return false;
    }
    XWidget_resize(host, 200, 120);
    XWidget_show(host);
    XWidget_activateWindow(host);
    if (!XWidget_nativeWindow(host)) {
        xq_fail_simple("nativeWindow != NULL", __FILE__, __LINE__);
        return false;
    }
    bar = XMenuBar_create(host, 0);
    if (!bar) {
        xq_fail_simple("bar != NULL", __FILE__, __LINE__);
        return false;
    }
    XWidget_show((XWidget*)bar);
    menu = XMenuBar_addMenu_2(bar, "文件");
    if (!menu) {
        xq_fail_simple("menu != NULL", __FILE__, __LINE__);
        return false;
    }
    *hostOut = host;
    *barOut = bar;
    *menuOut = menu;
    return true;
}

XQ_TEST(XMenu, shortcutActivationSingleFire)
{
    XWidget* host;
    XMenuBar* bar;
    XMenu* menu;
    XAction* a;

    XQ_REQUIRE(xmenu_activationSetup(&host, &bar, &menu));
    a = XMenu_addAction_2(menu, "保存");
    XQ_REQUIRE(a != NULL);
    XObject_connect((XObject*)a, XSignal(XAction_triggered_signal),
                      (XObject*)a, xmenu_activationTriggeredSlot,
                      XConnectionType_Direct);
    /* 注册 Ctrl+S：XAction_shortcutText 经 XKeySequence_fromString 解析、
     * 以菜单栏控件为锚登记 WindowShortcut（XMenu.c
     * xmenu_actionShortcutSync）。 */
    XAction_setShortcutText_utf8(a, "Ctrl+S");
    g_xmenuTriggeredCount = 0;
    xmenu_sendCtrlKey(host, (int)XKey_S);
    XQ_EQ_I64(g_xmenuTriggeredCount, 1); /* 注册 → 合成按键 → 触发一次 */
    /* 再次按键仍触发（登记持久，不随首次触发失效）。 */
    g_xmenuTriggeredCount = 0;
    xmenu_sendCtrlKey(host, (int)XKey_S);
    XQ_EQ_I64(g_xmenuTriggeredCount, 1);
    XClassDelete((XClass*)bar);  /* 级联菜单 */
    XClassDelete((XClass*)host);
}

XQ_TEST(XMenu, shortcutActivationAmbiguous)
{
    XWidget* host;
    XMenuBar* bar;
    XMenu* menu;
    XAction* a;
    XAction* b;

    XQ_REQUIRE(xmenu_activationSetup(&host, &bar, &menu));
    a = XMenu_addAction_2(menu, "保存");
    b = XMenu_addAction_2(menu, "另存");
    XQ_REQUIRE(a != NULL && b != NULL);
    XObject_connect((XObject*)a, XSignal(XAction_triggered_signal),
                      (XObject*)a, xmenu_activationTriggeredSlot,
                      XConnectionType_Direct);
    XObject_connect((XObject*)b, XSignal(XAction_triggered_signal),
                      (XObject*)b, xmenu_activationTriggeredSlot,
                      XConnectionType_Direct);
    /* 同一快捷键挂两个 action ⇒ 全局表计数 2 ⇒ 歧义：只广播
     * activatedAmbiguously、不触发任何一个（QShortcutMap 同口径）。 */
    XAction_setShortcutText_utf8(a, "Ctrl+S");
    XAction_setShortcutText_utf8(b, "Ctrl+S");
    g_xmenuTriggeredCount = 0;
    xmenu_sendCtrlKey(host, (int)XKey_S);
    XQ_EQ_I64(g_xmenuTriggeredCount, 0); /* 歧义不触发 */
    /* 摘除其一（动作对象归调用方）：剩单件恢复触发，证词是「歧义来自
     * 计数=2」而不是「该键永不触发」。 */
    XMenu_removeAction(menu, b);
    g_xmenuTriggeredCount = 0;
    xmenu_sendCtrlKey(host, (int)XKey_S);
    XQ_EQ_I64(g_xmenuTriggeredCount, 1);
    XClassDelete((XClass*)b);
    XClassDelete((XClass*)bar);  /* 级联菜单（a 归菜单所有） */
    XClassDelete((XClass*)host);
}

XQ_TEST(XMenu, shortcutActivationDisabled)
{
    XWidget* host;
    XMenuBar* bar;
    XMenu* menu;
    XAction* a;

    XQ_REQUIRE(xmenu_activationSetup(&host, &bar, &menu));
    a = XMenu_addAction_2(menu, "保存");
    XQ_REQUIRE(a != NULL);
    XObject_connect((XObject*)a, XSignal(XAction_triggered_signal),
                      (XObject*)a, xmenu_activationTriggeredSlot,
                      XConnectionType_Direct);
    XAction_setShortcutText_utf8(a, "Ctrl+S");
    /* 先证基线：启用态触发一次。 */
    g_xmenuTriggeredCount = 0;
    xmenu_sendCtrlKey(host, (int)XKey_S);
    XQ_EQ_I64(g_xmenuTriggeredCount, 1);
    /* 禁用 action ⇒ 登记件同步 setEnabled(false)（QActionPrivate::
     * setEnabled 的 setShortcutEnabled 同口径，qaction.cpp:940-956）⇒
     * 不参与匹配，按键不触发。 */
    XAction_setEnabled(a, false);
    g_xmenuTriggeredCount = 0;
    xmenu_sendCtrlKey(host, (int)XKey_S);
    XQ_EQ_I64(g_xmenuTriggeredCount, 0);
    /* 重新启用 ⇒ 恢复触发（禁用位是同步位而非摘除）。 */
    XAction_setEnabled(a, true);
    g_xmenuTriggeredCount = 0;
    xmenu_sendCtrlKey(host, (int)XKey_S);
    XQ_EQ_I64(g_xmenuTriggeredCount, 1);
    /* setDisabled 便捷口同口径。 */
    XAction_setDisabled(a, true);
    g_xmenuTriggeredCount = 0;
    xmenu_sendCtrlKey(host, (int)XKey_S);
    XQ_EQ_I64(g_xmenuTriggeredCount, 0);
    XClassDelete((XClass*)bar);  /* 级联菜单 */
    XClassDelete((XClass*)host);
}

/* ====== [L5909-B3-CLOSE ②] 锚点/生命周期锁：销毁菜单后按键不再触发 ======
 * 登记件必须随销毁路径摘除（否则全局表残留悬垂注册 ⇒ 按键触发野指针）：
 *  - a) 菜单先摘出菜单栏（清锚回收登记）再销毁本体：销毁后按键不触发、
 *       菜单栏健在（桥/平行表已先摘，无悬垂）；
 *  - b) 子菜单在**登记在册**时直接销毁：子菜单析构归还自身登记
 *       （VXMenu_deinit → xmenu_actionShortcutDetachAll），其 menuAction
 *       销毁经父菜单 destroyed 槽自摘表；按键不再触发、父菜单其它登记
 *       不受影响（对照动作照常触发）。 */
XQ_TEST(XMenu, shortcutUnregisterOnMenuDestroy)
{
    /* a) 摘出菜单栏 → 销毁菜单。 */
    {
        XWidget* host;
        XMenuBar* bar;
        XMenu* menu;
        XAction* a;

        XQ_REQUIRE(xmenu_activationSetup(&host, &bar, &menu));
        a = XMenu_addAction_2(menu, "保存");
        XQ_REQUIRE(a != NULL);
        XObject_connect((XObject*)a, XSignal(XAction_triggered_signal),
                          (XObject*)a, xmenu_activationTriggeredSlot,
                          XConnectionType_Direct);
        XAction_setShortcutText_utf8(a, "Ctrl+S");
        g_xmenuTriggeredCount = 0;
        xmenu_sendCtrlKey(host, (int)XKey_S);
        XQ_EQ_I64(g_xmenuTriggeredCount, 1);
        /* 摘出菜单栏：清锚 → 登记回收（XMenuBar_removeAction →
         * XMenu_setMenuBarWidget(menu, NULL) → refresh 释放）。 */
        XMenuBar_removeAction(bar, XMenu_menuAction(menu));
        g_xmenuTriggeredCount = 0;
        xmenu_sendCtrlKey(host, (int)XKey_S);
        XQ_EQ_I64(g_xmenuTriggeredCount, 0);
        /* 销毁菜单本体：析构 DetachAll 兜底（此时登记已空，不得崩溃）。 */
        XClassDelete((XClass*)menu);
        g_xmenuTriggeredCount = 0;
        xmenu_sendCtrlKey(host, (int)XKey_S);
        XQ_EQ_I64(g_xmenuTriggeredCount, 0); /* 销毁后仍不触发、不崩溃 */
        XClassDelete((XClass*)bar);
        XClassDelete((XClass*)host);
    }
    /* b) 子菜单直接销毁（登记在册）。 */
    {
        XWidget* host;
        XMenuBar* bar;
        XMenu* menu;
        XMenu* sub;
        XAction* subAct;
        XAction* keep;

        XQ_REQUIRE(xmenu_activationSetup(&host, &bar, &menu));
        /* 对照动作挂在父菜单：销毁子菜单后它必须照常触发。 */
        keep = XMenu_addAction_2(menu, "对照");
        XQ_REQUIRE(keep != NULL);
        XObject_connect((XObject*)keep, XSignal(XAction_triggered_signal),
                          (XObject*)keep, xmenu_activationTriggeredSlot,
                          XConnectionType_Direct);
        XAction_setShortcutText_utf8(keep, "Ctrl+Q");
        sub = XMenu_create(); /* 无 widget 父，addMenu 仅登记 m_parentMenu
                               * 回链（借用，不挂子控件）。 */
        XQ_REQUIRE(sub != NULL);
        subAct = XMenu_addAction_2(sub, "插入");
        XQ_REQUIRE(subAct != NULL);
        XObject_connect((XObject*)subAct, XSignal(XAction_triggered_signal),
                          (XObject*)subAct, xmenu_activationTriggeredSlot,
                          XConnectionType_Direct);
        XAction_setShortcutText_utf8(subAct, "Ctrl+I");
        XQ_REQUIRE(XMenu_addMenu(menu, sub) != NULL);
        g_xmenuTriggeredCount = 0;
        xmenu_sendCtrlKey(host, (int)XKey_I);
        XQ_EQ_I64(g_xmenuTriggeredCount, 1); /* 子菜单登记可达 */
        /* 直接销毁子菜单（登记在册）：自身登记随析构归还（DetachAll），
         * 其 menuAction 销毁经父菜单 destroyed 槽自摘表。 */
        XClassDelete((XClass*)sub);
        g_xmenuTriggeredCount = 0;
        xmenu_sendCtrlKey(host, (int)XKey_I);
        XQ_EQ_I64(g_xmenuTriggeredCount, 0); /* 销毁后按键不再触发 */
        g_xmenuTriggeredCount = 0;
        xmenu_sendCtrlKey(host, (int)XKey_Q);
        XQ_EQ_I64(g_xmenuTriggeredCount, 1); /* 父菜单对照动作不受影响 */
        XClassDelete((XClass*)bar);  /* 级联菜单（keep 归菜单所有） */
        XClassDelete((XClass*)host);
    }
    /* c) 借用动作在登记在册时随菜单销毁而动作本体存活：登记必须随菜单
     *    析构归还（VXMenu_deinit → DetachAll），否则残留登记让按键在
     *    菜单死后仍触发。动作自身的 destroyed 槽只覆盖「动作先亡」路径，
     *    盖不住「菜单先亡、借用动作存活」路径——这正是悬垂注册的形状
     *    （菜单直接销毁是常规路径：menuAction 归菜单所有，销毁经菜单栏
     *    xmb_actionDestroyedSlot 自摘三张平行表）。 */
    {
        XWidget* host;
        XMenuBar* bar;
        XMenu* menu;
        XAction* borrowed;

        XQ_REQUIRE(xmenu_activationSetup(&host, &bar, &menu));
        borrowed = XAction_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL,
                                     "借用");
        XQ_REQUIRE(borrowed != NULL);
        XObject_connect((XObject*)borrowed, XSignal(XAction_triggered_signal),
                          (XObject*)borrowed, xmenu_activationTriggeredSlot,
                          XConnectionType_Direct);
        XMenu_addActionAction(menu, borrowed); /* 借用：菜单不拥有 */
        XAction_setShortcutText_utf8(borrowed, "Ctrl+B");
        g_xmenuTriggeredCount = 0;
        xmenu_sendCtrlKey(host, (int)XKey_B);
        XQ_EQ_I64(g_xmenuTriggeredCount, 1); /* 登记在册时可达 */
        /* 菜单本体直接销毁（登记在册）：menuAction 随亡，菜单栏平行表
         * 经 destroyed 槽自摘；借用动作存活到调用方手里。 */
        XClassDelete((XClass*)menu);
        XQ_EQ_I64(XMenuBar_actionCount(bar), 0); /* 菜单栏表已自摘 */
        g_xmenuTriggeredCount = 0;
        xmenu_sendCtrlKey(host, (int)XKey_B);
        /* 菜单已亡 ⇒ 登记必须已摘：按键不得再触发（残留登记即悬垂）。 */
        XQ_EQ_I64(g_xmenuTriggeredCount, 0);
        XClassDelete((XClass*)borrowed);
        XClassDelete((XClass*)bar);
        XClassDelete((XClass*)host);
    }
}

/* ====== [L5909-B3-CLOSE ③] 形状 fail-closed 锁 ======
 * - 多菜单共享 action：同 (动作, 锚) 只登记一件 XShortcut
 *   （xmenu_shortcutRegFindShared）⇒ 按键触发恰好一次；若共享破坏成
 *   双登记，同键两件同时可达 = 歧义 ⇒ 0 次（本断言即共享判据）；
 * - 撕离镜像菜单材料化后不另登记（xmenu_actionShortcutSync 的
 *   m_tearOffTorn 显式闸）⇒ 按键仍恰好一次；
 * - 无父菜单动作带快捷键文本挂栏：安全跳过 + 记日志（XPrintf），不触发。 */
static char g_xmenuPrintfBuf[512];
static size_t g_xmenuPrintfLen;

/** @brief XPrintf 线程级捕获（fail-closed 日志断言用；拼进全局缓冲）。 */
static int64_t xmenu_printfCapture(void* userData, const char* data,
                                   size_t size)
{
    (void)userData;
    if (data && size) {
        size_t n = size;
        if (g_xmenuPrintfLen + n >= sizeof(g_xmenuPrintfBuf))
            n = sizeof(g_xmenuPrintfBuf) - 1 - g_xmenuPrintfLen;
        XMemcpy(g_xmenuPrintfBuf + g_xmenuPrintfLen, data, n);
        g_xmenuPrintfLen += n;
        g_xmenuPrintfBuf[g_xmenuPrintfLen] = '\0';
    }
    return (int64_t)size;
}

/** @brief 子串判定（测试本地实现，不引入 <string.h>）。 */
static bool xmenu_cstrContains(const char* hay, const char* needle)
{
    size_t hl = 0;
    size_t nl = 0;
    size_t i;

    if (!hay || !needle)
        return false;
    while (hay[hl])
        ++hl;
    while (needle[nl])
        ++nl;
    if (nl == 0)
        return true;
    if (hl < nl)
        return false;
    for (i = 0; i + nl <= hl; ++i) {
        size_t j;
        bool eq = true;
        for (j = 0; j < nl; ++j) {
            if (hay[i + j] != needle[j]) {
                eq = false;
                break;
            }
        }
        if (eq)
            return true;
    }
    return false;
}

XQ_TEST(XMenu, shortcutRegistrationFailClosed)
{
    /* a) 同一 action 挂同一菜单栏的两个菜单：只登记一次。 */
    {
        XWidget* host = XWidget_create(NULL, 0);
        XMenuBar* bar;
        XMenu* m1;
        XMenu* m2;
        XAction* shared;

        XQ_REQUIRE(host != NULL);
        XWidget_resize(host, 200, 120);
        XWidget_show(host);
        XWidget_activateWindow(host);
        bar = XMenuBar_create(host, 0);
        XQ_REQUIRE(bar != NULL);
        XWidget_show((XWidget*)bar);
        m1 = XMenuBar_addMenu_2(bar, "文件");
        m2 = XMenuBar_addMenu_2(bar, "编辑");
        XQ_REQUIRE(m1 != NULL && m2 != NULL);
        shared = XAction_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, "共享");
        XQ_REQUIRE(shared != NULL);
        XObject_connect((XObject*)shared, XSignal(XAction_triggered_signal),
                          (XObject*)shared, xmenu_activationTriggeredSlot,
                          XConnectionType_Direct);
        XMenu_addActionAction(m1, shared); /* 借用注入 */
        XMenu_addActionAction(m2, shared); /* 借用注入（同栏第二菜单） */
        XAction_setShortcutText_utf8(shared, "Ctrl+K");
        /* 若共享破坏（两菜单各登记一件），同键两件可达 = 歧义 = 0 次。 */
        g_xmenuTriggeredCount = 0;
        xmenu_sendCtrlKey(host, (int)XKey_K);
        XQ_EQ_I64(g_xmenuTriggeredCount, 1); /* 只登记一次 ⇒ 恰好触发一次 */
        /* 从 m1 摘除：共享件仍被 m2 的登记引用（引用计数销毁）⇒ 仍触发。 */
        XMenu_removeAction(m1, shared);
        g_xmenuTriggeredCount = 0;
        xmenu_sendCtrlKey(host, (int)XKey_K);
        XQ_EQ_I64(g_xmenuTriggeredCount, 1);
        /* 两处都摘除 ⇒ 全灭。 */
        XMenu_removeAction(m2, shared);
        g_xmenuTriggeredCount = 0;
        xmenu_sendCtrlKey(host, (int)XKey_K);
        XQ_EQ_I64(g_xmenuTriggeredCount, 0);
        XClassDelete((XClass*)shared);
        XClassDelete((XClass*)bar); /* 级联 m1/m2 */
        XClassDelete((XClass*)host);
    }
    /* b) 撕离镜像材料化后不另登记：按键仍恰好一次。 */
    {
        XWidget* host;
        XMenuBar* bar;
        XMenu* menu;
        XAction* a;

        XQ_REQUIRE(xmenu_activationSetup(&host, &bar, &menu));
        a = XMenu_addAction_2(menu, "撕离");
        XQ_REQUIRE(a != NULL);
        XObject_connect((XObject*)a, XSignal(XAction_triggered_signal),
                          (XObject*)a, xmenu_activationTriggeredSlot,
                          XConnectionType_Direct);
        XAction_setShortcutText_utf8(a, "Ctrl+T");
        g_xmenuTriggeredCount = 0;
        xmenu_sendCtrlKey(host, (int)XKey_T);
        XQ_EQ_I64(g_xmenuTriggeredCount, 1);
        /* 材料化撕离镜像（showTearOffMenu 对 tearOffEnabled=false 亦可强制
         * 显示，XMenu.h 口径）；镜像借用注入走 placeAction → 登记闸拦截。 */
        XMenu_showTearOffMenu(menu);
        XQ_CHECK(XMenu_isTearOffMenuVisible(menu));
        XWidget_activateWindow(host); /* 焦点回主窗（撕离窗是独立顶层）。 */
        g_xmenuTriggeredCount = 0;
        xmenu_sendCtrlKey(host, (int)XKey_T);
        /* 镜像若另登记同键条目 ⇒ 全局表计数 2 = 歧义 ⇒ 0 次；恰好 1 次
         * 即「不乱登记」的判据。 */
        XQ_EQ_I64(g_xmenuTriggeredCount, 1);
        XMenu_hideTearOffMenu(menu);
        XClassDelete((XClass*)bar); /* 级联菜单 + 撕离窗 */
        XClassDelete((XClass*)host);
    }
    /* c) 无父菜单动作带快捷键文本挂栏：安全跳过 + 记日志，不触发。 */
    {
        XWidget* host = XWidget_create(NULL, 0);
        XMenuBar* bar;
        XAction* plain;
        XAction* plainNoKey;
        XPrintfOutputScope scope;

        XQ_REQUIRE(host != NULL);
        XWidget_resize(host, 200, 120);
        XWidget_show(host);
        XWidget_activateWindow(host);
        bar = XMenuBar_create(host, 0);
        XQ_REQUIRE(bar != NULL);
        XWidget_show((XWidget*)bar);
        plain = XAction_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, "独立");
        XQ_REQUIRE(plain != NULL);
        XAction_setShortcutText_utf8(plain, "Ctrl+P");
        /* 捕获 XPrintf（线程级重定向）：挂栏应记 fail-closed 日志。 */
        g_xmenuPrintfBuf[0] = '\0';
        g_xmenuPrintfLen = 0;
        XQ_CHECK(XPrintf_outputPush(&scope, xmenu_printfCapture, NULL));
        XMenuBar_insertAction(bar, NULL, plain);
        XPrintf_outputPop(&scope);
        XQ_CHECK_MSG(xmenu_cstrContains(g_xmenuPrintfBuf, "[XMenuBar]") &&
                         xmenu_cstrContains(g_xmenuPrintfBuf,
                                            "no menu attached"),
                     "无父菜单动作挂栏必须记 fail-closed 日志");
        /* 安全跳过：挂栏成功（显示照常）但快捷键不可激活。 */
        XQ_CHECK(XMenuBar_actionCount(bar) == 1);
        g_xmenuTriggeredCount = 0;
        xmenu_sendCtrlKey(host, (int)XKey_P);
        XQ_EQ_I64(g_xmenuTriggeredCount, 0); /* 不注册 ⇒ 不触发 */
        /* 无快捷键文本的无父动作挂栏不告警（日志只对会误导的形状）。 */
        plainNoKey = XAction_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL,
                                       "无键");
        XQ_REQUIRE(plainNoKey != NULL);
        g_xmenuPrintfBuf[0] = '\0';
        g_xmenuPrintfLen = 0;
        XQ_CHECK(XPrintf_outputPush(&scope, xmenu_printfCapture, NULL));
        XMenuBar_insertAction(bar, NULL, plainNoKey);
        XPrintf_outputPop(&scope);
        XQ_EQ_I64((int64_t)g_xmenuPrintfLen, 0); /* 静默（无误导形状） */
        XMenuBar_removeAction(bar, plain);
        XMenuBar_removeAction(bar, plainNoKey);
        XClassDelete((XClass*)plain);
        XClassDelete((XClass*)plainNoKey);
        XClassDelete((XClass*)bar);
        XClassDelete((XClass*)host);
    }
}
#endif /* XMENUBAR_ON */

/* ==================== addMenu(QMenu*) 借用所有权契约 ====================
 * Qt 6.8 原文（qmenu.cpp:1862-1867）："This menu does not take ownership
 * of \a menu."（实现 1868-1873 仅 addAction(menu->menuAction())）。
 * 旧行为（已订正）：addMenu 把子菜单 XWidget_setParent 挂成父菜单子控件
 * ⇒ 父析构级联删除子菜单，调用者按 Qt 契约继续持有即悬垂/双删。
 * 判据（能杀死旧行为）：
 *   ① 挂父后子菜单仍无 widget 父（旧实现此处 == root，直接红）；
 *   ② 父菜单析构后子菜单必须仍存活可用（旧实现已随父级联删除，用即 UAF）；
 *   ③ 父亡后子菜单动作快捷键不再可达（锚随 m_parentMenu 链，父亡 ⇒
 *      守卫槽清回链并归还登记；对照 Qt：menuAction 失去挂载点后不可达）。
 * 注：addMenu(title)（XMenu_addMenu_2）仍以父为父创建、取得所有权
 * （Qt 同：new QMenu(title, this)）——该路径由 ② 子菜单几何用例的
 * XObject_parent(sub)==root 断言锁定，本用例不重复。 */
XQ_TEST(XMenu, addMenuBorrowedOwnership)
{
    XWidget* host;
    XMenu* root;
    XMenu* sub;
    XAction* subAct;

    host = XWidget_create(NULL, 0);
    XQ_REQUIRE(host != NULL);
    XWidget_resize(host, 200, 120);
    XWidget_show(host);
    XWidget_activateWindow(host);
    if (!XWidget_nativeWindow(host)) {
        xq_fail_simple("nativeWindow != NULL", __FILE__, __LINE__);
        XClassDelete((XClass*)host);
        return;
    }
    /* standalone 根菜单：锚窗 = host（不经菜单栏，便于先亡的是菜单本身，
     * 锚窗保持存活——若锚窗先亡，登记件随锚析构就测不出守卫槽的归还）。 */
    root = XMenu_create();
    XQ_REQUIRE(root != NULL);
    XMenu_setMenuBarWidget(root, host);
    sub = XMenu_create(); /* 无 widget 父：调用者持有（Qt 契约）。 */
    XQ_REQUIRE(sub != NULL);
    subAct = XMenu_addAction_2(sub, "插入");
    XQ_REQUIRE(subAct != NULL);
    XObject_connect((XObject*)subAct, XSignal(XAction_triggered_signal),
                      (XObject*)subAct, xmenu_activationTriggeredSlot,
                      XConnectionType_Direct);
    XAction_setShortcutText_utf8(subAct, "Ctrl+I");
    XQ_CHECK(XMenu_addMenu(root, sub) == XMenu_menuAction(sub));
    /* ① 借用不挂父：子菜单保持无 widget 父（旧实现挂为 root 子件，红）。 */
    XQ_CHECK(XObject_parent((XObject*)sub) == NULL);
    /* 挂父后锚经 m_parentMenu 链指向 host ⇒ 快捷键可达（对照 ⑥-2b）。 */
    g_xmenuTriggeredCount = 0;
    xmenu_sendCtrlKey(host, (int)XKey_I);
    XQ_EQ_I64(g_xmenuTriggeredCount, 1);

    /* ② 父先亡：调用者继续持有子菜单——必须仍存活可用。 */
    XClassDelete((XClass*)root);
    XQ_CHECK_PTR(XMenu_menuAction(sub));
    XMenu_setTitle_2(sub, "幸存");
    {
        XAction* extra = XMenu_addAction_2(sub, "追加");
        XQ_CHECK_PTR(extra);
        XQ_EQ_I64(xmenu_count(sub), 2);
        XClassDelete((XClass*)extra);
    }
    /* ③ 父亡 ⇒ 锚归还：快捷键不再可达（Qt 同：menuAction 失去挂载点）。 */
    g_xmenuTriggeredCount = 0;
    xmenu_sendCtrlKey(host, (int)XKey_I);
    XQ_EQ_I64(g_xmenuTriggeredCount, 0);

    XClassDelete((XClass*)sub); /* 调用者释放自己持有的子菜单 */
    XClassDelete((XClass*)host);
}

/* ==================== insertMenu(QAction*,QMenu*) 借用所有权契约 ====================
 * Qt 6.8 原文（qmenu.cpp:1974-1979）：
 *   `QAction *action = menu->menuAction(); insertAction(before, action);`
 *   ——只复用 menuAction，不取得子菜单所有权（同 addMenu(QMenu*) 的
 *   qmenu.cpp:1862-1867 "This menu does not take ownership"）。
 * 旧行为（本 lane 订正）：insertMenu 另做 XWidget_setParent 把传入子菜单
 * 挂成父菜单子控件 ⇒ 父析构级联删调用者仍持有的子菜单（悬垂/双删）。
 * 判据（能杀死旧行为）：
 *   ① 插入后子菜单仍无 widget 父（旧实现 parent==root，直接红）；
 *   ② 父先亡后子菜单仍存活可用（旧实现随父级联删除，用即 UAF）；
 *   ③ 父亡后锚归还：子菜单动作快捷键不再可达（守卫槽清 m_parentMenu）。 */
XQ_TEST(XMenu, insertMenuBorrowedOwnership)
{
    XWidget* host;
    XMenu* root;
    XMenu* sub;
    XAction* subAct;
    XAction* extra;

    host = XWidget_create(NULL, 0);
    XQ_REQUIRE(host != NULL);
    XWidget_resize(host, 200, 120);
    XWidget_show(host);
    XWidget_activateWindow(host);
    if (!XWidget_nativeWindow(host)) {
        xq_fail_simple("nativeWindow != NULL", __FILE__, __LINE__);
        XClassDelete((XClass*)host);
        return;
    }
    root = XMenu_create();
    XQ_REQUIRE(root != NULL);
    XMenu_setMenuBarWidget(root, host);
    sub = XMenu_create(); /* 无 widget 父：调用者持有（Qt 契约）。 */
    XQ_REQUIRE(sub != NULL);
    subAct = XMenu_addAction_2(sub, "插入项");
    XQ_REQUIRE(subAct != NULL);
    XObject_connect((XObject*)subAct, XSignal(XAction_triggered_signal),
                    (XObject*)subAct, xmenu_activationTriggeredSlot,
                    XConnectionType_Direct);
    XAction_setShortcutText_utf8(subAct, "Ctrl+I");
    /* before=NULL 等价追加；借用语义与 addMenu(QMenu*) 一致。 */
    XQ_CHECK(XMenu_insertMenu(root, NULL, sub) == XMenu_menuAction(sub));
    /* ① 借用不挂父：子菜单保持无 widget 父（旧实现挂为 root 子件，红）。 */
    XQ_CHECK(XObject_parent((XObject*)sub) == NULL);
    /* 挂后锚经 m_parentMenu 链指向 host ⇒ 快捷键可达。 */
    g_xmenuTriggeredCount = 0;
    xmenu_sendCtrlKey(host, (int)XKey_I);
    XQ_EQ_I64(g_xmenuTriggeredCount, 1);

    /* ② 父先亡：调用者继续持有子菜单——必须仍存活可用。 */
    XClassDelete((XClass*)root);
    XQ_CHECK_PTR(XMenu_menuAction(sub));
    XMenu_setTitle_2(sub, "插入幸存");
    extra = XMenu_addAction_2(sub, "追加项");
    XQ_CHECK_PTR(extra);
    XQ_EQ_I64(xmenu_count(sub), 2);
    XClassDelete((XClass*)extra);
    /* ③ 父亡 ⇒ 锚归还：快捷键不再可达（Qt：menuAction 失去挂载点）。 */
    g_xmenuTriggeredCount = 0;
    xmenu_sendCtrlKey(host, (int)XKey_I);
    XQ_EQ_I64(g_xmenuTriggeredCount, 0);

    XClassDelete((XClass*)sub);
    XClassDelete((XClass*)host);
}

/* ==================== XWidget/XMenuBar 借用动作的关联登记（F2 邻面） ====================
 * Qt 6.8 原文：QWidget::insertAction 在 qwidget.cpp:3182-3183 做
 *   `apriv->associatedObjects.append(this)`，removeAction 在 :3215-3216
 *   做 `removeAll(this)`；QMenu::clear 的删判据 qmenu.cpp:2222 只看
 *   `associatedObjects.isEmpty()`。
 * 旧行为：XAction 关联计数只在 XMenu/XToolBar 维护；XWidget 与 XMenuBar
 * 动作列表不登记 ⇒ 菜单拥有的动作被它们借用后计数仍为 1，拥有者 clear
 * 直接 XClassDelete ⇒ 借用方列表经 destroyed 自摘成空、指针悬垂。
 * 判据（旧实现全红）：借用后计数 1->2；拥有者 clear 后动作仍存活且仍在
 * 借用方列表；借用方摘除后计数归零。 */
XQ_TEST(XMenu, clearKeepsOwnedActionBorrowedByWidgetAndMenuBar)
{
    XMenu* owner;
    XWidget* holder;
    XMenuBar* bar;
    XAction* byWidget;
    XAction* byMenuBar;
    XVector* widgetActs;

    owner = XMenu_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, "拥有者");
    holder = XWidget_create(NULL, 0);
    XQ_REQUIRE(owner != NULL && holder != NULL);
    byWidget = XMenu_addAction_2(owner, "控件借用");
    XQ_REQUIRE(byWidget != NULL);
    XWidget_addAction(holder, byWidget);
    XQ_CHECK(XAction_associatedObjectCount(byWidget) == 2u); /* 旧: 1u */
#if XMENUBAR_ON
    bar = XMenuBar_create(NULL, 0);
    XQ_REQUIRE(bar != NULL);
    byMenuBar = XMenu_addAction_2(owner, "菜单栏借用");
    XQ_REQUIRE(byMenuBar != NULL);
    XMenuBar_insertAction(bar, NULL, byMenuBar); /* 借用注入（不取所有权） */
    XQ_CHECK(XAction_associatedObjectCount(byMenuBar) == 2u); /* 旧: 1u */
#else
    bar = NULL;
    byMenuBar = NULL;
#endif

    /* 拥有者 clear：两动作仍被其它容器展示 ⇒ 都保留本体。 */
    XMenu_clear(owner);
    XQ_EQ_I64(xmenu_count(owner), 0);
    XQ_CHECK(XAction_associatedObjectCount(byWidget) == 1u);
    XAction_setText_2(byWidget, "控件存活");
    XQ_EQ_STR(xmenu_text(byWidget), "控件存活");
    widgetActs = XWidget_actions(holder);
    XQ_REQUIRE(widgetActs != NULL);
    XQ_EQ_I64(XVector_size(widgetActs), 1);
    XQ_CHECK(XVector_At_Base(widgetActs, 0, XAction*) == byWidget);
    XClassDelete((XClass*)widgetActs);
#if XMENUBAR_ON
    XQ_CHECK(XAction_associatedObjectCount(byMenuBar) == 1u);
    XAction_setText_2(byMenuBar, "菜单栏存活");
    XQ_EQ_STR(xmenu_text(byMenuBar), "菜单栏存活");
    XQ_CHECK(XMenuBar_actionCount(bar) == 1);
#endif

    /* 借用方摘除：计数归零；动作本体由调用方释放（旧实现这里早已 UAF）。 */
    XWidget_removeAction(holder, byWidget);
    XQ_CHECK(XAction_associatedObjectCount(byWidget) == 0u);
#if XMENUBAR_ON
    XMenuBar_removeAction(bar, byMenuBar);
    XQ_CHECK(XAction_associatedObjectCount(byMenuBar) == 0u);
#endif

    XClassDelete((XClass*)byWidget);
#if XMENUBAR_ON
    XClassDelete((XClass*)byMenuBar);
    XClassDelete((XClass*)bar);
#endif
    XClassDelete((XClass*)holder);
    XClassDelete((XClass*)owner);
}

/* ==================== 拷贝路径的子菜单件所有权 ====================
 * 配对锁：addMenu(QMenu*) 改借用后，VXMenu_copy 深拷贝的子菜单件
 * （就地 XMenu_create + XClassCopy，由拷贝目标**自建**）必须显式挂为
 * 拷贝目标的子控件——自建即拥有（对标 addMenu(title) 的
 * new QMenu(title, this)），漏掉这步则拷贝目标析构泄漏整棵子菜单树。
 * 借用契约（qmenu.cpp:1862-1867）只约束调用者传入的菜单，不约束拷贝件。 */
XQ_TEST(XMenu, copyOwnsDeepCopiedSubmenu)
{
    XMenu* src;
    XMenu* srcSub;
    XMenu* dst;
    XAction* dstSubEntry;
    XMenu* dstSub;

    src = XMenu_create();
    XQ_REQUIRE(src != NULL);
    srcSub = XMenu_addMenu_2(src, "源子");
    XQ_REQUIRE(srcSub != NULL);
    dst = XMenu_create();
    XQ_REQUIRE(dst != NULL);
    XClassCopy(dst, src);
    XQ_EQ_I64(xmenu_count(dst), 1);
    dstSubEntry = XVector_At_Base(XMenu_actions(dst), 0, XAction*);
    XQ_CHECK_PTR(dstSubEntry);
    dstSub = XAction_menu(dstSubEntry);
    XQ_CHECK_PTR(dstSub);
    XQ_CHECK(dstSub != srcSub);                    /* 深拷贝，非借用 */
    /* 拷贝件归拷贝目标所有：随 dst 析构级联释放（借用回归时此断言红）。 */
    XQ_CHECK(XObject_parent((XObject*)dstSub) == (XObject*)dst);
    XClassDelete((XClass*)dst); /* 级联释放拷贝件（不泄漏） */
    XClassDelete((XClass*)src); /* srcSub 由 addMenu_2 创建 ⇒ 随 src 级联 */
}

#endif /* XGUI_ON && XWIDGET_ON && XMENU_ON && XACTION_ON */
