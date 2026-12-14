/**
 * @file       XAbstractScrollAreaAlignTest.c
 * @brief      XAbstractScrollArea × Qt 6.8 QAbstractScrollArea 对齐契约测试。
 * @details    对齐依据：
 *             - 头文件 /opt/Qt/6.8.3/gcc_64/include/QtWidgets/
 *               qabstractscrollarea.h（视口/双条/策略/角件/附加条控件/
 *               viewportMargins/viewportSizeHint/setupViewport）；
 *             - Qt 6.8.3 源码 qabstractscrollarea.cpp：
 *               maximumViewportSize（:533-547 只按 AlwaysOn 扣条厚）、
 *               scrollBarWidgets（:787-803 按 Left/Right/Top/Bottom
 *               四类过滤拼接）、setViewport（:491-514 NULL 建缺省视口、
 *               先 setupViewport 后删旧视口）、sizeHint（:1426-1447
 *               AdjustIgnored 为字面 256x192，其余用 viewportSizeHint）、
 *               minimumSizeHint（:1405-1423 条长 + 条厚 + 帧宽）、
 *               scrollContentsBy 缺省 `viewport()->update()`（:1328-1331）；
 *             - 本机 Qt 6.8.0 + Fusion + offscreen 实测：默认策略
 *               AsNeeded、maximumViewportSize 198x198（200x200 控件、
 *               AsNeeded）、vAlwaysOn ⇒ 宽 184；scrollBarWidgets 分类
 *               计数 left=1/top=1/right=0/left|top=2；setViewport(新件)
 *               旧视口同步销毁。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XFRAME_ON && XSCROLLBAR_ON && \
    XABSTRACTSCROLLAREA_ON

#include "XAbstractScrollArea.h"
#include "XAbstractScrollArea_Protected.h"
#include "XWidget.h"
#include "XWidget_Protected.h"
#include "XScrollBar.h"
#include "XAlignment.h"
#include "XClass.h"
#include "XCoreApplication.h"

/* ==================== ① 构造默认值 + 视口/滚动条几何 ==================== */

XQ_TEST(XAbstractScrollArea, defaultsAndGeometry)
{
    XAbstractScrollArea* area = XAbstractScrollArea_create(NULL, 0);
    XWidget* viewport;
    XScrollBar* vbar;
    XScrollBar* hbar;
    XSize maxVp;
    int frame;
    int vbarW;

    XQ_REQUIRE(area != NULL);
    viewport = XAbstractScrollArea_viewport(area);
    vbar = XAbstractScrollArea_verticalScrollBar(area);
    hbar = XAbstractScrollArea_horizontalScrollBar(area);
    XQ_CHECK_PTR(viewport);
    XQ_CHECK_PTR(vbar);
    XQ_CHECK_PTR(hbar);
    /* 视口/双条都是本控件的子控件（Qt init 同：viewport + 两容器）。 */
    XQ_CHECK(XWidget_parentWidget(viewport) == (XWidget*)area);
    XQ_CHECK(XWidget_parentWidget((XWidget*)vbar) == (XWidget*)area);

    /* 缺省策略 AsNeeded（qabstractscrollarea.cpp:545-560 文档口径）。 */
    XQ_EQ_I64(XAbstractScrollArea_verticalScrollBarPolicy(area),
              XScrollBarPolicy_AsNeeded);
    XQ_EQ_I64(XAbstractScrollArea_horizontalScrollBarPolicy(area),
              XScrollBarPolicy_AsNeeded);
    /* 缺省视口边距全 0（viewportMargins() 文档「By default all the
     * margins are zero」）。 */
    {
        XMargins m = XAbstractScrollArea_viewportMargins(area);
        XQ_CHECK(m.left == 0 && m.top == 0 && m.right == 0 && m.bottom == 0);
    }

    XWidget_resize((XWidget*)area, 200, 200);
    frame = 2 * XFrame_frameWidth((const XFrame*)area);
    /* 缺省帧为 NoFrame ⇒ frameWidth=0（Qt 的 QAbstractScrollArea 缺省
     * StyledPanel|Sunken、frameWidth=1；X 侧由 XFrame 缺省决定，本用例
     * 以实际帧宽参与断言，两种取值都成立）。 */
    XQ_CHECK(XFrame_frameWidth((const XFrame*)area) == 0);
    /* maximumViewportSize：尺寸 − 帧 − 边距，**只在 AlwaysOn 时**扣条厚
     * （qabstractscrollarea.cpp:533-547）。AsNeeded 下即使条亮着也不扣。 */
    maxVp = XAbstractScrollArea_maximumViewportSize(area);
    XQ_EQ_I64(maxVp.width, 200 - frame);
    XQ_EQ_I64(maxVp.height, 200 - frame);

    vbarW = XWidget_sizeHint_base((XWidget*)vbar).width;
    XQ_CHECK(vbarW > 0);
    XAbstractScrollArea_setVerticalScrollBarPolicy(area,
                                                   XScrollBarPolicy_AlwaysOn);
    maxVp = XAbstractScrollArea_maximumViewportSize(area);
    XQ_EQ_I64(maxVp.width, 200 - frame - vbarW);
    XQ_EQ_I64(maxVp.height, 200 - frame);
    /* 策略 AlwaysOn ⇒ 条不再处于「显式隐藏」态。不能用 isVisible 断言：
     * 本机 Qt 6.8 探针（offscreen）中 area 未 show 时
     * vbar->isVisible()==false（生效可见要求顶层可见），但
     * isHidden()==false；Qt 的 isVisibleTo(area) 也因条容器被显式隐藏
     * 而为 false——X 侧无容器层，等价判据是显式隐藏位。 */
    XQ_CHECK(!XWidget_isHidden((XWidget*)vbar));

    XClassDelete((XClass*)area);
}

/* ==================== ② viewportMargins / viewportSizeHint / sizeHint ==== */

