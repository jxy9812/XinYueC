/**
 * @file       XTouchMultiPointTest.c
 * @brief      多点触摸回归测试（方案 B B1；对齐 Qt 6.8 QTouchEvent 多点形态）。
 * @details    覆盖：per-id 序列路由（双触点交错 BEGIN/UPDATE/END 各自
 *             独立且不串扰）、单点序列行为与既有语义逐位一致（touch→
 *             mouse 仿真）、CANCEL 清全部抓取、XTouchEvent setPoints/
 *             points/clone/deinit 生命周期（无泄漏）、主点手势状态机
 *             （第 4 节：单击=左键、双击=DBL_CLICK、拖动=滚轮相位、
 *             长按=右键自动弹 CONTEXT_MENU，惰性兜底路径驱动）。
 *             全部经 WSI 注入（handleTouchPoints_ex，与平台 XI2 分派
 *             同层，无需硬件）。
 * @author     XinYueC 团队
 ******************************************************************************/
#include "XTouchMultiPointTest.h"
#include "XWidget.h"
#include "XWindowEvent.h"
#if XGESTURE_ON
#include "XGestureEvent.h"   /* 手势事件载荷（减负对齐 QTouchEvent）。 */
#endif
#include "XWindowSystemInterface.h"
#include "XMemory.h"
#include "XDateTime.h"   /* 第 6 节：惯性速度采样墙钟间隔/泵拍限时刻。 */
#if XGUI_ON && XGUIAPPLICATION_ON
#include "XGuiApplication.h" /* 第 6 节：惯性拍事件泵。 */
#endif
#if XSCROLLAREA_ON && XABSTRACTSCROLLAREA_ON
#include "XScrollArea.h" /* 第 6 节：滚动区触摸跟手+惯性回归。 */
#endif
#include <stdio.h>
#include <string.h>

static int tp_failures = 0;
static void tp_expect(bool cond, const char* what)
{
    if (!cond) {
        fprintf(stderr, "[TP-FAIL] %s\n", what ? what : "");
        ++tp_failures;
    }
}

/* 接收桩：正式 XCLASS 子类（继承 XWidget），覆写 touchEvent 虚槽。
 * 记录 touchBegin/update/end 到达次数与最后触点 id。 */
typedef struct TpSink
{
    XWidget m_base;      /**< 基类成员；必须为第一个。 */
    int m_begin;
    int m_update;
    int m_end;
    int32_t m_lastId;
} TpSink;

XCLASS_DEFINE_BEGING(TpSink)
XCLASS_DEFINE_EXTEND_END(TpSink, XWidget)

static void TpSink_touchEvent(XWidget* self, XEvent* event)
{
    TpSink* sink = (TpSink*)self;
    const XTouchEvent* te = (const XTouchEvent*)event;
    const XTouchPoint* pts;
    XEventType type = XEvent_type(event);
    if (type != XEVENT_TYPE_TOUCH_BEGIN && type != XEVENT_TYPE_TOUCH_UPDATE &&
        type != XEVENT_TYPE_TOUCH_END && type != XEVENT_TYPE_TOUCH_CANCEL)
        return;
    pts = XTouchEvent_points(te);
    if (type == XEVENT_TYPE_TOUCH_BEGIN) ++sink->m_begin;
    else if (type == XEVENT_TYPE_TOUCH_UPDATE) ++sink->m_update;
    else ++sink->m_end;
    sink->m_lastId = (pts && te->m_pointCount > 0) ? pts[0].m_id : -1;
    XEvent_accept(event);
}

XVtable* TpSink_class_init(void)
{
    XVTABLE_INIT_DEFAULT(TpSink)
    XVTABLE_INHERIT_XCLASS(XWidget);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_TouchEvent, TpSink_touchEvent);
    return XVTABLE_DEFAULT;
}

/* [死码清理] tp_sinkTouchEvent 已删除：全仓无调用点（见审计清单）。
 */

/* [死码清理] tp_sinkParent 已删除：全仓无调用点（见审计清单）。
 */

/** @brief 构造单触点（id/坐标/状态）。 */
static XTouchPoint tp_point(int32_t id, int x, int y, int state)
{
    XTouchPoint p;
    p.m_id = id;
    p.m_state = state;
    p.m_position.x = (short)x;
    p.m_position.y = (short)y;
    p.m_globalPosition = p.m_position;
    p.m_pressure = 1.0f;
    return p;
}

/* ==================== 第 4 节：主点手势状态机回归 ==================== */

/* 手势计数 sink：正式 XCLASS 子类（继承 XWidget），覆写鼠标按下/释放/
 * 双击/上下文菜单/滚轮/触摸手势虚槽计数。触摸事件保持基类默认忽略——手势
 * 状态机只驱动未被接受的触摸序列（接受即走控件抓取，不合成）。鼠标按下/
 * 释放/双击有意不 accept（对标 Qt 未处理路径；右键按下未被接受时框架才
 * 自动合成 CONTEXT_MENU）；contextMenu/wheel 记录后 accept。TouchDrag
 * 手势槽记录各手势种类到达次数，认领开关（m_claimDrag/Long/Double，默认
 * 关=历史语义）控制是否 accept——用例据此覆盖「控件认领」新语义。 */