XQ_TEST(XAbstractScrollArea, marginsAndSizeHint)
{
    XAbstractScrollArea* area = XAbstractScrollArea_create(NULL, 0);
    XWidget* viewport;
    XRect vpGeom;
    XSize hint;
    XSize vpHint;
    XMargins m;
    int frame;
    int vbarW;
    int hbarH;

    XQ_REQUIRE(area != NULL);
    viewport = XAbstractScrollArea_viewport(area);
    XWidget_resize((XWidget*)area, 200, 200);
    frame = 2 * XFrame_frameWidth((const XFrame*)area);

    /* setViewportMargins 原样存四向（Qt 不钳负值），视口几何同步内收
     * （qabstractscrollarea.cpp:819-857 + layoutChildren 的 adjust）。 */
    XAbstractScrollArea_setViewportMargins(area, 10, 5, 20, 7);
    m = XAbstractScrollArea_viewportMargins(area);
    XQ_CHECK(m.left == 10 && m.top == 5 && m.right == 20 && m.bottom == 7);
    vpGeom = XWidget_geometry(viewport);
    XQ_EQ_I64(vpGeom.x, 10);
    XQ_EQ_I64(vpGeom.y, 5);
    XQ_EQ_I64(vpGeom.width, 200 - 30 - frame);
    XQ_EQ_I64(vpGeom.height, 200 - 12 - frame);
    XQ_EQ_I64(XAbstractScrollArea_maximumViewportSize(area).width,
              vpGeom.width);
    /* 负值不再钳 0（Qt 同：负边距等价向外扩边）。 */
    XAbstractScrollArea_setViewportMargins(area, -4, 0, 0, 0);
    m = XAbstractScrollArea_viewportMargins(area);
    XQ_EQ_I64(m.left, -4);
    XAbstractScrollArea_setViewportMargins(area, 0, 0, 0, 0);

    /* viewportSizeHint 缺省：视口自身 sizeHint 有效则用它
     * （qabstractscrollarea.cpp:1450-1462）。 */
    {
        XSize vpOwn;
        XSize_init(&vpOwn, 120, 80);
        XWidget_setSizeHint(viewport, &vpOwn);
        XQ_EQ_I64(XAbstractScrollArea_viewportSizeHint_base(area).width, 120);
        XQ_EQ_I64(XAbstractScrollArea_viewportSizeHint_base(area).height, 80);
    }

    /* sizeHint：AdjustIgnored ⇒ 控件缓存的缺省首选尺寸 256x192（Qt 字面
     * 常量 qabstractscrollarea.cpp:1430-1431）；改用 AdjustToContents 后
     * = 帧 + 条厚（可见时）+ viewportSizeHint。 */
    hint = XWidget_sizeHint_base((const XWidget*)area);
    XQ_EQ_I64(hint.width, 256);
    XQ_EQ_I64(hint.height, 192);

    XAbstractScrollArea_setSizeAdjustPolicy(
        area, XAbstractScrollAreaSizeAdjustPolicy_AdjustToContents);
    XQ_EQ_I64(XAbstractScrollArea_sizeAdjustPolicy(area),
              XAbstractScrollAreaSizeAdjustPolicy_AdjustToContents);
    vpHint = XAbstractScrollArea_viewportSizeHint_base(area);
    XQ_EQ_I64(vpHint.width, 120);
    /* AsNeeded 且条隐藏 ⇒ 不计条厚。 */
    hint = XWidget_sizeHint_base((const XWidget*)area);
    XQ_EQ_I64(hint.width, frame + 120);
    XQ_EQ_I64(hint.height, frame + 80);

    vbarW = XWidget_sizeHint_base((XWidget*)
        XAbstractScrollArea_verticalScrollBar(area)).width;
    hbarH = XWidget_sizeHint_base((XWidget*)
        XAbstractScrollArea_horizontalScrollBar(area)).height;
    XQ_CHECK(vbarW > 0 && hbarH > 0);
    XAbstractScrollArea_setVerticalScrollBarPolicy(area,
                                                   XScrollBarPolicy_AlwaysOn);
    XAbstractScrollArea_setHorizontalScrollBarPolicy(area,
                                                     XScrollBarPolicy_AlwaysOn);
    hint = XWidget_sizeHint_base((const XWidget*)area);
    XQ_EQ_I64(hint.width, frame + vbarW + 120);
    XQ_EQ_I64(hint.height, frame + hbarH + 80);

    /* minimumSizeHint = 水平条长 + 垂直条厚 + 帧宽 / 垂直条长 + 水平条厚 + 帧宽
     * （qabstractscrollarea.cpp:1405-1423）。 */
    XQ_EQ_I64(XWidget_minimumSizeHint_base((const XWidget*)area).width,
              XWidget_sizeHint_base((XWidget*)
                  XAbstractScrollArea_horizontalScrollBar(area)).width +
                  vbarW + frame);
    XQ_EQ_I64(XWidget_minimumSizeHint_base((const XWidget*)area).height,
              XWidget_sizeHint_base((XWidget*)
                  XAbstractScrollArea_verticalScrollBar(area)).height +
                  hbarH + frame);

    /* setupViewport 缺省为空操作（qabstractscrollarea.cpp:1498-1501）；
     * 唯一入口 `_base` 即分派（2026-11-14 契约收口）。 */
    XAbstractScrollArea_setupViewport_base(area, viewport);

    XClassDelete((XClass*)area);
}

/* ==================== ③ 附加条控件分类过滤 + 角件 ==================== */