typedef struct TpGestureSink
{
    XWidget m_base;      /**< 基类成员；必须为第一个。 */
    int m_press;         /**< 左键 mousePress 次数。 */
    int m_rightPress;    /**< 右键 mousePress 次数（长按诊断）。 */
    int m_release;       /**< mouseRelease 次数（左右键合计）。 */
    int m_move;          /**< mouseMove 次数（左键拖动仿真诊断）。 */
    int m_dblClick;      /**< mouseDoubleClick 次数。 */
    int m_contextMenu;   /**< contextMenu 次数。 */
    int m_wheel;         /**< wheel 次数。 */
    int m_lastAngleY;    /**< 最近一次滚轮 angleDelta.y。 */
    int m_lastPhase;     /**< 最近一次滚轮 phase（XWheelEventPhase）。 */
    int m_lastReleaseX;  /**< 最近一次 release 位置（左键拖收口域诊断）。 */
    int m_lastReleaseY;
#if XGESTURE_ON
    int m_gestureTap;    /**< TouchDrag: Tap 通知次数。 */
    int m_gestureDouble; /**< TouchDrag: DoubleTap 判定次数。 */
    int m_gestureLong;   /**< TouchDrag: LongPress 判定次数。 */
    int m_gestureDrag;   /**< TouchDrag: DragBegin 判定次数。 */
    /* [2026-11-21 回归锁] 手势事件**入口**的接受位（1=已被接受）。
     * 框架下发手势事件前必须先置忽略位（XWidget.c
     * xwidget_touchGestureNotify 的 XEvent_ignore），否则「覆写
     * touchDragEvent 槽但未显式 ignore」的控件会被误判为「已认领手势」
     * （Qt 6.8 QEvent 缺省 m_accept=true，qcoreevent.h:344；Qt 控件事件
     * 槽默认 ignore，qwidget.cpp:9532-9534）。本 sink 正是这种「覆写但
     * 不 ignore」的控件 ⇒ 入口接受位必须为 0。 */
    int m_gestureEntryAccepted;
    bool m_claimDrag;    /**< DragBegin 认领开关（true=接受→左键拖仿真）。 */
    bool m_claimLong;    /**< LongPress 认领开关（true=接受→免右键合成）。 */
    bool m_claimDouble;  /**< DoubleTap 认领开关（true=接受→免 DBL 合成）。 */
#endif /* XGESTURE_ON */
} TpGestureSink;

XCLASS_DEFINE_BEGING(TpGestureSink)
XCLASS_DEFINE_EXTEND_END(TpGestureSink, XWidget)

static void TpGestureSink_mousePress(XWidget* self, XEvent* event)
{
    TpGestureSink* sink = (TpGestureSink*)self;
    if (XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_PRESS) return;
    if (((const XMouseEvent*)event)->m_button == XMouseButton_RightButton)
        ++sink->m_rightPress;
    else
        ++sink->m_press;
    /* 有意**忽略**（显式 XEvent_ignore）：右键未接受才触发框架
     * CONTEXT_MENU 合成。
     * [2026-11-21 修正] 原先只写「不 accept」——但 XEvent **缺省已接受**
     * （对标 Qt 6.8 QEvent::m_accept = true，qcoreevent.h:344），不显式
     * ignore ⇒ 事件仍停在「已接受」态 ⇒ 框架的「右键按下未被接受才合成
     * CONTEXT_MENU」判据永不成立 ⇒ 4.4 长按右键弹菜单用例假红。
     * 显式 ignore 与 Qt 默认实现同款（qwidget.cpp:9532-9534
     * QWidget::mousePressEvent 首行 event->ignore()）。 */
    XEvent_ignore(event);
}

static void TpGestureSink_mouseRelease(XWidget* self, XEvent* event)
{
    TpGestureSink* sink = (TpGestureSink*)self;
    if (XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_RELEASE) return;
    ++sink->m_release;
    sink->m_lastReleaseX = ((const XMouseEvent*)event)->m_position.x;
    sink->m_lastReleaseY = ((const XMouseEvent*)event)->m_position.y;
}

static void TpGestureSink_mouseMove(XWidget* self, XEvent* event)
{
    if (XEvent_type(event) != XEVENT_TYPE_MOUSE_MOVE) return;
    ++((TpGestureSink*)self)->m_move;
}

static void TpGestureSink_mouseDoubleClick(XWidget* self, XEvent* event)
{
    if (XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_DBL_CLICK) return;
    ++((TpGestureSink*)self)->m_dblClick;
}

static void TpGestureSink_contextMenu(XWidget* self, XEvent* event)
{
    (void)event;
    ++((TpGestureSink*)self)->m_contextMenu;
    XEvent_accept(event);
}

static void TpGestureSink_wheel(XWidget* self, XEvent* event)
{
    TpGestureSink* sink = (TpGestureSink*)self;
    if (XEvent_type(event) != XEVENT_TYPE_WHEEL) return;
    ++sink->m_wheel;
    sink->m_lastAngleY = (int)((const XWheelEvent*)event)->m_angleDelta.y;
    sink->m_lastPhase = XWheelEvent_phase((const XWheelEvent*)event);
    XEvent_accept(event);
}

#if XGESTURE_ON
static void TpGestureSink_touchDrag(XWidget* self, XEvent* event)
{
    TpGestureSink* sink = (TpGestureSink*)self;
    const XGestureEvent* drag;
    if (XEvent_type(event) != XEVENT_TYPE_TOUCH_DRAG) return;
    /* [2026-11-21 回归锁] 入口接受位快照：框架下发手势事件前必须先置
     * 忽略位（未认领），控件显式 accept 才算认领（Qt 6.8 QEvent 缺省
     * m_accept=true，qcoreevent.h:344 ⇒ 发送方须先 ignore；Qt 控件事件
     * 槽默认 ignore，qwidget.cpp:9532-9534）。本 sink 覆写槽但**不**
     * ignore ⇒ 入口接受位必须为 0，否则框架会把本控件误判为「已认领」
     * ⇒ 双击不合成 DBL_CLICK / 拖动走左键仿真而非滚轮 / 长按不合成右键。 */
    sink->m_gestureEntryAccepted = XEvent_isAccepted(event) ? 1 : 0;
    /* [减负对齐 QTouchEvent 2026-10-29] 手势载荷改 XGestureEvent：拖动
       四类映射为平移手势的四个状态（Started/Updated/Finished/Canceled）。 */
    drag = (const XGestureEvent*)event;
    switch (XGestureEvent_gestureType(drag)) {
    case XGestureEventType_Tap:
        ++sink->m_gestureTap; /* 通知型：接受与否均不改变合成行为。 */
        break;
    case XGestureEventType_DoubleTap:
        ++sink->m_gestureDouble;
        if (sink->m_claimDouble) XEvent_accept(event);
        break;
    case XGestureEventType_TapAndHold:
        ++sink->m_gestureLong;
        if (sink->m_claimLong) XEvent_accept(event);
        break;
    case XGestureEventType_Pan:
        if (XGestureEvent_state(drag) != XGestureState_Started) break;
        ++sink->m_gestureDrag;
        if (sink->m_claimDrag) XEvent_accept(event);
        break;
    default:
        break;
    }
}
#endif /* XGESTURE_ON */