XQ_TEST(XAbstractScrollArea, scrollBarWidgetsAndCorner)
{
    XAbstractScrollArea* area = XAbstractScrollArea_create(NULL, 0);
    XWidget* leftWidget = XWidget_create(NULL, 0);
    XWidget* topWidget = XWidget_create(NULL, 0);
    XWidget* corner = XWidget_create(NULL, 0);
    XWidget* corner2 = XWidget_create(NULL, 0);
    const XWidget** list;

    XQ_REQUIRE(area != NULL);
    XQ_REQUIRE(leftWidget && topWidget && corner && corner2);
    XWidget_resize((XWidget*)area, 200, 200);

    /* 归槽口径按 Qt（qabstractscrollarea.cpp:762-785）：Left/Right 归水平
     * 条带、Top/Bottom 归垂直条带；控件被 reparent 成本控件子控件。 */
    XAbstractScrollArea_addScrollBarWidget(area, leftWidget,
                                           XAlignment_Left);
    XAbstractScrollArea_addScrollBarWidget(area, topWidget, XAlignment_Top);
    XQ_CHECK(XWidget_parentWidget(leftWidget) == (XWidget*)area);

    /* 查询按对齐分类过滤（qabstractscrollarea.cpp:787-803：Left → 水平
     * 条带左区、Top → 垂直条带上区、Right 未加过 ⇒ 空）。 */
    list = XAbstractScrollArea_scrollBarWidgets(area, XAlignment_Left);
    XQ_CHECK_PTR(list);
    XQ_CHECK(list[0] == leftWidget && list[1] == NULL);
    list = XAbstractScrollArea_scrollBarWidgets(area, XAlignment_Top);
    XQ_CHECK(list && list[0] == topWidget && list[1] == NULL);
    list = XAbstractScrollArea_scrollBarWidgets(area, XAlignment_Right);
    XQ_CHECK(list && list[0] == NULL);
    /* 组合查询：按 Left→Right→Top→Bottom 顺序拼接（本例只剩两类）。 */
    list = XAbstractScrollArea_scrollBarWidgets(
        area, XAlignment_Left | XAlignment_Top);
    XQ_CHECK(list && list[0] == leftWidget && list[1] == topWidget &&
             list[2] == NULL);

    /* 角件：setCornerWidget reparent 归本控件（qabstractscrollarea.cpp:
     * 709-728）；换件只隐藏旧件不销毁；NULL 清除。 */
    XAbstractScrollArea_setCornerWidget(area, corner);
    XQ_CHECK(XAbstractScrollArea_cornerWidget(area) == corner);
    XQ_CHECK(XWidget_parentWidget(corner) == (XWidget*)area);
    XAbstractScrollArea_setCornerWidget(area, corner2);
    XQ_CHECK(XAbstractScrollArea_cornerWidget(area) == corner2);
    XQ_CHECK(!XWidget_isVisible(corner));
    XAbstractScrollArea_setCornerWidget(area, NULL);
    XQ_CHECK(XAbstractScrollArea_cornerWidget(area) == NULL);
    XQ_CHECK(!XWidget_isVisible(corner2));

    XClassDelete((XClass*)corner);
    XClassDelete((XClass*)corner2);
    XClassDelete((XClass*)area);
}

/* ==================== ④ 视口换装（含 NULL 建缺省视口 + 回收时机二分） ==================== */

/* [B8①] 旧视口 destroyed 记账（同 XObjectAlignTest 的 xqSlot_destroyed
 * 套路；Direct 连接 ⇒ 槽体与析构同帧，可区分同步删与 deleteLater）。 */
static int g_asaViewportDestroyedHits = 0;

static void xqAsaSlot_viewportDestroyed(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_asaViewportDestroyedHits;
}

XQ_TEST(XAbstractScrollArea, viewportReplacement)
{
    XAbstractScrollArea* area = XAbstractScrollArea_create(NULL, 0);
    XWidget* oldViewport;
    XWidget* newViewport;

    XQ_REQUIRE(area != NULL);
    oldViewport = XAbstractScrollArea_viewport(area);
    XQ_REQUIRE(oldViewport != NULL);

    /* 显式新视口：接管并 reparent、设为焦点代理；旧视口回收（回收时机
     * 按派发期二分，qabstractscrollarea.cpp:491-514 + B8①）。 */
    newViewport = XWidget_create(NULL, 0);
    XQ_REQUIRE(newViewport != NULL);
    g_asaViewportDestroyedHits = 0;
    XQ_CHECK(XObject_connect((XObject*)oldViewport,
                             XSignal(XObject_destroyed_signal),
                             (XObject*)area, xqAsaSlot_viewportDestroyed,
                             XConnectionType_Direct) != NULL);
    /* 直排装配代码 = 非派发期 ⇒ 同步删：destroyed 在 setViewport 调用
     * 内帧同步到达（对标 qabstractscrollarea.cpp:512 `delete oldViewport`）。 */
    XAbstractScrollArea_setViewport(area, newViewport);
    XQ_EQ_I64(g_asaViewportDestroyedHits, 1);
    XQ_CHECK(XAbstractScrollArea_viewport(area) == newViewport);
    XQ_CHECK(XWidget_parentWidget(newViewport) == (XWidget*)area);
    XQ_CHECK(XWidget_focusProxy(newViewport) == (XWidget*)area);

    /* NULL ⇒ 新建缺省视口（Qt 明确支持；此前直接忽略）；上一轮的
     * newViewport 同步回收（同非派发期口径）。 */
    g_asaViewportDestroyedHits = 0;
    XQ_CHECK(XObject_connect((XObject*)newViewport,
                             XSignal(XObject_destroyed_signal),
                             (XObject*)area, xqAsaSlot_viewportDestroyed,
                             XConnectionType_Direct) != NULL);
    XAbstractScrollArea_setViewport(area, NULL);
    XQ_EQ_I64(g_asaViewportDestroyedHits, 1);
    XQ_CHECK(XAbstractScrollArea_viewport(area) != NULL);
    XQ_CHECK(XAbstractScrollArea_viewport(area) != newViewport);
    XQ_CHECK(XWidget_parentWidget(XAbstractScrollArea_viewport(area)) ==
             (XWidget*)area);

    XClassDelete((XClass*)area);
}

/** @brief [B8①] 派发期换装子类：在视口自身的事件钩子里换视口——复刻
 *         UAF 高危栈「视口事件 → viewportEvent 槽 → setViewport」（sendEvent
 *         到视口 → 事件过滤器 → viewportEvent 虚槽，过滤器/notify 帧在
 *         setViewport 返回后还要碰视口对象）。 */
XCLASS_DEFINE_BEGING(XQViewportSwapArea)
XCLASS_DEFINE_EXTEND_END(XQViewportSwapArea, XAbstractScrollArea)

typedef struct XQViewportSwapArea
{
    XAbstractScrollArea m_base; /**< 基类；必须是第一个。 */
    XWidget* pendingViewport;   /**< 钩子内换装的目标视口（借用；NULL=不换）。 */
    int swaps;                  /**< 换装执行计数。 */
} XQViewportSwapArea;

static bool xq_vpSwap_viewportEvent(XAbstractScrollArea* self, XEvent* event)
{
    XQViewportSwapArea* area = (XQViewportSwapArea*)self;
    if (!area || !event) return false;
    if (XEvent_type(event) == XEVENT_TYPE_USER && area->pendingViewport) {
        XAbstractScrollArea_setViewport(self, area->pendingViewport);
        area->pendingViewport = NULL;
        ++area->swaps;
        return true;
    }
    return false;
}

XVtable* XQViewportSwapArea_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQViewportSwapArea)
    XVTABLE_INHERIT_XCLASS(XAbstractScrollArea);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractScrollArea_ViewportEvent,
                             xq_vpSwap_viewportEvent);
    return XVTABLE_DEFAULT;
}

static void xq_vpSwap_init(XQViewportSwapArea* self)
{
    XMemset(self, 0, sizeof(*self));
    XAbstractScrollArea_init(&self->m_base, NULL, 0);
    XClassSetVtable(self, XQViewportSwapArea);
    Set_Class_Memory(self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(self, false);
}

/** @brief [B8①] 派发期二分锁：非派发期同步删（旧指针失效、无崩溃），
 *         派发期（视口自身事件帧内被换）仍 deleteLater 防 UAF。 */
XQ_TEST(XAbstractScrollArea, viewportReplacementSyncDeleteInDispatch)
{
    XQViewportSwapArea area;
    XWidget* vp0;
    XWidget* vp1;
    XWidget* vp2;
    XEvent ev;

    xq_vpSwap_init(&area);
    XWidget_resize((XWidget*)&area, 200, 200);
    vp0 = XAbstractScrollArea_viewport(&area.m_base);
    XQ_REQUIRE(vp0 != NULL);

    /* ① 非派发期（直排装配代码）：换上 vp1 ⇒ vp0 同步删——destroyed
     * 在调用内帧到达（无需冲刷），换装后新视口立即就位。 */
    vp1 = XWidget_create(NULL, 0);
    XQ_REQUIRE(vp1 != NULL);
    g_asaViewportDestroyedHits = 0;
    XQ_CHECK(XObject_connect((XObject*)vp0, XSignal(XObject_destroyed_signal),
                             (XObject*)&area, xqAsaSlot_viewportDestroyed,
                             XConnectionType_Direct) != NULL);
    XAbstractScrollArea_setViewport(&area.m_base, vp1);
    XQ_EQ_I64(g_asaViewportDestroyedHits, 1);   /* vp0 已同步销毁（失效）。 */
    XQ_CHECK(XAbstractScrollArea_viewport(&area.m_base) == vp1);

    /* ② 派发期：在 vp1 自己的事件帧内换上 vp2 ⇒ vp1 必须 deleteLater
     * （帧返回途中过滤器循环/notify 还要碰视口结构体，同步删即 UAF）。
     * 旧指针失效判据 = destroyed 尚未到（对象还活着）+ 冲刷后才到。 */
    vp2 = XWidget_create(NULL, 0);
    XQ_REQUIRE(vp2 != NULL);
    XQ_CHECK(XObject_connect((XObject*)vp1, XSignal(XObject_destroyed_signal),
                             (XObject*)&area, xqAsaSlot_viewportDestroyed,
                             XConnectionType_Direct) != NULL);
    area.pendingViewport = vp2;
    XEvent_init(&ev, XEVENT_TYPE_USER);
    (void)XCoreApplication_sendEvent((XObject*)vp1, &ev);
    XClassDeinit((XClass*)&ev);
    XQ_EQ_I64(area.swaps, 1);
    XQ_EQ_I64(g_asaViewportDestroyedHits, 1);   /* 派发期内 vp1 未被删。 */
    XQ_CHECK(XAbstractScrollArea_viewport(&area.m_base) == vp2);

    /* ③ 冲刷延迟删除：vp1 的 destroyed 此刻才到（deferred 语义兑现）。 */
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
    XQ_EQ_I64(g_asaViewportDestroyedHits, 2);

    XClassDeinit((XClass*)&area);
}

/* ==================== ⑤ 视口事件入口 viewportEvent（gap #171） ======== */

XCLASS_DEFINE_BEGING(XQViewportEventArea)
XCLASS_DEFINE_EXTEND_END(XQViewportEventArea, XAbstractScrollArea)

/** @brief 覆盖 viewportEvent 的测试子类。 */
typedef struct XQViewportEventArea
{
    XAbstractScrollArea m_base; /**< 基类；必须是第一个。 */
    int forwarded;              /**< 未被消费的视口事件计数。 */
    int consumed;               /**< 被消费的视口事件计数。 */
} XQViewportEventArea;

/** @brief 子类视口事件入口：USER 事件消费，其余计数后交基类口径
 *         （XClass_Parent 查基类虚表槽；2026-11-14 契约：
 *         viewportEvent_base 已是分派入口，槽内直调会自递归）。 */
static bool xq_vpArea_viewportEvent(XAbstractScrollArea* self, XEvent* event)
{
    XQViewportEventArea* area = (XQViewportEventArea*)self;
    if (!area || !event) return false;
    if (XEvent_type(event) == XEVENT_TYPE_USER) {
        ++area->consumed;
        return true; /* 消费：不再投递给视口自身。 */
    }
    ++area->forwarded;
    return XClass_Parent(XAbstractScrollArea,
                         EXAbstractScrollArea_ViewportEvent,
                         bool (*)(XAbstractScrollArea*, XEvent*))(self,
                                                                  event);
}

XVtable* XQViewportEventArea_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQViewportEventArea)
    XVTABLE_INHERIT_XCLASS(XAbstractScrollArea);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractScrollArea_ViewportEvent,
                             xq_vpArea_viewportEvent);
    return XVTABLE_DEFAULT;
}