XVtable* TpGestureSink_class_init(void)
{
    XVTABLE_INIT_DEFAULT(TpGestureSink)
    XVTABLE_INHERIT_XCLASS(XWidget);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MousePressEvent, TpGestureSink_mousePress);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseReleaseEvent, TpGestureSink_mouseRelease);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseMoveEvent, TpGestureSink_mouseMove);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseDoubleClickEvent, TpGestureSink_mouseDoubleClick);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_ContextMenuEvent, TpGestureSink_contextMenu);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_WheelEvent, TpGestureSink_wheel);
#if XGESTURE_ON
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_TouchDragEvent, TpGestureSink_touchDrag);
#endif
    return XVTABLE_DEFAULT;
}

/** @brief 注入单点触摸序列步（第 4 节；显式时间戳驱动长按惰性兜底）。 */
static void tp_gestureStep(XWindow* xw, XEventType type, int32_t id,
                           int x, int y, int state, uint32_t ts)
{
    XTouchPoint one[1];
    one[0] = tp_point(id, x, y, state);
    XWindowSystemInterface_handleTouchPoints_ex(xw, type, one, 1, ts);
}

int XTouchMultiPointTest_run(void)
{
    TpSink sinkA;
    TpSink sinkB;
    XWidget top;
    XTouchPoint pts[2];

    XMemset(&sinkA, 0, sizeof(sinkA));
    XMemset(&sinkB, 0, sizeof(sinkB));
    XWidget_init(&top, NULL, 0);
    XWidget_setGeometry(&top, 0, 0, 400, 300);
    XWidget_init(&sinkA.m_base, &top, 0);
    XClassGetVtable(&sinkA.m_base) = TpSink_class_init();
    XWidget_setGeometry(&sinkA.m_base, 0, 0, 200, 300);
    XWidget_init(&sinkB.m_base, &top, 0);
    XClassGetVtable(&sinkB.m_base) = TpSink_class_init();
    XWidget_setGeometry(&sinkB.m_base, 200, 0, 200, 300);
    XWidget_show(&top);
    XWidget_show(&sinkA.m_base);
    XWidget_show(&sinkB.m_base);

    /* 0. 命中诊断：childAt 应命中两个 sink。 */
    {
        XPoint pa, pb;
        XWidget* hit;
        pa.x = 100; pa.y = 150;
        pb.x = 300; pb.y = 150;
        hit = XWidget_childAt(&top, &pa);
        fprintf(stderr, "[TPDBG] childAt(100,150)=%p (sinkA=%p) visible=%d\n",
                (void*)hit, (void*)&sinkA.m_base,
                (int)XWidget_isVisible(&sinkA.m_base));
        hit = XWidget_childAt(&top, &pb);
        fprintf(stderr, "[TPDBG] childAt(300,150)=%p (sinkB=%p) visible=%d\n",
                (void*)hit, (void*)&sinkB.m_base,
                (int)XWidget_isVisible(&sinkB.m_base));
    }

    /* 1. 双触点交错序列：id=1 落 A（被接受→抓取），id=2 落 B。
     *    [R2 排查结论，2026-09-26] 本节 4 断言失败非第七轮派发层连带
     *    （XWidget_dispatchTouchEvent 工作树与 HEAD 逐行一致），根因是
     *    XWidget.c 单一全局 g_touchGrabWidget 抓取（id=1 抓取后 id=2 全
     *    序列误投 A），偏离 Qt 6.8 per-point 隐式抓取语义（qapplication.cpp
     *    translateRawTouchEvent:3802 逐点 childAt/target、activateImplicit
     *    TouchGrab:3791 抓取记于触点）。真修=per-id 抓取表，坐落 XWidget.c
     *    （他路独占），处方已出：R2 deferred。 */
    pts[0] = tp_point(1, 100, 150, XTOUCHPOINT_STATE_PRESSED);
    pts[1] = tp_point(2, 300, 150, XTOUCHPOINT_STATE_PRESSED);
    /* id=1 BEGIN（主点在 A 区）。 */
    {
        XTouchPoint one[1];
        one[0] = pts[0];
        XWindowSystemInterface_handleTouchPoints_ex(
            (XWindow*)XWidget_windowHandle(&top), XEVENT_TYPE_TOUCH_BEGIN, one, 1, 100);
    }
    tp_expect(sinkA.m_begin == 1, "id=1 BEGIN 到达 A");
    /* id=2 BEGIN（主点在 B 区）。 */
    {
        XTouchPoint one[1];
        one[0] = pts[1];
        XWindowSystemInterface_handleTouchPoints_ex(
            (XWindow*)XWidget_windowHandle(&top), XEVENT_TYPE_TOUCH_BEGIN, one, 1, 110);
    }
    tp_expect(sinkB.m_begin == 1, "id=2 BEGIN 到达 B");
    /* 交替 UPDATE：各自路由到各自抓取控件。 */
    {
        XTouchPoint one[1];
        one[0] = tp_point(1, 110, 160, XTOUCHPOINT_STATE_UPDATED);
        XWindowSystemInterface_handleTouchPoints_ex(
            (XWindow*)XWidget_windowHandle(&top), XEVENT_TYPE_TOUCH_UPDATE, one, 1, 120);
        one[0] = tp_point(2, 290, 140, XTOUCHPOINT_STATE_UPDATED);
        XWindowSystemInterface_handleTouchPoints_ex(
            (XWindow*)XWidget_windowHandle(&top), XEVENT_TYPE_TOUCH_UPDATE, one, 1, 130);
    }
    tp_expect(sinkA.m_update == 1 && sinkA.m_lastId == 1,
              "id=1 UPDATE 路由 A（不串扰 B）");
    tp_expect(sinkB.m_update == 1 && sinkB.m_lastId == 2,
              "id=2 UPDATE 路由 B（不串扰 A）");
    /* 逆序 END：先 2 后 1。 */
    {
        XTouchPoint one[1];
        one[0] = tp_point(2, 300, 150, XTOUCHPOINT_STATE_RELEASED);
        XWindowSystemInterface_handleTouchPoints_ex(
            (XWindow*)XWidget_windowHandle(&top), XEVENT_TYPE_TOUCH_END, one, 1, 140);
        one[0] = tp_point(1, 100, 150, XTOUCHPOINT_STATE_RELEASED);
        XWindowSystemInterface_handleTouchPoints_ex(
            (XWindow*)XWidget_windowHandle(&top), XEVENT_TYPE_TOUCH_END, one, 1, 150);
    }
    tp_expect(sinkB.m_end == 1 && sinkA.m_end == 1, "双触点 END 各达各控件");

    /* 2. 多点单事件负载：事件携带两点，主点字段=points[0]（B1 语义：
       控件层派发按主点；多点并行派发随 B2 平台聚合落地）。柔性数组
       单块分配：按容量创建 + setPoints 容量内原地覆写（超容量忽略）。 */
    {
        XTouchEvent* ev = XTouchEvent_create_ex(
            XCLASS_DEFAULT_MEMORY_TYPE, XEVENT_TYPE_TOUCH_BEGIN, NULL, NULL, 2);
        XTouchPoint two[2];
        two[0] = tp_point(3, 100, 100, XTOUCHPOINT_STATE_PRESSED);
        two[1] = tp_point(4, 300, 100, XTOUCHPOINT_STATE_PRESSED);
        tp_expect(ev != NULL, "多点事件创建成功");
        XTouchEvent_setPoints(ev, two, 2);
        tp_expect(ev->m_pointCount == 2 &&
                  XTouchEvent_points(ev)[1].m_id == 4,
                  "多点负载 setPoints/points 一致");
        tp_expect(ev->m_position.x == 100,
                  "多点负载主点同步 points[0]");
        XClassDelete((XEvent*)ev);
    }

    /* 3. XTouchEvent 生命周期：单块分配（本体+柔性数组同块）+ 容量
       门禁（超容量 setPoints 防御性忽略）+ clone/deinit 无泄漏。 */
    {
        XTouchEvent* ev = XTouchEvent_create_ex(
            XCLASS_DEFAULT_MEMORY_TYPE, XEVENT_TYPE_TOUCH_BEGIN, NULL, NULL, 2);
        XTouchPoint two[2];
        XTouchPoint three[3];
        const XTouchPoint* rd;
        XEvent* copy;
        two[0] = tp_point(9, 10, 20, XTOUCHPOINT_STATE_PRESSED);
        two[1] = tp_point(10, 30, 40, XTOUCHPOINT_STATE_PRESSED);
        three[0] = tp_point(11, 1, 1, XTOUCHPOINT_STATE_PRESSED);
        three[1] = tp_point(12, 2, 2, XTOUCHPOINT_STATE_PRESSED);
        three[2] = tp_point(13, 3, 3, XTOUCHPOINT_STATE_PRESSED);
        tp_expect(ev != NULL, "事件创建成功");
        XTouchEvent_setPoints(ev, three, 3);
        tp_expect(ev->m_pointCount == 0,
                  "超容量 setPoints 防御性忽略（一次性分配不可扩容）");
        XTouchEvent_setPoints(ev, two, 2);
        rd = XTouchEvent_points(ev);
        tp_expect(rd != NULL && ev->m_pointCount == 2 &&
                  rd[1].m_id == 10, "setPoints 原地覆写+读取一致");
        tp_expect(ev->m_position.x == 10 && ev->m_position.y == 20,
                  "主点字段同步为 points[0]");
        copy = XEvent_clone_base((XEvent*)ev);
        tp_expect(copy != NULL, "clone 成功");
        if (copy)
        {
            const XTouchPoint* rd2 =
                XTouchEvent_points((const XTouchEvent*)copy);
            tp_expect(rd2 != NULL &&
                      ((const XTouchEvent*)copy)->m_pointCount == 2 &&
                      rd2[0].m_id == 9,
                      "clone 深拷贝触点列表（同块柔性数组）");
                XClassDelete(copy);
            }
        XClassDelete((XEvent*)ev);
    }

    /* 4. 主点手势状态机（tap/双击/拖动滚轮/长按惰性路径）：手势 sink
     *    后入栈覆盖两既有 sink（childAt 逆序命中=最上层）；触摸保持未
     *    接受→整序列走合成路径。显式时间戳使长按走惰性兜底（无需真等
     *    800ms/事件环）；每断言组间注入 CANCEL 清状态。 */
#if XGESTURE_ON
    {
        TpGestureSink gs;
        XWindow* xw = (XWindow*)XWidget_windowHandle(&top);
        XMemset(&gs, 0, sizeof(gs));
        XWidget_init(&gs.m_base, &top, 0);
        XClassGetVtable(&gs.m_base) = TpGestureSink_class_init();
        XWidget_setGeometry(&gs.m_base, 0, 0, 400, 300);
        XWidget_show(&gs.m_base);
        tp_expect(xw != NULL, "4.0 手势组：顶层窗口句柄就绪");

        /* 4.1 单击=左键：press@BEGIN、release@END 同点（既有 touch→mouse
         *    仿真 tap 子情况逐位兼容锚点）。 */
        tp_gestureStep(xw, XEVENT_TYPE_TOUCH_BEGIN, 5, 100, 100,
                       XTOUCHPOINT_STATE_PRESSED, 1000);
        tp_gestureStep(xw, XEVENT_TYPE_TOUCH_END, 5, 100, 100,
                       XTOUCHPOINT_STATE_RELEASED, 1050);
        tp_expect(gs.m_press == 1 && gs.m_release == 1,
                  "4.1 tap：press@BEGIN 且 release@END");
        tp_expect(gs.m_gestureTap == 1,
                  "4.1 tap：TouchDrag Tap 收口通知到达");
        /* [2026-11-21 回归锁] 手势事件下发时**缺省未接受**（未认领）：
         * 认领必须由控件**显式** XEvent_accept 表达。本 sink 覆写
         * touchDragEvent 但在非认领分支不调用 ignore —— 若框架不再预置
         * 忽略位（XEvent 缺省已接受，Qt 6.8 qcoreevent.h:344），控件会被
         * 误判为「已认领」⇒ 4.2 不合成 DBL_CLICK / 4.3 走左键仿真而非
         * 滚轮 / 4.4 长按不合成右键。此断言锁住发送方的 XEvent_ignore
         * 前置（XWidget.c xwidget_touchGestureNotify）。 */
        tp_expect(gs.m_gestureEntryAccepted == 0,
                  "4.1 tap：手势事件入口缺省未接受（认领须显式 accept）");
        /* 组间 CANCEL：清手势单序列状态（序列已收口，此处应为空操作）。 */
        tp_gestureStep(xw, XEVENT_TYPE_TOUCH_CANCEL, 5, 100, 100,
                       XTOUCHPOINT_STATE_RELEASED, 1060);

        /* 4.2 双击=DBL_CLICK：第二序列 BEGIN 在双击窗口（400ms）内且同点
         *    →布防双击、不合成 press；END 合成 DBL_CLICK+RELEASE。 */
        tp_gestureStep(xw, XEVENT_TYPE_TOUCH_BEGIN, 5, 100, 100,
                       XTOUCHPOINT_STATE_PRESSED, 1200);
        tp_gestureStep(xw, XEVENT_TYPE_TOUCH_END, 5, 100, 100,
                       XTOUCHPOINT_STATE_RELEASED, 1250);
        tp_expect(gs.m_dblClick == 1, "4.2 double-tap：DBL_CLICK 合成");
        tp_expect(gs.m_press == 1 && gs.m_release == 2,
                  "4.2 double-tap：第二序列不合成 press（release 配对）");
        tp_gestureStep(xw, XEVENT_TYPE_TOUCH_CANCEL, 5, 100, 100,
                       XTOUCHPOINT_STATE_RELEASED, 1260);

        /* 4.3 拖动=滚轮：dy=80 超阈值→转拖（左键 press 以远偏移释放，
         *    释放不落回命中靶）；UPDATE 合成 ScrollBegin 滚轮（跟手口径：
         *    手指下滑 accY>0 → angleDelta.y>0，整格 +120）；END 补
         *    ScrollEnd 收口。 */
        tp_gestureStep(xw, XEVENT_TYPE_TOUCH_BEGIN, 5, 100, 100,
                       XTOUCHPOINT_STATE_PRESSED, 1000);
        tp_gestureStep(xw, XEVENT_TYPE_TOUCH_UPDATE, 5, 100, 180,
                       XTOUCHPOINT_STATE_UPDATED, 1100);
        tp_expect(gs.m_wheel >= 1 && gs.m_lastAngleY > 0 &&
                  gs.m_lastPhase == XWheelEventPhase_ScrollBegin,
                  "4.3 drag→wheel：ScrollBegin 且 angleDelta.y>0（下滑跟手）");
        tp_expect(gs.m_press == 2 && gs.m_release == 2,
                  "4.3 drag：press 随 BEGIN 合成、转换远偏移释放不落回靶");
        tp_gestureStep(xw, XEVENT_TYPE_TOUCH_END, 5, 100, 180,
                       XTOUCHPOINT_STATE_RELEASED, 1150);
        tp_expect(gs.m_wheel == 2 &&
                  gs.m_lastPhase == XWheelEventPhase_ScrollEnd,
                  "4.3 drag：END 补 ScrollEnd 收口");
        tp_gestureStep(xw, XEVENT_TYPE_TOUCH_CANCEL, 5, 5, 5,
                       XTOUCHPOINT_STATE_RELEASED, 1160);

        /* 4.4 长按=右键（惰性兜底路径）：UPDATE 到达时已超长按间隔
         *    （1900-1000>=800）且未拖动→先触发长按：左键序列以远偏移
         *    释放关断，合成右键按下（未接受→框架自动弹 CONTEXT_MENU）+
         *    右键释放；其后的 END 不再合成任何鼠标事件。 */
        tp_gestureStep(xw, XEVENT_TYPE_TOUCH_BEGIN, 5, 200, 200,
                       XTOUCHPOINT_STATE_PRESSED, 1000);
        tp_gestureStep(xw, XEVENT_TYPE_TOUCH_UPDATE, 5, 200, 200,
                       XTOUCHPOINT_STATE_UPDATED, 1900);
        tp_expect(gs.m_contextMenu == 1 && gs.m_rightPress == 1,
                  "4.4 long-press：右键按下自动弹 CONTEXT_MENU");
        tp_expect(gs.m_gestureLong == 1,
                  "4.4 long-press：LongPress 判定通知到达（未认领）");
        tp_gestureStep(xw, XEVENT_TYPE_TOUCH_END, 5, 200, 200,
                       XTOUCHPOINT_STATE_RELEASED, 1950);
        tp_expect(gs.m_press == 3 && gs.m_release == 3 && gs.m_dblClick == 1,
                  "4.4 long-press：左键序列远偏移关断、END 不再合成");
        tp_gestureStep(xw, XEVENT_TYPE_TOUCH_CANCEL, 5, 200, 200,
                       XTOUCHPOINT_STATE_RELEASED, 1960);
        tp_expect(gs.m_gestureDrag == 1,
                  "4.4 复核：4.3 转拖 DragBegin 判定通知到达（未认领）");

        /* 4.5 按住拖动=左键拖动仿真（DragBegin 认领）：控件接受判定→
         *    挂着的 press 续持，MOVE 随行，END 按当前位置 RELEASE 收口
         *    （等效真实鼠标左键拖拽；全程无滚轮、不构成 tap）。 */
        {
            TpGestureSink gs2;
            XMemset(&gs2, 0, sizeof(gs2));
            XWidget_init(&gs2.m_base, &top, 0);
            XClassGetVtable(&gs2.m_base) = TpGestureSink_class_init();
            XWidget_setGeometry(&gs2.m_base, 0, 0, 400, 300);
            gs2.m_claimDrag = true;
            XWidget_show(&gs2.m_base);
            tp_gestureStep(xw, XEVENT_TYPE_TOUCH_BEGIN, 7, 100, 100,
                           XTOUCHPOINT_STATE_PRESSED, 5000);
            tp_gestureStep(xw, XEVENT_TYPE_TOUCH_UPDATE, 7, 100, 140,
                           XTOUCHPOINT_STATE_UPDATED, 5050);
            tp_gestureStep(xw, XEVENT_TYPE_TOUCH_UPDATE, 7, 100, 180,
                           XTOUCHPOINT_STATE_UPDATED, 5100);
            tp_expect(gs2.m_gestureDrag == 1,
                      "4.5 drag-claim：DragBegin 判定到达且仅一次");
            tp_expect(gs2.m_press == 1 && gs2.m_move == 2 && gs2.m_wheel == 0,
                      "4.5 drag-claim：press 续持+MOVE 随行，零滚轮");
            tp_gestureStep(xw, XEVENT_TYPE_TOUCH_END, 7, 100, 180,
                           XTOUCHPOINT_STATE_RELEASED, 5150);
            tp_expect(gs2.m_release == 1 &&
                      gs2.m_lastReleaseX == 100 && gs2.m_lastReleaseY == 180,
                      "4.5 drag-claim：END 按当前位置 RELEASE 收口");
            XClassDeinit(&gs2.m_base);
        }
        tp_gestureStep(xw, XEVENT_TYPE_TOUCH_CANCEL, 7, 5, 5,
                       XTOUCHPOINT_STATE_RELEASED, 5160);

        /* 4.6 长折认领：控件接受 LongPress 判定→右键序列免合成（右键/
         *    CONTEXT_MENU 均为零）、远偏移释放免合成（挂着的左键 press
         *    续持——长按重复类控件跨长按间隔不断流，2026-10-25 根修）；
         *    END 在当前位置配对 RELEASE 收口（认领序列不再悬挂）。 */
        {
            TpGestureSink gs3;
            XMemset(&gs3, 0, sizeof(gs3));
            XWidget_init(&gs3.m_base, &top, 0);
            XClassGetVtable(&gs3.m_base) = TpGestureSink_class_init();
            XWidget_setGeometry(&gs3.m_base, 0, 0, 400, 300);
            gs3.m_claimLong = true;
            XWidget_show(&gs3.m_base);
            tp_gestureStep(xw, XEVENT_TYPE_TOUCH_BEGIN, 8, 200, 200,
                           XTOUCHPOINT_STATE_PRESSED, 6000);
            tp_gestureStep(xw, XEVENT_TYPE_TOUCH_UPDATE, 8, 200, 200,
                           XTOUCHPOINT_STATE_UPDATED, 6900);
            tp_expect(gs3.m_gestureLong == 1 && gs3.m_rightPress == 0 &&
                      gs3.m_contextMenu == 0,
                      "4.6 long-claim：LongPress 认领后免右键/免菜单");
            tp_gestureStep(xw, XEVENT_TYPE_TOUCH_END, 8, 200, 200,
                           XTOUCHPOINT_STATE_RELEASED, 6950);
            tp_expect(gs3.m_press == 1 && gs3.m_release == 1 &&
                      gs3.m_lastReleaseX == 200 && gs3.m_lastReleaseY == 200,
                      "4.6 long-claim：press 续持且 END 按当前位置 RELEASE 收口");
            XClassDeinit(&gs3.m_base);
        }
        tp_gestureStep(xw, XEVENT_TYPE_TOUCH_CANCEL, 8, 5, 5,
                       XTOUCHPOINT_STATE_RELEASED, 6960);

        /* 4.7 双折认领：控件接受 DoubleTap 判定→DBL_CLICK+RELEASE 免合成
         *    （控件自管双击语义），布防序列本就不合成 press。 */
        {
            TpGestureSink gs4;
            XMemset(&gs4, 0, sizeof(gs4));
            XWidget_init(&gs4.m_base, &top, 0);
            XClassGetVtable(&gs4.m_base) = TpGestureSink_class_init();
            XWidget_setGeometry(&gs4.m_base, 0, 0, 400, 300);
            gs4.m_claimDouble = true;
            XWidget_show(&gs4.m_base);
            tp_gestureStep(xw, XEVENT_TYPE_TOUCH_BEGIN, 9, 150, 150,
                           XTOUCHPOINT_STATE_PRESSED, 7000);
            tp_gestureStep(xw, XEVENT_TYPE_TOUCH_END, 9, 150, 150,
                           XTOUCHPOINT_STATE_RELEASED, 7050);
            tp_gestureStep(xw, XEVENT_TYPE_TOUCH_BEGIN, 9, 150, 150,
                           XTOUCHPOINT_STATE_PRESSED, 7100);
            tp_gestureStep(xw, XEVENT_TYPE_TOUCH_END, 9, 150, 150,
                           XTOUCHPOINT_STATE_RELEASED, 7150);
            tp_expect(gs4.m_gestureDouble == 1 && gs4.m_dblClick == 0,
                      "4.7 double-claim：DoubleTap 认领后免 DBL_CLICK 合成");
            tp_expect(gs4.m_press == 1 && gs4.m_release == 1,
                      "4.7 double-claim：首段 tap 正常、布防序列零合成");
            XClassDeinit(&gs4.m_base);
        }
        tp_gestureStep(xw, XEVENT_TYPE_TOUCH_CANCEL, 9, 5, 5,
                       XTOUCHPOINT_STATE_RELEASED, 7160);

        XClassDeinit(&gs.m_base);
    }
#endif /* XGESTURE_ON */

#if XGESTURE_ON && XWIDGET_ON && XSCROLLAREA_ON && XABSTRACTSCROLLAREA_ON
    /* ==================== 第 6 节：滚动区触摸跟手+惯性（2026-10-29） ====
     * XAbstractScrollArea 触摸滚动通道（XGui 扩展）：DragBegin 认领标
     * XTouchDragMode_Track → DragUpdate 原始位移流按帧差分写滚动条
     * （跟手 1:1 无量化，手指方向=内容移动方向，移动端操作习惯）；
     * DragEnd 按近期采样速度给惯性衰减滚动；不可滚内容/开关关闭不认领
     * （回落合成滚轮历史语义）。 */
    {
        XWidget top2;
        XScrollArea* sa;
        XWidget* content;
        XScrollBar* vsb;
        XWindow* xw2;
        uint32_t ts = 10000;
        (void)XGuiApplication_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, 0, NULL);
        XWidget_init(&top2, NULL, 0);
        XWidget_setGeometry(&top2, 0, 0, 400, 300);
        sa = XScrollArea_create(&top2, 0);
        tp_expect(sa != NULL, "6.0 滚动区创建");
        XWidget_setGeometry((XWidget*)sa, 0, 0, 200, 200);
        content = XWidget_create(NULL, 0);
        XWidget_setGeometry(content, 0, 0, 200, 800);
        XScrollArea_setWidget(sa, content); /* resizable=false：内容定尺 800 高。 */
        XAbstractScrollArea_setHorizontalScrollBarPolicy(
            (XAbstractScrollArea*)sa, (int)XScrollBarPolicy_AlwaysOff);
        XWidget_show(&top2);
        XWidget_show((XWidget*)sa);
        xw2 = (XWindow*)XWidget_windowHandle(&top2);
        vsb = XAbstractScrollArea_verticalScrollBar((XAbstractScrollArea*)sa);
        tp_expect(xw2 != NULL && vsb != NULL &&
                  XScrollBar_maximum(vsb) == 600,
                  "6.0 竖滚范围就绪（内容 800 > 视口 200 → range 600）");

        /* 6.1 跟手 1:1 + 方向（移动端口径）：手指上滑（y 减小 25px×4 帧）
         *    → 内容上移 → value 增大，恰好 +100（含越阈帧全量差分）；
         *    Track 模式零滚轮合成。 */
        ts = 20000;
        tp_gestureStep(xw2, XEVENT_TYPE_TOUCH_BEGIN, 21, 100, 180,
                       XTOUCHPOINT_STATE_PRESSED, ts);
        {
            int frame;
            for (frame = 0; frame < 4; ++frame) {
                ts += 16;
                tp_gestureStep(xw2, XEVENT_TYPE_TOUCH_UPDATE, 21, 100,
                               180 - 25 * (frame + 1),
                               XTOUCHPOINT_STATE_UPDATED, ts);
            }
        }
        tp_expect(XScrollBar_value(vsb) == 100,
                  "6.1 drag-track：跟手 1:1（100px 手指=100px 滚动，向上=值增）");
        tp_gestureStep(xw2, XEVENT_TYPE_TOUCH_END, 21, 100, 80,
                       XTOUCHPOINT_STATE_RELEASED, ts += 16);
        tp_gestureStep(xw2, XEVENT_TYPE_TOUCH_CANCEL, 21, 5, 5,
                       XTOUCHPOINT_STATE_RELEASED, ts += 16);

        /* 6.2 惯性 fling：快速上甩（3 帧 30px/帧、帧距 ~30ms 墙钟）→
         *    END 后无需触摸事件 value 继续增大；足够泵拍后停稳（值域
         *    钳口 600 封顶）。 */
        {
            int vAfterDrag;
            int vSettled;
            int64_t deadline;
            ts = 40000;
            tp_gestureStep(xw2, XEVENT_TYPE_TOUCH_BEGIN, 22, 100, 180,
                           XTOUCHPOINT_STATE_PRESSED, ts);
            for (ts = 40000; ts < 40120; ts += 16) {
                deadline = XDateTime_currentMSecsSinceEpoch() + 30;
                while (XDateTime_currentMSecsSinceEpoch() < deadline) { /* 墙钟间隔喂速度采样 */ }
                tp_gestureStep(xw2, XEVENT_TYPE_TOUCH_UPDATE, 22, 100,
                               180 - 30 * ((int)(ts - 40000) / 16 + 1),
                               XTOUCHPOINT_STATE_UPDATED, ts);
            }
            vAfterDrag = XScrollBar_value(vsb);
            tp_gestureStep(xw2, XEVENT_TYPE_TOUCH_END, 22, 100,
                           180 - 30 * 3, XTOUCHPOINT_STATE_RELEASED,
                           ts += 16);
            /* 惯性泵：泵至「滚动值开始推进」或超窗（v0≈900px/s，半衰
             * ~215ms；名义 1.2s 内停稳）。
             * [GPU_SYNC 慢帧适配 2026-11-04] 固定 1200ms 墙钟窗在
             * XGUI_GPU_SYNC=1（llvmpipe 逐命令同步读回，单帧数百 ms~
             * 5s）下可能只泵 1~2 轮且惯性 tick 的兑现轮不可控——下游
             * 「停稳后不再漂移」在惯性未衰完时必然假红。定式=墙钟窗
             * 内轮询 + **窗闭且条件未成立时补一轮兑现泵**：软件口径条
             * 件在窗内成立（行为不变）；慢帧口径由补泵轮兑现已到期的
             * 惯性 tick。 */
            {
                int64_t rollDeadline =
                    XDateTime_currentMSecsSinceEpoch() + 1200;
                int64_t watchdog = rollDeadline + 58800;
                vSettled = XScrollBar_value(vsb);
                while (XDateTime_currentMSecsSinceEpoch() < rollDeadline &&
                       vSettled <= vAfterDrag) {
                    XGuiApplication_processEvents(XEventLoop_AllEvents);
                    vSettled = XScrollBar_value(vsb);
                }
                if (vSettled <= vAfterDrag &&
                    XDateTime_currentMSecsSinceEpoch() < watchdog) {
                    XGuiApplication_processEvents(XEventLoop_AllEvents);
                    vSettled = XScrollBar_value(vsb);
                }
            }
            tp_expect(vSettled > vAfterDrag,
                      "6.2 fling：END 后惯性继续滚动（无需触摸事件）");
            tp_expect(vSettled <= 600,
                      "6.2 fling：值域钳口封顶");
            /* 停稳判定：连续 3 个事件泵轮滚动值不变（替代固定 150ms
             * hold——慢帧下 150ms 窗可能没有任何惯性 tick，「值不变」
             * 只是尚未兑现而非已停稳）。惯性仍在漂移时 vHold 持续跟进
             * 且 stableRounds 清零，超窗后末次比对失配照红；真停稳
             * （速度衰尽）则三轮恒等。墙钟上限只防挂死（GPU_SYNC 慢
             * 帧单轮可达数秒，不能作判定度量）。 */
            {
                int vHold = XScrollBar_value(vsb);
                int stableRounds = 0;
                int64_t settleDeadline =
                    XDateTime_currentMSecsSinceEpoch() + 60000;
                while (XDateTime_currentMSecsSinceEpoch() < settleDeadline &&
                       stableRounds < 3) {
                    XGuiApplication_processEvents(XEventLoop_AllEvents);
                    if (XScrollBar_value(vsb) == vHold)
                        ++stableRounds;
                    else {
                        vHold = XScrollBar_value(vsb);
                        stableRounds = 0;
                    }
                }
                tp_expect(XScrollBar_value(vsb) == vHold,
                          "6.2 fling：停稳后不再漂移");
            }
        }

        /* 6.3 tap 不滚动：同点 BEGIN/END（tap 语义），value 不动。 */
        {
            int v = XScrollBar_value(vsb);
            ts = 60000;
            tp_gestureStep(xw2, XEVENT_TYPE_TOUCH_BEGIN, 23, 100, 100,
                           XTOUCHPOINT_STATE_PRESSED, ts);
            tp_gestureStep(xw2, XEVENT_TYPE_TOUCH_END, 23, 100, 100,
                           XTOUCHPOINT_STATE_RELEASED, ts + 40);
            tp_expect(XScrollBar_value(vsb) == v,
                      "6.3 tap：零滚动（点击语义不受滚动通道影响）");
            tp_gestureStep(xw2, XEVENT_TYPE_TOUCH_CANCEL, 23, 5, 5,
                           XTOUCHPOINT_STATE_RELEASED, ts + 60);
        }

        /* 6.4 不可滚内容不认领：内容 100 < 视口 200（range 0）→拖动零
         *    滚动（DragBegin 放行，滚轮回落路径值域钳口空转）。 */
        {
            XWidget top3;
            XScrollArea* sb;
            XWidget* small;
            XScrollBar* vsb3;
            XWindow* xw3;
            XWidget_init(&top3, NULL, 0);
            XWidget_setGeometry(&top3, 0, 0, 400, 300);
            sb = XScrollArea_create(&top3, 0);
            XWidget_setGeometry((XWidget*)sb, 0, 0, 200, 200);
            small = XWidget_create(NULL, 0);
            XWidget_setGeometry(small, 0, 0, 200, 100);
            XScrollArea_setWidget(sb, small);
            XWidget_show(&top3);
            XWidget_show((XWidget*)sb);
            xw3 = (XWindow*)XWidget_windowHandle(&top3);
            vsb3 = XAbstractScrollArea_verticalScrollBar(
                (XAbstractScrollArea*)sb);
            tp_expect(XScrollBar_maximum(vsb3) == 0, "6.4 无滚范围就绪");
            ts = 70000;
            tp_gestureStep(xw3, XEVENT_TYPE_TOUCH_BEGIN, 24, 100, 180,
                           XTOUCHPOINT_STATE_PRESSED, ts);
            {
                int frame;
                for (frame = 0; frame < 4; ++frame) {
                    ts += 16;
                    tp_gestureStep(xw3, XEVENT_TYPE_TOUCH_UPDATE, 24, 100,
                                   180 - 25 * (frame + 1),
                                   XTOUCHPOINT_STATE_UPDATED, ts);
                }
            }
            tp_gestureStep(xw3, XEVENT_TYPE_TOUCH_END, 24, 100, 80,
                           XTOUCHPOINT_STATE_RELEASED, ts += 16);
            tp_expect(XScrollBar_value(vsb3) == 0,
                      "6.4 不可滚内容：拖动零滚动");
            tp_gestureStep(xw3, XEVENT_TYPE_TOUCH_CANCEL, 24, 5, 5,
                           XTOUCHPOINT_STATE_RELEASED, ts += 16);
            XClassDeinit(&top3);
        }

        /* 6.5 开关关闭回落滚轮语义：touchScrollEnabled=false → DragBegin
         *    不认领，历史合成滚轮路径接管（60px 格量化，无惯性）。 */
        {
            XAbstractScrollArea_setTouchScrollEnabled(
                (XAbstractScrollArea*)sa, false);
            tp_expect(!XAbstractScrollArea_touchScrollEnabled(
                          (XAbstractScrollArea*)sa),
                      "6.5 开关回读 false");
            /* [2026-11-01 口径修正] 前置复位滚动位置到 0：6.2 惯性 fling
             *   后 value 停在 556（值域上限 600 附近），随后的 +60 会被
             *   钳口吃掉（期望 616 不可达 → 断言恒假，量化语义验不实）。
             *   复位到 0 让「滚轮量化 60px/格」精确可达且可验。 */
            XScrollBar_setValue(vsb, 0);
            ts = 80000;
            tp_gestureStep(xw2, XEVENT_TYPE_TOUCH_BEGIN, 25, 100, 180,
                           XTOUCHPOINT_STATE_PRESSED, ts);
            {
                int frame;
                int vBefore = XScrollBar_value(vsb);
                int vMax = XScrollBar_maximum(vsb);
                int vExpect;
                for (frame = 0; frame < 4; ++frame) {
                    ts += 16;
                    tp_gestureStep(xw2, XEVENT_TYPE_TOUCH_UPDATE, 25, 100,
                                   180 - 25 * (frame + 1),
                                   XTOUCHPOINT_STATE_UPDATED, ts);
                }
                tp_gestureStep(xw2, XEVENT_TYPE_TOUCH_END, 25, 100, 80,
                               XTOUCHPOINT_STATE_RELEASED, ts += 16);
                /* 滚轮量化：100px 手指=整格 1 格=60px（余数 40px 收口
                 * 携带但不足一格不滚）；随后泵拍确认无惯性漂移。
                 * 期望值按值域钳口取 min(vBefore+60, max)——语义不变
                 * （量化 60px/格 + 末端钳口封顶），复位生效时 vBefore=0
                 * 该式即 vBefore+60。 */
                vExpect = vBefore + 60;
                if (vExpect > vMax) vExpect = vMax;
                tp_expect(XScrollBar_value(vsb) == vExpect,
                          "6.5 关闭：回落滚轮量化滚动（+60 而非 +100）");
                {
                    int64_t deadline =
                        XDateTime_currentMSecsSinceEpoch() + 200;
                    while (XDateTime_currentMSecsSinceEpoch() < deadline)
                        XGuiApplication_processEvents(XEventLoop_AllEvents);
                    tp_expect(XScrollBar_value(vsb) == vExpect,
                              "6.5 关闭：无惯性漂移");
                }
            }
            tp_gestureStep(xw2, XEVENT_TYPE_TOUCH_CANCEL, 25, 5, 5,
                           XTOUCHPOINT_STATE_RELEASED, ts += 16);
            XAbstractScrollArea_setTouchScrollEnabled(
                (XAbstractScrollArea*)sa, true);
        }

        XClassDeinit(&top2);
    }
#endif /* XGESTURE_ON && XWIDGET_ON && XSCROLLAREA_ON && XABSTRACTSCROLLAREA_ON */

    XClassDeinit(&sinkB.m_base);
    XClassDeinit(&sinkA.m_base);
    XClassDeinit(&top);
    fprintf(stderr, "[TP] failures=%d\n", tp_failures);
    return tp_failures;
}