static void xq_vpArea_init(XQViewportEventArea* self)
{
    XMemset(self, 0, sizeof(*self));
    XAbstractScrollArea_init(&self->m_base, NULL, 0);
    XClassSetVtable(self, XQViewportEventArea);
    Set_Class_Memory(self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(self, false);
}

XQ_TEST(XAbstractScrollArea, viewportEventHook)
{
    XQViewportEventArea area;
    XWidget* viewport;
    XWidget* viewport2;
    XEvent ev;
    bool handled;
    int consumedBefore;
    int forwardedBefore;

    xq_vpArea_init(&area);
    XWidget_resize((XWidget*)&area, 200, 200);
    viewport = XAbstractScrollArea_viewport(&area.m_base);
    XQ_REQUIRE(viewport != NULL);

    /* 缺省基类口径：不消费（经 XClass_Parent 取基类虚表槽——基类缺省
     * 恒 false；本对象已重载虚槽，分派入口会进子类槽消费 USER 事件）。 */
    XEvent_init(&ev, XEVENT_TYPE_USER);
    XQ_CHECK(!XClass_Parent(XAbstractScrollArea,
                            EXAbstractScrollArea_ViewportEvent,
                            bool (*)(XAbstractScrollArea*, XEvent*))(
        &area.m_base, &ev));
    XClassDeinit((XClass*)&ev);

    /* 视口事件先经 viewportEvent 虚槽（对标 QAbstractScrollAreaFilter，
     * qabstractscrollarea.cpp:1036-1077 / qabstractscrollarea_p.h）。
     * 布局期视口改尺寸等内部事件同样会经本入口（这正是「视口事件全部转给
     * 钩子」的语义），故断言取**增量**而非绝对值。 */
    consumedBefore = area.consumed;
    forwardedBefore = area.forwarded;
    XEvent_init(&ev, XEVENT_TYPE_USER);
    handled = XCoreApplication_sendEvent((XObject*)viewport, &ev);
    XQ_CHECK_MSG(handled, "viewportEvent 返回 true 时事件应被消费");
    XQ_EQ_I64(area.consumed, consumedBefore + 1);
    XQ_EQ_I64(area.forwarded, forwardedBefore);
    XClassDeinit((XClass*)&ev);

    /* 未被消费的事件继续投递给视口（返回 false 只表示「不拦」）。 */
    consumedBefore = area.consumed;
    forwardedBefore = area.forwarded;
    XEvent_init(&ev, (XEventType)((int)XEVENT_TYPE_USER + 1));
    (void)XCoreApplication_sendEvent((XObject*)viewport, &ev);
    XQ_EQ_I64(area.forwarded, forwardedBefore + 1);
    XQ_EQ_I64(area.consumed, consumedBefore);
    XClassDeinit((XClass*)&ev);

    /* setViewport 换视口后过滤器同样装到新视口（qabstractscrollarea.cpp:501）。 */
    viewport2 = XWidget_create(NULL, 0);
    XQ_REQUIRE(viewport2 != NULL);
    XAbstractScrollArea_setViewport(&area.m_base, viewport2);
    consumedBefore = area.consumed;
    XEvent_init(&ev, XEVENT_TYPE_USER);
    handled = XCoreApplication_sendEvent((XObject*)viewport2, &ev);
    XQ_CHECK(handled);
    XQ_EQ_I64(area.consumed, consumedBefore + 1);
    XClassDeinit((XClass*)&ev);

    XClassDeinit((XClass*)&area);
}

/* ==================== ⑥ 滚动条替换迁移属性（gap #173） ================= */

XQ_TEST(XAbstractScrollArea, scrollBarReplacementMigrates)
{
    XAbstractScrollArea* area = XAbstractScrollArea_create(NULL, 0);
    XScrollBar* oldBar;
    XScrollBar* newBar;
    int oldMax;

    XQ_REQUIRE(area != NULL);
    XWidget_resize((XWidget*)area, 200, 200);
    XAbstractScrollArea_setContentSize(area, 400, 400);
    oldBar = XAbstractScrollArea_verticalScrollBar(area);
    XQ_REQUIRE(oldBar != NULL);
    oldMax = XScrollBar_maximum(oldBar);
    XQ_CHECK(oldMax > 0);

    XScrollBar_setValue(oldBar, 50);
    XScrollBar_setSingleStep(oldBar, 7);
    XScrollBar_setInvertedAppearance(oldBar, true);
    XScrollBar_setInvertedControls(oldBar, true);
    XScrollBar_setTracking(oldBar, false);
    XScrollBar_setSliderDown(oldBar, true);

    newBar = XScrollBar_create_2(
        (int)XGuiOrientation_Vertical, NULL, 0);
    XQ_REQUIRE(newBar != NULL);
    XAbstractScrollArea_setVerticalScrollBar(area, newBar);

    /* 对标 QAbstractScrollAreaPrivate::replaceScrollBar（qabstractscrollarea.
     * cpp:601-660）：新条接管旧条的滑块属性，旧条销毁。 */
    XQ_CHECK(XAbstractScrollArea_verticalScrollBar(area) == newBar);
    XQ_CHECK(XWidget_parentWidget((XWidget*)newBar) == (XWidget*)area);
    XQ_EQ_I64(XScrollBar_singleStep(newBar), 7);
    XQ_CHECK(XScrollBar_invertedAppearance(newBar));
    XQ_CHECK(XScrollBar_invertedControls(newBar));
    XQ_CHECK(!XScrollBar_hasTracking(newBar));
    XQ_CHECK(XScrollBar_isSliderDown(newBar));
    XQ_EQ_I64(XScrollBar_value(newBar), 50);
    /* 范围/页步由本区的排布按当前内容与视口重算（与旧条此前的值同源），
     * 迁移后再排布不改变可滚动区间。 */
    XQ_EQ_I64(XScrollBar_maximum(newBar), oldMax);

    /* 新条已接回 valueChanged → scrollContentsBy：改值不崩且仍被钳位。 */
    XScrollBar_setValue(newBar, oldMax + 100);
    XQ_EQ_I64(XScrollBar_value(newBar), oldMax);

    XClassDelete((XClass*)area); /* 新条为其子控件，级联释放。 */
}

/* ==================== ⑦ 帧宽参与视口几何与最大视口（gap #175） ========= */

XQ_TEST(XAbstractScrollArea, frameInsetsViewport)
{
    XAbstractScrollArea* area = XAbstractScrollArea_create(NULL, 0);
    XWidget* viewport;
    XRect vp;
    XSize maxVp;
    int fw;

    XQ_REQUIRE(area != NULL);
    XWidget_resize((XWidget*)area, 200, 200);
    /* 缺省 NoFrame ⇒ frameWidth=0（既有行为）；换成 StyledPanel 后帧宽非 0，
     * 视口与 maximumViewportSize 都必须扣帧（qabstractscrollarea.cpp:
     * 535-541 `size() - QSize(f + left + right, ...)`）。 */
    XFrame_setFrameStyle((XFrame*)area,
                         XFrameShape_StyledPanel | XFrameShadow_Sunken);
    XAbstractScrollArea_resizeEvent_base(area);
    fw = XFrame_frameWidth((const XFrame*)area);
    XQ_CHECK_MSG(fw > 0, "StyledPanel 帧宽应非 0（实得 %d）", fw);
    viewport = XAbstractScrollArea_viewport(area);
    XQ_REQUIRE(viewport != NULL);
    vp = XWidget_geometry(viewport);
    XQ_EQ_I64(vp.x, fw);
    XQ_EQ_I64(vp.y, fw);
    XQ_EQ_I64(vp.width, 200 - 2 * fw);
    XQ_EQ_I64(vp.height, 200 - 2 * fw);
    maxVp = XAbstractScrollArea_maximumViewportSize(area);
    XQ_EQ_I64(maxVp.width, 200 - 2 * fw);
    XQ_EQ_I64(maxVp.height, 200 - 2 * fw);

    /* 帧 + 视口边距叠加（Qt：size - 2f - margins）。 */
    XAbstractScrollArea_setViewportMargins(area, 4, 3, 2, 1);
    maxVp = XAbstractScrollArea_maximumViewportSize(area);
    XQ_EQ_I64(maxVp.width, 200 - 2 * fw - 6);
    XQ_EQ_I64(maxVp.height, 200 - 2 * fw - 4);

    XClassDelete((XClass*)area);
}

/* ==================== ⑧ 条容器计入最小尺寸（gap #174） ================= */

XQ_TEST(XAbstractScrollArea, scrollBarWidgetInMinimumSizeHint)
{
    XAbstractScrollArea* area = XAbstractScrollArea_create(NULL, 0);
    XWidget* leftWidget;
    XSize before;
    XSize after;
    XSize hint;

    XQ_REQUIRE(area != NULL);
    XWidget_resize((XWidget*)area, 200, 200);
    before = XWidget_minimumSizeHint_base((const XWidget*)area);

    /* 水平条带（Left 对齐）追加一个 30px 宽的控件：对标 Qt 的
     * QAbstractScrollAreaScrollBarContainer::sizeHint（容器是
     * [左件][滚动条][右件] 线性布局，宽度相加），minimumSizeHint 的宽
     * （qabstractscrollarea.cpp:1417）随之 +30。 */
    leftWidget = XWidget_create(NULL, 0);
    XQ_REQUIRE(leftWidget != NULL);
    XWidget_resize(leftWidget, 30, 20);
    XAbstractScrollArea_addScrollBarWidget(area, leftWidget,
                                           XAlignment_Left);
    after = XWidget_minimumSizeHint_base((const XWidget*)area);
    XQ_EQ_I64(after.width, before.width + 30);
    XQ_EQ_I64(after.height, before.height);

    /* 垂直条带（Top 对齐）的控件只加高（Qt 垂直容器高度相加）。 */
    {
        XWidget* topWidget = XWidget_create(NULL, 0);
        XQ_REQUIRE(topWidget != NULL);
        XWidget_resize(topWidget, 20, 25);
        XAbstractScrollArea_addScrollBarWidget(area, topWidget,
                                               XAlignment_Top);
        hint = XWidget_minimumSizeHint_base((const XWidget*)area);
        XQ_EQ_I64(hint.height, after.height + 25);
        XQ_EQ_I64(hint.width, after.width);
    }

    XClassDelete((XClass*)area);
}

/* ==================== ⑨ 条/角件显隐：判同值下发的状态收敛 ============ */

XQ_TEST(XAbstractScrollArea, scrollBarVisibilityConverges)
{
    XAbstractScrollArea* area = XAbstractScrollArea_create(NULL, 0);
    XWidget* vbar;
    XWidget* hbar;
    XWidget* corner;

    XQ_REQUIRE(area != NULL);
    XWidget_resize((XWidget*)area, 200, 200);
    vbar = (XWidget*)XAbstractScrollArea_verticalScrollBar(area);
    hbar = (XWidget*)XAbstractScrollArea_horizontalScrollBar(area);
    XQ_REQUIRE(vbar != NULL && hbar != NULL);

    /* 无内容 ⇒ 双条缺省显式隐藏（init 落位）。 */
    XQ_CHECK(XWidget_isHidden(vbar));
    XQ_CHECK(XWidget_isHidden(hbar));

    /* 内容超出视口 ⇒ 双条显示；热路径（resizeEvent/setContentSize）同值
     * 重放若干拍，显式隐藏位必须稳定（updateScrollBars 对条显隐判同值
     * 跳过后，状态仍与实际期望一致）。 */
    XAbstractScrollArea_setContentSize(area, 400, 400);
    XQ_CHECK(!XWidget_isHidden(vbar));
    XQ_CHECK(!XWidget_isHidden(hbar));
    XAbstractScrollArea_resizeEvent_base(area);
    XAbstractScrollArea_resizeEvent_base(area);
    XQ_CHECK(!XWidget_isHidden(vbar));
    XQ_CHECK(!XWidget_isHidden(hbar));

    /* 内容回缩 ⇒ 双条隐藏；再重放仍隐藏，再放大能重新显示（显隐位
     * 不得因判同值跳过而脱钩）。 */
    XAbstractScrollArea_setContentSize(area, 10, 10);
    XQ_CHECK(XWidget_isHidden(vbar));
    XQ_CHECK(XWidget_isHidden(hbar));
    XAbstractScrollArea_resizeEvent_base(area);
    XQ_CHECK(XWidget_isHidden(vbar));
    XQ_CHECK(XWidget_isHidden(hbar));
    XAbstractScrollArea_setContentSize(area, 400, 400);
    XQ_CHECK(!XWidget_isHidden(vbar));
    XQ_CHECK(!XWidget_isHidden(hbar));

    /* 角件随「双条齐显」收敛：齐显 ⇒ 可见；单条隐去 ⇒ 隐藏；恢复 ⇒
     * 可见（xasa_layout 的判同值分支与显隐翻转路径同终态）。 */
    corner = XWidget_create(NULL, 0);
    XQ_REQUIRE(corner != NULL);
    XAbstractScrollArea_setCornerWidget(area, corner);
    XQ_CHECK(!XWidget_isHidden(corner));
    XAbstractScrollArea_setVerticalScrollBarPolicy(
        area, XScrollBarPolicy_AlwaysOff);
    XQ_CHECK(XWidget_isHidden(vbar));
    XQ_CHECK(!XWidget_isHidden(hbar));
    XQ_CHECK(XWidget_isHidden(corner));
    XAbstractScrollArea_setVerticalScrollBarPolicy(
        area, XScrollBarPolicy_AsNeeded);
    XQ_CHECK(!XWidget_isHidden(vbar));
    XQ_CHECK(!XWidget_isHidden(hbar));
    XQ_CHECK(!XWidget_isHidden(corner));

    XClassDelete((XClass*)area);
}

/* ==================== ⑩ 附加条控件对齐分类：Qt 两正交位镜像 ==========
 * [2026-12-10 对齐根修] 对标 qabstractscrollarea.cpp:764-773：
 *   容器 = (Left||Right) ? 水平 : 垂直；端点 = (Right||Bottom) ?
 *   LogicalRight : LogicalLeft；垂直容器 LogicalLeft = 条**上方**条带
 *   （TopToBottom 布局、条先入，cpp:151/156-162）。
 * 锁死三类旧行为（首命中级联 + BOTTOM 兜底）：
 *   ① 无四标志对齐（0）旧兜底落 BOTTOM => 新必须落 TOP 条带；
 *   ② 非四标志对齐（HCenter，两未设位与 0 同空）同 ①；
 *   ③ Left|Bottom 旧首命中 LEFT、Top|Bottom 旧落 TOP => 新必须按
 *      端点式分别落水平右条带/垂直下条带。 */
XQ_TEST(XAbstractScrollArea, scrollBarWidgetAlignmentBands)
{
    XAbstractScrollArea* area = XAbstractScrollArea_create(NULL, 0);
    XWidget* noneWidget;   /* 无四标志对齐（0）。 */
    XWidget* centerWidget; /* 非四标志对齐（HCenter）。 */
    XWidget* comboWidget;  /* Left|Bottom 组合。 */
    XWidget* vcomboWidget; /* Top|Bottom 组合。 */
    XWidget* vbar;
    XWidget* hbar;
    const XWidget** list;

    XQ_REQUIRE(area != NULL);
    XWidget_resize((XWidget*)area, 200, 200);
    XAbstractScrollArea_setVerticalScrollBarPolicy(area,
                                                   XScrollBarPolicy_AlwaysOn);
    XAbstractScrollArea_setHorizontalScrollBarPolicy(area,
                                                     XScrollBarPolicy_AlwaysOn);
    vbar = (XWidget*)XAbstractScrollArea_verticalScrollBar(area);
    hbar = (XWidget*)XAbstractScrollArea_horizontalScrollBar(area);
    XQ_REQUIRE(vbar != NULL && hbar != NULL);
    noneWidget = XWidget_create(NULL, 0);
    centerWidget = XWidget_create(NULL, 0);
    comboWidget = XWidget_create(NULL, 0);
    vcomboWidget = XWidget_create(NULL, 0);
    XQ_REQUIRE(noneWidget && centerWidget && comboWidget && vcomboWidget);
    XWidget_resize(noneWidget, 24, 20);
    XWidget_resize(centerWidget, 24, 20);
    XWidget_resize(comboWidget, 24, 20);
    XWidget_resize(vcomboWidget, 24, 20);

    /* ① 无对齐（0）：查询面按 scrollBarWidgets 四类过滤
     * （qabstractscrollarea.cpp:787-803，AlignTop <-> 垂直容器
     * LogicalLeft）——Top 掩码可枚举、Bottom 掩码枚举不到。 */
    XAbstractScrollArea_addScrollBarWidget(area, noneWidget, 0);
    list = XAbstractScrollArea_scrollBarWidgets(area, XAlignment_Top);
    XQ_CHECK(list && list[0] == noneWidget && list[1] == NULL);
    list = XAbstractScrollArea_scrollBarWidgets(area, XAlignment_Bottom);
    XQ_CHECK(list && list[0] == NULL);

    /* ② HCenter（0x04）：orientation 看 Left/Right、position 看
     * Right/Bottom 的存在性（cpp:764-773）=> 同落垂直上条带，且与
     * ① 按登记序并列。 */
    XAbstractScrollArea_addScrollBarWidget(area, centerWidget,
                                           (int)XAlignment_HCenter);
    list = XAbstractScrollArea_scrollBarWidgets(area, XAlignment_Top);
    XQ_CHECK(list && list[0] == noneWidget && list[1] == centerWidget &&
             list[2] == NULL);

    /* ③ Left|Bottom：容器=水平（Left 在）、端点=逻辑右（Bottom 在）
     * => 水平右条带（旧级联首命中 Left 落左条带）。 */
    XAbstractScrollArea_addScrollBarWidget(area, comboWidget,
                                           (int)XAlignment_Left |
                                               (int)XAlignment_Bottom);
    list = XAbstractScrollArea_scrollBarWidgets(area, XAlignment_Right);
    XQ_CHECK(list && list[0] == comboWidget && list[1] == NULL);
    list = XAbstractScrollArea_scrollBarWidgets(area, XAlignment_Left);
    XQ_CHECK(list && list[0] == NULL);

    /* ④ Top|Bottom：容器=垂直、端点=逻辑右 => 垂直下条带（旧级联落
     * TOP）。 */
    XAbstractScrollArea_addScrollBarWidget(area, vcomboWidget,
                                           (int)XAlignment_Top |
                                               (int)XAlignment_Bottom);
    list = XAbstractScrollArea_scrollBarWidgets(area, XAlignment_Bottom);
    XQ_CHECK(list && list[0] == vcomboWidget && list[1] == NULL);
    list = XAbstractScrollArea_scrollBarWidgets(area, XAlignment_Top);
    XQ_CHECK(list && list[0] == noneWidget && list[1] == centerWidget &&
             list[2] == NULL);

    /* 几何面（AlwaysOn 下条带随排布落位）：① 的件与竖条同列同顶
     * （xasa_layout 垂直条带 TOP 分支 y=条顶 oy；旧行为落 y=oy+h-ch）；
     * ③ 的件贴行右缘（RIGHT 条带 x=ox+w-cw；旧行为落 x=ox 左端）；
     * ④ 的件贴列底缘（BOTTOM 条带 y=oy+h-ch；旧行为落 y=oy 顶）。
     * 帧宽缺省 0、边距缺省 0 => 条带缘 = 控件全幅缘。 */
    XAbstractScrollArea_resizeEvent_base(area);
    XQ_CHECK(XWidget_x(noneWidget) == XWidget_x(vbar));
    XQ_CHECK(XWidget_y(noneWidget) == XWidget_y(vbar));
    XQ_CHECK(XWidget_y(noneWidget) <
             XWidget_height((XWidget*)area) / 2);
    {
        XQ_CHECK(XWidget_x(comboWidget) + XWidget_width(comboWidget) ==
                 XWidget_width((XWidget*)area));
        XQ_CHECK(XWidget_y(comboWidget) == XWidget_y(hbar));
        XQ_CHECK(XWidget_x(vcomboWidget) == XWidget_x(vbar));
        XQ_CHECK(XWidget_y(vcomboWidget) + XWidget_height(vcomboWidget) ==
                 XWidget_height((XWidget*)area));
    }

    XClassDelete((XClass*)noneWidget);
    XClassDelete((XClass*)centerWidget);
    XClassDelete((XClass*)comboWidget);
    XClassDelete((XClass*)vcomboWidget);
    XClassDelete((XClass*)area);
}

/* ==================== ⑪ sizeHint OnFirstShow：首显作废一次缓存 =====
 * [2026-12-10 对齐根修] 对标 QAbstractScrollArea::event 的 Show 分支
 * （qabstractscrollarea.cpp:909-914）：AdjustToContentsOnFirstShow 档
 * 首次 Show 作废 sizeHint 缓存并 updateGeometry、随后 shownOnce 置位
 * ——「首算」锚定**首显**而非首次查询。锁死旧行为（OnFirstQuery）：
 * 首查与首显之间改变的输入，show 后仍返回旧缓存值。 */
XQ_TEST(XAbstractScrollArea, sizeHintFirstShowInvalidatesCache)
{
    XAbstractScrollArea* area = XAbstractScrollArea_create(NULL, 0);
    XWidget* viewport;
    XSize hint;
    XSize vpHint;

    XQ_REQUIRE(area != NULL);
    viewport = XAbstractScrollArea_viewport(area);
    XQ_REQUIRE(viewport != NULL);
    /* 双条 AlwaysOff => sizeHint = 帧(缺省 0) + viewportSizeHint，判据
     * 确定（viewportSizeHint 取视口自身 sizeHint，cpp:1450-1462）。 */
    XAbstractScrollArea_setVerticalScrollBarPolicy(area,
                                                   XScrollBarPolicy_AlwaysOff);
    XAbstractScrollArea_setHorizontalScrollBarPolicy(area,
                                                     XScrollBarPolicy_AlwaysOff);
    XAbstractScrollArea_setSizeAdjustPolicy(
        area,
        XAbstractScrollAreaSizeAdjustPolicy_AdjustToContentsOnFirstShow);

    /* 首次查询：计算并缓存（Qt 同：!d->sizeHint.isValid() 分支，
     * cpp:1432-1441——缓存不问显隐）。 */
    XSize_init(&vpHint, 100, 40);
    XWidget_setSizeHint(viewport, &vpHint);
    hint = XWidget_sizeHint_base((const XWidget*)area);
    XQ_EQ_I64(hint.width, 100);
    XQ_EQ_I64(hint.height, 40);

    /* 首查与首显之间改变输入：OnFirstShow 档查询面仍走缓存（Qt 同：
     * 缓存有效即返回）。 */
    XSize_init(&vpHint, 200, 80);
    XWidget_setSizeHint(viewport, &vpHint);
    hint = XWidget_sizeHint_base((const XWidget*)area);
    XQ_EQ_I64(hint.width, 100);
    XQ_EQ_I64(hint.height, 40);

    /* 首显：Show 分支作废缓存 + updateGeometry（cpp:910-912）=> 下一次
     * 查询按首显后的状态重算——**杀死旧行为**（旧：缓存永不失效，
     * 仍返回 100x40）。 */
    XWidget_show((XWidget*)area);
    hint = XWidget_sizeHint_base((const XWidget*)area);
    XQ_EQ_I64(hint.width, 200);
    XQ_EQ_I64(hint.height, 80);

    /* shownOnce 已置位：再次改输入 + 隐/显往返都不再失效（首显后冻结，
     * Qt 的单次语义；QEvent::Show 分支由 !d->shownOnce 门控）。 */
    XSize_init(&vpHint, 300, 60);
    XWidget_setSizeHint(viewport, &vpHint);
    XWidget_hide((XWidget*)area);
    XWidget_show((XWidget*)area);
    hint = XWidget_sizeHint_base((const XWidget*)area);
    XQ_EQ_I64(hint.width, 200);
    XQ_EQ_I64(hint.height, 80);

    XClassDelete((XClass*)area);
}

#endif /* XGUI_ON && XWIDGET_ON && XFRAME_ON && XSCROLLBAR_ON && XABSTRACTSCROLLAREA_ON */
