/**
 * @file       XToolTip.c
 * @brief      工具提示静态 API 类实现（对标 Qt 6.8 QToolTip 全部公共 API）。
 * @details    与同名头文件的公共 API 一一对应；内部为模块级静态状态，
 *             全局提示控件惰性创建/复用。无窗口环境安全退化（仅存储
 *             状态不显示，见函数级注释）。
 * @author     XinYueC 团队
 */

#if XGUI_ON

#include "XToolTip.h"
#include "XMemory.h"
#include "XVarList.h"
#include "XGuiConfig.h"
#include "XTimer.h"
#include "XWidget_Protected.h"
#include "XGuiApplication.h" /* 兴趣点所在屏（XGuiApplication_screenAt）。 */
#include "XScreen.h"         /* 提示落位钳制（XScreen_geometry，对标 QScreen::geometry）。 */
#if XCURSOR_ON
#include "XCursor.h"         /* 落位光标偏移的尺寸源（内建箭头精灵尺寸）。 */
#endif

#if XWIDGET_ON
#if XWIDGET_ON && XFRAME_ON && XLABEL_ON
#include "XLabel.h"
#endif /* XWIDGET_ON && XFRAME_ON && XLABEL_ON */

/* ==================== 模块级静态状态 ==================== */

/** @brief 当前提示文本（对象拥有；NULL 表示无文本）。 */
static XString* s_tooltipText = NULL;
/** @brief 当前可见标志。 */
static bool s_tooltipVisible = false;
/** @brief 当前提示位置（屏幕坐标）。 */
static int s_tooltipX = 0;
static int s_tooltipY = 0;
/** @brief 关联控件（借用；不拥有）。 */
static XWidget* s_tooltipRelatedWidget = NULL;
/** @brief 已存锚定矩形（全局坐标；零宽高=无 rect，等价 Qt `QRect()`）。
 *         Qt 的 QTipLabel::rect 有两用：tipChanged 里 `rect.contains(pos)`
 *         判「兴趣点是否已离开锚定区」，以及 mouseMoveEvent 的移出隐藏；
 *         **落位由 placeTip(pos) 负责，rect 在 placeTip 里零引用**
 *         （qtooltip.cpp:346-400 全文不读 rect）。本实现同口径：rect 只做
 *         判重/移出隐藏，**不再作落位锚**（见 XToolTip_showText 的落位段）。 */
static XRect s_tooltipRect = { .x = 0, .y = 0, .width = 0, .height = 0 };
/** @brief 显示时长记录（本实现不启动定时器）。 */
static int s_tooltipMsecShowTime = -1;
/** @brief 全局提示控件（对象拥有；惰性创建）。 */
static XWidget* s_tooltipWidget = NULL;
/** @brief 已设置的字体与标志（未设置时返回默认字体）。 */
static XFont s_tooltipFont;
static bool s_tooltipFontSet = false;
#if XPALETTE_ON
/** @brief 已设置的调色板与标志（未设置时返回默认调色板）。 */
static XPalette s_tooltipPalette;
static bool s_tooltipPaletteSet = false;
#endif
/** @brief 到期自动隐藏定时器（对标 QTipLabel::expireTimer，
 *         qtooltip.cpp:103）：showText 时按 msecShowTime 或默认
 *         「10000 + 40×max(0,字符数−100)」重启（restartExpireTimer，
 *         qtooltip.cpp:165），触发即整块收起（timerEvent→
 *         hideTipImmediately，qtooltip.cpp:275/257）。 */
static XTimer* s_expireTimer = NULL;
/** @brief 淡出隐藏定时器（对标 QTipLabel::hideTimer：hideTip 启动
 *         300ms 后真正隐藏，qtooltip.cpp:251-255）。 */
static XTimer* s_hideTimer = NULL;
/** @brief 淡出进行中标志（等价 QTimer::isActive 守卫：重复 hideText
 *         不重置剩余时长，qtooltip.cpp:253 `if (!hideTimer.isActive())`）。 */
static bool s_tooltipHiding = false;

/* ==================== 锚控件事件过滤器（qtooltip.cpp:283-332 的
 * Leave/MouseMove 分支落地） ====================
 * Qt 的 QTipLabel 在构造时 `qApp->installEventFilter(this)`
 * （qtooltip.cpp:160），过滤器覆盖全部对象；其中与「rect 契约」相关的
 * 两支：
 *   - `case QEvent::Leave: hideTip();`（qtooltip.cpp:296-297）；
 *   - `case QEvent::MouseMove: if (o == widget && !rect.isNull() &&
 *     !rect.contains(...)) hideTip();`（qtooltip.cpp:329-331）。
 * 本实现把过滤器装在**锚控件**上（XWhatsThis/XSizeGrip 同款独立 XObject
 * 过滤器，不占锚控件自己的 EventFilter 虚槽），两事件都走
 * XToolTip_hideText（= QTipLabel::hideTip 的 300ms 淡出）。
 * 摘装纪律：过滤器**随锚粘住**（s_filterWidget），只在「换锚/锚亡」时动
 * m_filters 表——hideText 的淡出/到期回调里摘装会踩在
 * VXCoreApplication_notify 遍历 receiver->m_filters 的中途（同
 * XWhatsThis.c 记录的「遍历中改表」风险）；隐藏后过滤器由
 * s_tooltipVisible 前置早退哑化（等价 Qt「实例销毁后无过滤器动作」）。 */

/** @brief 锚过滤器私有类（不新增虚槽，虚表容量直接取父类 XObject 的
 *         槽数——同 XAbstractScrollAreaFilter 的写法；自定义枚举会把
 *         容量定成 1，XVTABLE_INHERIT 追加父槽时触发「stack 槽位溢出」）。 */
typedef struct XTTFilter
{
    XObject m_base;              /**< 基类；必须是第一个成员。 */
} XTTFilter;

static bool xtt_filterEvent(XObject* self, XObject* watched, XEvent* event);
static void xtt_anchorDestroyed(XObject* receiver, XVarList* args);

static XVtable* XTTFilter_class_init(void)
{
    XVTABLE_INIT_DEFAULT_SIZE(EXObject_END_SIZE)
    /* 私有类也要有类名：XObject_className/dumpObjectTree 依赖它（否则
     * 回落 "XObject"），诊断输出失去指向。 */
    XCLASS_SET_CLASS_NAME_DEFAULT("XToolTipFilter");
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXObject_EventFilter, xtt_filterEvent);
    return XVTABLE_DEFAULT;
}

/** @brief 锚过滤器对象（进程级常驻；惰性创建，归模块所有）。 */
static XObject* s_tooltipFilter = NULL;
/** @brief 当前装有过滤器的锚控件（借用；锚亡由 destroyed 直连槽清空，
 *         对标 Qt 的 QPointer<QWidget> widget 自动置空）。 */
static XWidget* s_filterWidget = NULL;

/** @brief 锚控件销毁槽：清借用指针。不清的话，锚先亡后再次 showText
 *         换锚时 xtooltip_syncFilter 会对已释放对象调 removeEventFilter
 *         （UAF，同 XSizeGrip.c 对 m_topLevel 的处理口径）。 */
static void xtt_anchorDestroyed(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args;
    s_filterWidget = NULL;
}

/** @brief 过滤器主体：只认当前锚的 Leave / MouseMove，其余对象与事件
 *         一律放行。恒返回 false 不吞事件（Qt 同——QTipLabel::eventFilter
 *         不 return true，锚控件自身的事件处理不受影响）。
 * @details 坐标口径：Qt 的 rect 是控件局部矩形、事件点是局部点
 *          （qtooltip.cpp:330 `static_cast<QMouseEvent*>(e)->position()`）；
 *          本实现的 s_tooltipRect 全程**全局坐标**（调用点约定，见
 *          XToolTip_showText 的 tipChanged 段），故把事件局部点经
 *          mapToGlobal 折成全局再做 contains——与 Qt 的
 *          `widget->mapFromGlobal(pos)`（mouseMoveEvent 分支，
 *          qtooltip.cpp:234-236）互为逆映射，判别等价。 */
static bool xtt_filterEvent(XObject* self, XObject* watched, XEvent* event)
{
    (void)self;
    if (!watched || !event || !s_tooltipVisible) return false;
    if (watched != (XObject*)s_filterWidget) return false; /* o == widget */
    switch (XEvent_type(event)) {
    case XEVENT_TYPE_LEAVE:
        /* qtooltip.cpp:296-297：`case QEvent::Leave: hideTip();`——鼠标
         * 离开锚控件同样收提示。Qt 的过滤器装在 qApp 上对**任意**对象的
         * Leave 都收；本过滤器装在锚上，widget==NULL 的提示无锚可装
         * （移出/离开不收，残留到到期），属已知边界。 */
        XToolTip_hideText();
        break;
    case XEVENT_TYPE_MOUSE_MOVE: {
        const XMouseEvent* mouse = (const XMouseEvent*)event;
        XPoint global;
        /* qtooltip.cpp:330：`!rect.isNull()` 守卫——已存矩形为空时
         * 移动不触发移出隐藏。 */
        if (XRect_isNull(&s_tooltipRect)) break;
        global = XWidget_mapToGlobal(s_filterWidget, &mouse->m_position);
        /* qtooltip.cpp:329-331：出 rect ⇒ hideTip（300ms 淡出，同
         * hideText 路径；淡出窗口内重复触发不重置剩余时长）。 */
        if (!XRect_contains(&s_tooltipRect, global.x, global.y))
            XToolTip_hideText();
        break;
    }
    default:
        break;
    }
    return false;
}

/** @brief 确保锚过滤器对象存在（一次分配常驻到进程结束；分配失败时
 *         退化为旧行为——无移出收口，提示残留到到期）。 */
static void xtooltip_ensureFilter(void)
{
    if (s_tooltipFilter) return;
    s_tooltipFilter = (XObject*)XMemory_malloc(sizeof(XTTFilter),
                                               XCLASS_DEFAULT_MEMORY_TYPE);
    if (!s_tooltipFilter) return;
    XObject_init(s_tooltipFilter);
    XClassSetVtable(s_tooltipFilter, XTTFilter);
    Set_Class_Memory(s_tooltipFilter, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(s_tooltipFilter, true);
}

/** @brief 维护锚控件上的过滤器装/摘（对标 QTipLabel 构造的
 *         `qApp->installEventFilter(this)`，qtooltip.cpp:160）。
 * @param widget 本 showText 的锚控件；NULL ⇒ 无锚可观察，摘掉旧锚上的。
 * @note  幂等：s_filterWidget == widget 时零动作（避免重复 connect 与
 *        installEventFilter 的「先移除再前置」搬动）；换锚才摘旧装新。
 *        摘装点只在 showText 的锚变更处，不在淡出/到期回调里（见节首
 *        注释的遍历中改表风险）。 */
static void xtooltip_syncFilter(XWidget* widget)
{
    if (s_filterWidget == widget) return; /* 同锚：不重复 connect。 */
    if (s_filterWidget) {
        XObject_disconnect((XObject*)s_filterWidget,
                           XSignal(XObject_destroyed_signal),
                           s_tooltipFilter, xtt_anchorDestroyed);
        XObject_removeEventFilter((XObject*)s_filterWidget, s_tooltipFilter);
        s_filterWidget = NULL;
    }
    if (!widget) return;
    xtooltip_ensureFilter();
    if (!s_tooltipFilter) return;
    XObject_installEventFilter((XObject*)widget, s_tooltipFilter);
    /* 锚先亡时置空借用指针（destroyed 直连槽；框架析构同时把锚从过滤器
     * 的 m_watchedObjects 双向反登记，不留悬挂登记）。 */
    XObject_connect((XObject*)widget, XSignal(XObject_destroyed_signal),
                    s_tooltipFilter, xtt_anchorDestroyed,
                    XConnectionType_Direct);
    s_filterWidget = widget;
}

/** @brief 立即隐藏（对标 QTipLabel::hideTipImmediately，
 *         qtooltip.cpp:257-262：close + deleteLater；本实现收起窗口并
 *         清空模块状态）。 */
static void xtooltip_hideImmediately(void)
{
    if (s_hideTimer)
        XTimer_stop_base(s_hideTimer);
    s_tooltipHiding = false;
    /* 到期/隐藏即停表（对标 QTipLabel::timerEvent 触发后双 stop，
     * qtooltip.cpp:277-278；复用路径 restartExpireTimer 亦先 stop）。 */
    if (s_expireTimer)
        XTimer_stop_base(s_expireTimer);
    if (s_tooltipWidget) {
        XWidget_hide(s_tooltipWidget);
    }
    if (s_tooltipText) {
        XClassDelete((XClass*)s_tooltipText);
        s_tooltipText = NULL;
    }
    s_tooltipVisible = false;
    s_tooltipRelatedWidget = NULL;
    s_tooltipMsecShowTime = -1;
    /* 判重状态整体作废（等价 Qt 的 QTipLabel 实例 deleteLater：新提示按
     * 新状态创建）。矩形清成零矩形（isNull）。 */
    XRect_init(&s_tooltipRect, 0, 0, 0, 0);
}

/** @brief 淡出定时器回调：300ms 到点后真正隐藏。 */
static void xtooltip_hideCb(void* userData, XTimerData* timer)
{
    (void)userData; (void)timer;
    xtooltip_hideImmediately();
}

/** @brief 启动淡出隐藏定时（对标 QTipLabel::hideTip：
 *         `if (!hideTimer.isActive()) hideTimer.start(300, this);`）。
 * @note  已在进行中的淡出不重置剩余时长（Qt 同）；调用方用
 *        s_tooltipVisible 闸保证只在可见态进入一次。 */
static void xtooltip_startHideTimer(void)
{
    if (s_tooltipHiding)
        return; /* Qt：hideTimer 已活动则不重启（不延长淡出）。 */
    if (!s_hideTimer) {
        s_hideTimer = XTimer_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
        if (!s_hideTimer) {
            /* 无定时器设施（无调度器环境）：退化为立即隐藏，保证状态
             * 不悬挂（Qt 在无事件循环时同样收不到定时器）。 */
            xtooltip_hideImmediately();
            return;
        }
        XTimer_setSingleShot(s_hideTimer, true);
        XTimer_setAutoDelete(s_hideTimer, false);
        XTimer_setTimerCallback(s_hideTimer, xtooltip_hideCb);
    }
    s_tooltipHiding = true;
    XTimer_setTimeout(s_hideTimer, 300);
    XTimer_start_base(s_hideTimer);
}

/** @brief 取消未决的淡出隐藏（重新显示被复用/改文本时调用，对标
 *         QTipLabel::restartExpireTimer 的 `hideTimer.stop()`）。 */
static void xtooltip_stopHideTimer(void)
{
    if (s_hideTimer)
        XTimer_stop_base(s_hideTimer);
    s_tooltipHiding = false;
}

/** @brief 确保全局提示控件存在（XLabel 优先；XLABEL_ON=0 时退化为
 *         普通顶层 XWidget，仅存储不显示文本）。 */
static XWidget* xtooltip_ensureWidget(void)
{
    if (s_tooltipWidget) return s_tooltipWidget;
#if XWIDGET_ON && XFRAME_ON && XLABEL_ON
    {
        XLabel* label = XLabel_create(NULL, 0);
        s_tooltipWidget = (XWidget*)label;
    }
#else
    s_tooltipWidget = XWidget_create(NULL, 0);
#endif
    /* 对标 Qt：QTipLabel 以 Qt::ToolTip 窗口类型构造（qtooltip.cpp:144
     * `QLabel(w, Qt::ToolTip | Qt::BypassGraphicsProxyWidget)`）。
     * 修复 night #35②（复扫实锤 Depth:32+缓冲全黑）：此前默认 Window
     * 类型不在平台层瞬态弹层族内，XPlatformNativeWindow_create 的
     * 屏幕默认 visual/depth 修复（Popup/ToolTip/Splash 集合，XWindow.h
     * XWindowType_ToolTip）被错过，depth-32 弹层被根合成排除→永不上
     * 屏；显式设 ToolTip 类型后走 override-redirect + 默认 visual，
     * 并落 _NET_WM_WINDOW_TYPE_TOOLTIP。须在建窗前设置（本控件惰性
     * 建窗于首次 showText）。 */
    XWidget_setWindowFlags(s_tooltipWidget,
                           (XWidgetFlags)XWindowType_ToolTip);
    /* 提示底填充（复扫-3 #35 残留）：XLabel 无 autoFillBackground 不画
     * 背景，新建窗 backing store 无内容→上屏纯黑条。开自动填充走
     * Window 角色底色+黑字（对标 QTipLabel 浅底黑字样式口径）。 */
    XWidget_setAutoFillBackground(s_tooltipWidget, true);
    return s_tooltipWidget;
}

/** @brief 应用已存储字体/调色板到提示控件（若已创建）。 */
static void xtooltip_applyAppearance(void)
{
    if (!s_tooltipWidget) return;
    if (s_tooltipFontSet)
        XWidget_setFont(s_tooltipWidget, &s_tooltipFont);
#if XPALETTE_ON
    if (s_tooltipPaletteSet)
        XWidget_setPalette(s_tooltipWidget, &s_tooltipPalette);
#endif
}

/** @brief 释放当前文本并保存新文本（深拷贝）。 */
static void xtooltip_setText(const XString* text)
{
    if (s_tooltipText) {
        XClassDelete((XClass*)s_tooltipText);
        s_tooltipText = NULL;
    }
    if (text)
        s_tooltipText = XString_create_copy(text);
#if XWIDGET_ON && XFRAME_ON && XLABEL_ON
    if (s_tooltipWidget)
        XLabel_setText((XLabel*)s_tooltipWidget, text);
#endif
}

/** @brief 按 sizeHint 调整提示窗口尺寸（对标 Qt QTipLabel::updateSize
 *         qtooltip.cpp:193：showText 前 resize(sizeHint())——提示窗口
 *         尺寸必须随文本重算）。
 *  @details 修复 night #35：此前 showText 只 move+show、从不 resize，
 *           提示窗口保持创建默认几何（≈30 宽 ×375 高），文本按窄长
 *           窗口逐字换行渲染成竖条。XGui 无 Qt 的 mightBeRichText/
 *           屏幕宽度换行回退（@note），取 sizeHint 直用；宽度 +1 与
 *           Qt 的 extra(1,0) 同口径。 */
static void xtooltip_updateSize(void)
{
#if XWIDGET_ON && XFRAME_ON && XLABEL_ON
    XSize hint;
    if (!s_tooltipWidget) return;
    hint = XWidget_sizeHint_base((const XWidget*)s_tooltipWidget);
    if (hint.width <= 0 || hint.height <= 0) return;
    XWidget_resize(s_tooltipWidget, hint.width + 1, hint.height);
#endif
}

/** @brief 到期自动隐藏回调（对标 QTipLabel::timerEvent 的 expireTimer
 *         分支，qtooltip.cpp:275-280：hideTimer/expireTimer 任一触发都
 *         hideTipImmediately）。单发定时器触发后框架自停（VXObject_
 *         timerEvent 对 singleShot 的处理），此处只需收起提示。 */
static void xtooltip_expireCb(void* userData, XTimerData* timer)
{
    (void)userData; (void)timer;
    /* 到期是"立即收起"而非淡出（对标 QTipLabel::timerEvent 对
     * hideTimer/expireTimer 任一触发都调 hideTipImmediately，
     * qtooltip.cpp:275-280）。 */
    xtooltip_hideImmediately();
}

/** @brief 重启到期定时器（对标 QTipLabel::restartExpireTimer，
 *         qtooltip.cpp:165-173：msecDisplayTime>0 直接采用，否则按
 *         文本长度 10000+40×max(0,len−100) 毫秒；文本越长驻留越久）。
 *         无调度器（无窗口环境）时 XTimer_start_base 内部注册失败，
 *         安全退化为不自动隐藏。 */
static void xtooltip_restartExpire(int msecShowTime)
{
    if (!s_expireTimer) {
        s_expireTimer = XTimer_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
        if (!s_expireTimer) return;
        XTimer_setSingleShot(s_expireTimer, true);
        XTimer_setAutoDelete(s_expireTimer, false);
        XTimer_setTimerCallback(s_expireTimer, xtooltip_expireCb);
    }
    if (msecShowTime > 0) {
        XTimer_setTimeout(s_expireTimer, (size_t)msecShowTime);
    } else {
        size_t chars = s_tooltipText
                           ? XContainer_size_base((const XContainer*)s_tooltipText)
                           : 0;
        size_t extra = chars > 100 ? chars - 100 : 0;
        XTimer_setTimeout(s_expireTimer, 10000 + 40 * extra);
    }
    XTimer_start_base(s_expireTimer);
}

/** @brief 取提示落位用的光标尺寸（对标 QTipLabel::placeTip 的
 *         `platformScreen->cursor()->size()`，qtooltip.cpp:373-377）。
 *  @details Qt 从平台光标读尺寸，再经 QHighDpi::fromNativePixels 折算成
 *           逻辑像素；**与光标形状无关**（同一屏恒同尺寸）。各平台口径：
 *             - 通用缺省 `QPlatformCursor::size()` = (16,16)
 *               （qplatformcursor.cpp:101-104）；
 *             - X11/xcb 取平台主题 `MouseCursorSize`，缺省回落 **24**
 *               （qxcbcursor.cpp:292-297 `return QSize(24, 24);`）。
 *           **本框架的边界**：`XCursorPlatformBackend` 只有 4 个钩子
 *           （查位置/移位置/应用到窗口/清窗口光标，见 XCursor.h:234-246），
 *           **没有尺寸查询口**，也没有 Qt 的 platformTheme 主题提示通道 ⇒
 *           无平台后端尺寸可优先取。故这里保留框架现有的光标值：内建经典
 *           箭头精灵尺寸 XCURSOR_SW_ARROW_W/H（12×19，XCursor.h:301-302 /
 *           XCursor.c:421-429），口径等价 Qt 通用缺省的 `size()`（与形状
 *           无关的全局常量）。**已知偏差**：xcb 缺省是 24，故本实现的偏移
 *           比 Qt/xcb 少 5px（19 vs 24）——等 XCursor 增加尺寸钩子
 *           （或在后端注册时传入主题尺寸）后，本函数只改取值来源即可，
 *           落位公式不动。XCURSOR_ON=0（光标模块整体裁剪）时回落到 Qt
 *           通用缺省 (16,16)；钩子返回非正值（未初始化/裁剪）时同样回落
 *           (16,16)，避免零/负偏移。
 *  @param w 输出宽（可为 NULL）；h 输出高（可为 NULL）。
 *  @return 无返回值。 */
static void xtooltip_cursorSize(int* w, int* h)
{
    int cw = 16;
    int ch = 16;
#if XCURSOR_ON
    cw = XCursor_swArrowWidth();
    ch = XCursor_swArrowHeight();
    if (cw <= 0) cw = 16;
    if (ch <= 0) ch = 16;
#endif
    if (w) *w = cw;
    if (h) *h = ch;
}

/* ==================== 静态 API（对标 QToolTip） ==================== */

void XToolTip_showText(int x, int y, const XString* text, XWidget* widget,
                       const XRect* rect, int msecShowTime)
{
    int px = x;
    int py = y;
    /* 有效锚定矩形（对标 QTipLabel::setTipRect，qtooltip.cpp:265-270：
     * rect 非空但 w 为 NULL 时 Qt 告警并**整体忽略**——widget/rect 都不
     * 更新；本实现的 rect 是全局矩形、widget 是锚定控件，同口径：没有
     * 关联控件就不存在可信的兴趣区域，rect 一律按空处理）。 */
    const XRect* anchorRect = (rect && widget) ? rect : NULL;

    if (!text || XContainer_size_base((const XContainer*)text) == 0) {
        /* 空文本等价 hideText（对标 QToolTip::showText 的
         * text.isEmpty() 分支，qtooltip.cpp:439-446：空文本隐藏当前
         * 提示并返回；NULL 与零长度 XString 同路径）。 */
        XToolTip_hideText();
        return;
    }
    /* 复用判重（逐条复刻 QTipLabel::tipChanged，qtooltip.cpp:402-414，
     * 以及 QToolTip::showText 的复用分支 qtooltip.cpp:441-457）：
     *   `if (text != 当前文本) return true;`
     *   `if (o != widget)        return true;`
     *   `if (!rect.isNull())     return !rect.contains(pos);`
     *   `else                    return false;`
     * 注意 Qt 的 rect 是 **QTipLabel 已存的那一份**，传入的新 rect 不参与
     * 比较——它只在「确认变化」后经 setTipRect 落库（qtooltip.cpp:453），
     * 并在 placeTip 里重摆。故「同一文本 + 同一控件 + 新兴趣点仍落在已存
     * 矩形内」⇒ return false ⇒ 不移动、不重设文本、不重启到期计时、也
     * **不更新已存矩形**（原文「If the text is the same as the currently
     * shown tooltip, the tip will not move」，qtooltip.cpp:433-434）。
     *
     * 坐标约定：Qt 的 pos 是全局点、rect 是控件局部矩形，tipChanged 前先
     * `w->mapFromGlobal(pos)`（qtooltip.cpp:448-451）；本框架的 rect 由
     * 各调用点（XWidget ENTER 链、XTabBar/XMenu/XToolBox 悬停条目）按
     * **全局矩形**传入，与 pos 同一坐标系 ⇒ 直接以 (x,y) 做 contains，
     * 不做控件局部映射。矩形空值语义用框架原语 XRect_isNull（等价
     * QRect::isNull，qrect.h:164-165：宽高同时为 0，与原点无关）。 */
    if (s_tooltipVisible && s_tooltipText &&
        XString_equals(s_tooltipText, text, XChar_CaseSensitive) &&
        s_tooltipRelatedWidget == widget) {
        if (XRect_isNull(&s_tooltipRect))
            return; /* Qt 的 `rect.isNull()` 分支 ⇒ tipChanged false。 */
        if (XRect_contains(&s_tooltipRect, x, y))
            return; /* 新兴趣点仍在已存矩形内 ⇒ tipChanged false。 */
        /* 落在已存矩形外 ⇒ tipChanged true：往下走重摆（并更新已存矩形）。 */
    }
    xtooltip_ensureWidget();
    if (!s_tooltipWidget) {
        /* 无窗口环境：仅存储状态，安全退化不显示。 */
        xtooltip_stopHideTimer(); /* 取消可能的未决淡出（Qt reuseTip 同） */
        s_tooltipX = x;
        s_tooltipY = y;
        s_tooltipRelatedWidget = widget;
        s_tooltipMsecShowTime = msecShowTime;
        if (anchorRect)
            s_tooltipRect = *anchorRect;
        else
            XRect_init(&s_tooltipRect, 0, 0, 0, 0);
        /* 锚过滤器随锚维护（退化路径同样收口：无窗口时提示不显示，
         * 但锚上的 MouseMove/Leave 判定与状态机照常一致）。 */
        xtooltip_syncFilter(widget);
        xtooltip_setText(text);
        s_tooltipVisible = true;
        return;
    }
    s_tooltipX = x;
    s_tooltipY = y;
    s_tooltipRelatedWidget = widget;
    s_tooltipMsecShowTime = msecShowTime;
    /* 已存矩形随本次（重）摆更新——等价 setTipRect（qtooltip.cpp:453：
     * 只在 tipChanged 为真/新建提示时调用）。 */
    if (anchorRect)
        s_tooltipRect = *anchorRect;
    else
        XRect_init(&s_tooltipRect, 0, 0, 0, 0);
    /* 锚过滤器随锚维护（对标 QTipLabel 构造期的 qApp->installEventFilter，
     * qtooltip.cpp:160；新建/换锚时此处摘旧装新，复用早退分支不经此——
     * 键未变 ⇒ 锚未变 ⇒ 装置不变）。 */
    xtooltip_syncFilter(widget);
    /* 改文本/换锚点复用提示：取消未决淡出（对标 QTipLabel::reuseTip →
     * restartExpireTimer 的 `hideTimer.stop()`，qtooltip.cpp:167/178）。 */
    xtooltip_stopHideTimer();
    xtooltip_setText(text);
    xtooltip_applyAppearance();
    xtooltip_updateSize();
    /* 落位（对标 QTipLabel::placeTip，qtooltip.cpp:369-400）：Qt 一律以
     * **传入的兴趣点 pos** 加**光标偏移**落位，rect 在 placeTip 里零引用
     * ——它只服务 tipChanged 判重与 mouseMoveEvent 的「移出即隐藏」
     * （qtooltip.cpp:402-414 / 329-332）。故此处同样只按 (x,y) 落位：
     *   `QPoint p = pos;`
     *   `offset = QPoint(2, cursorSize.height());`      (qtooltip.cpp:378)
     *   `p += offset;`                                  (qtooltip.cpp:383)
     *   `if (p.x + w > 右界) p.x -= 4 + w;`             (qtooltip.cpp:386-387)
     *   `if (p.y + h > 下界) p.y -= 24 + h;`            (qtooltip.cpp:388-389)
     *   `if (p.y < 上界) p.y = 上界;`                   (qtooltip.cpp:390-391)
     *   `if (p.x + w > 右界) p.x = 右界 - w;`           (qtooltip.cpp:392-393)
     *   `if (p.x < 左界) p.x = 左界;`                   (qtooltip.cpp:394-395)
     *   `if (p.y + h > 下界) p.y = 下界 - h;`           (qtooltip.cpp:396-397)
     * 「越底上翻」是 `-= 24 + 提示高`（不是「贴到点上缘」），24 是 Qt 的
     * 硬编码常量；先按 24+高 回退，再逐边钳进边界（顺序同 Qt：同轴内
     * 「回退 → 上左钳 → 下右钳」）。
     *
     * 边界取 (x,y) 所在屏的**屏幕几何** `screen->geometry()`
     * （qtooltip.cpp:385 `QRect screenRect = screen->geometry();`）——
     * **含任务栏/面板区域**：提示是 override-redirect 顶层弹层，Qt 也只按
     * 整屏收边，**不**被 availableGeometry 抬高（旧 X 实现取可用几何 ⇒
     * 贴底时被任务栏顶起，与 Qt 差一截，2026-11-27 对齐收正）。
     * 找不到屏（无窗口系统/离屏宿主）时不做任何收边，但**光标偏移照加**
     * ——偏移来自 Qt 公式而非屏幕，与有无屏无关。
     *
     * 探针口径（任务书/既有 Qt 6.8.3 offscreen 探针记录，800×800 屏、
     * 缺省 16×16 光标、提示高 24）：pos(300,200) ⇒ 观察几何 y=218；
     * pos(150,790) 越底 ⇒ y=760。两值都等于公式 +2px，多出的 2px 是 Qt
     * 顶层提示窗的帧边距（pos+16+2=218；790+18−24−24=760），x 方向的观察
     * +4 同理是「公式 2 + 帧 2」。本框架提示窗是无边框 override-redirect
     * 弹层（见 xtooltip_ensureWidget 的 ToolTip 类型注释）⇒ 观察位置**就是**
     * 公式值 (x+2, y+光标高)；光标高取框架现有光标值（内建箭头精灵 19，
     * 来源与边界见 xtooltip_cursorSize 的 @details）。 */
    {
        XPoint interest;
        XRect screenRect;            /* Qt：screen->geometry()（整屏，含任务栏）。 */
        XScreen* screen;
        int tipW = XWidget_width(s_tooltipWidget);
        int tipH = XWidget_height(s_tooltipWidget);
        int cursorW = 16;
        int cursorH = 16;

        interest.x = x;
        interest.y = y;
        xtooltip_cursorSize(&cursorW, &cursorH);
        /* Qt 公式：`QPoint p = pos; ... p += QPoint(2, cursorSize.height())`。 */
        px = x + 2;
        py = y + cursorH;
        /* 超大手型光标（光标高 > 2×提示高）时 Qt 改贴右侧：`offset =
         * QPoint(cursorSize.width()/2, 0)`（qtooltip.cpp:379-381）。正常
         * 字号提示高 ≥ 光标高/2 ⇒ 等价不触发，仍按 Qt 原样复刻。 */
        if (cursorH > 2 * tipH) {
            px = x + cursorW / 2;
            py = y;
        }
        screenRect.x = 0; screenRect.y = 0; screenRect.width = 0; screenRect.height = 0;
        screen = XGuiApplication_screenAt(&interest);
        if (screen)
            screenRect = XScreen_geometry(screen);   /* 对标 qtooltip.cpp:385。 */
        if (screenRect.width > 0) {
            if (px + tipW > screenRect.x + screenRect.width)
                px -= 4 + tipW;                     /* 右侧放不下 → 左移提示宽+4 */
            if (px + tipW > screenRect.x + screenRect.width)
                px = screenRect.x + screenRect.width - tipW;  /* 仍越右缘 → 贴右缘 */
            if (px < screenRect.x)
                px = screenRect.x;                  /* 越左缘 → 贴左缘 */
        }
        if (screenRect.height > 0) {
            if (py + tipH > screenRect.y + screenRect.height)
                py -= 24 + tipH;                    /* 下方放不下 → 上翻提示高+24 */
            if (py < screenRect.y)
                py = screenRect.y;                  /* 越上缘 → 贴上缘 */
            if (py + tipH > screenRect.y + screenRect.height)
                py = screenRect.y + screenRect.height - tipH; /* 仍越下缘 → 贴下缘 */
        }
    }
    XWidget_move_2(s_tooltipWidget, &(XPoint){px, py});
    XWidget_show(s_tooltipWidget);
    XWidget_raise(s_tooltipWidget);
    /* 独立顶层窗口无宿主帧泵：主动完成首帧绘制上屏（参照 XMenu/
     * XComboBox 弹层口径），悬停唤起的提示必须当帧可见。 */
    XWidget_flushBackingStore(s_tooltipWidget, NULL);
    /* 到期自动隐藏（night #35：msecShowTime 此前仅存储不生效）。 */
    xtooltip_restartExpire(msecShowTime);
    s_tooltipVisible = true;
}

void XToolTip_showText_2(int x, int y, const char* utf8, XWidget* widget,
                         const XRect* rect, int msecShowTime)
{
    XString* text;
    if (!utf8) {
        XToolTip_hideText();
        return;
    }
    text = XString_create_utf8(utf8);
    if (!text) return;
    XToolTip_showText(x, y, text, widget, rect, msecShowTime);
    XClassDelete((XClass*)text);
}

void XToolTip_hideText(void)
{
    /* 对标 QToolTip::hideText（qtooltip.cpp:251-255）：
     *   `if (!QTipLabel::instance) return; QTipLabel::instance->hideTip();`
     *   → `if (!hideTimer.isActive()) hideTimer.start(300, this);`
     * ——隐藏**延迟 300ms**（淡出动画时长）。淡出期间 isVisible() 仍为
     * true、text() 仍可取（实例尚未 deleteLater）；300ms 到点才真正收起
     * 并清状态。本机 Qt 6.8 探针：hideText 后立即 isVisible()==1，
     * 350ms 后为 0。gaps 211 的旧实现为立即 XWidget_hide。
     * 判重键（文本 + 控件 + 矩形）随 xtooltip_hideImmediately 一起清除
     * ——淡出窗口内 text() 仍可读（Qt 的 QTipLabel 实例尚未 deleteLater，
     * 同口径），到点后新 showText 一律按新键重建落位。 */
    if (!s_tooltipVisible)
        return; /* 不可见/无提示：Qt 的 instance 为空分支，无操作。 */
    xtooltip_startHideTimer();
}

bool XToolTip_isVisible(void)
{
    return s_tooltipVisible;
}

XString* XToolTip_text(void)
{
    if (!s_tooltipText) return NULL;
    return XString_create_copy(s_tooltipText);
}

XFont XToolTip_font(void)
{
    XFont out;
    XFont_init(&out);
    if (s_tooltipFontSet)
        XClassCopy(&out, &s_tooltipFont);
    return out;
}

void XToolTip_setFont(const XFont* font)
{
    XFont temp;
    /* NULL 处理口径（头文件同文）：忽略并保持原状态。Qt 的
     * setFont(const QFont&) 为引用入参无 NULL 概念（qtooltip.cpp:570-573
     * 无条件赋值，默认构造 QFont 即回落应用字体）；本实现的 NULL 扩展
     * 语义取「显式忽略」分支——不做隐藏的复位副作用，调用方以默认
     * 构造 XFont 传参即可表达 Qt 的回落语义。 */
    if (!font) return;
    XFont_init(&temp);
    XClassCopy(&temp, font);
    if (s_tooltipFontSet)
        XClassMove(&s_tooltipFont, &temp);
    else {
        XFont_init(&s_tooltipFont);
        XClassMove(&s_tooltipFont, &temp);
        s_tooltipFontSet = true;
    }
    if (s_tooltipWidget)
        XWidget_setFont(s_tooltipWidget, &s_tooltipFont);
}

XPalette XToolTip_palette(void)
{
#if XPALETTE_ON
    if (!s_tooltipPaletteSet)
        return XPalette_create();
    return s_tooltipPalette;
#else
    XPalette out;
    out.m_disabled = 0;
    return out;
#endif
}

void XToolTip_setPalette(const XPalette* palette)
{
#if XPALETTE_ON
    /* NULL 处理口径（头文件同文）：忽略并保持原状态。Qt 的
     * setPalette(const QPalette&) 为引用入参无 NULL 概念
     * （qtooltip.cpp:558-563 无条件赋值，默认构造 QPalette 即回落
     * 默认配色）；本实现的 NULL 扩展语义取「显式忽略」分支——调用方
     * 以 XPalette_create() 默认值传参即可表达 Qt 的回落语义。 */
    if (!palette) return;
    if (!s_tooltipPaletteSet) {
        XPalette_init_default(&s_tooltipPalette);
        s_tooltipPaletteSet = true;
    }
    XPalette_copy(&s_tooltipPalette, palette);
    if (s_tooltipWidget)
        XWidget_setPalette(s_tooltipWidget, &s_tooltipPalette);
#else
    (void)palette;
#endif
}

/* ==================== X 扩展：提示控件观察面（非 QToolTip API） ============ */

/** @brief 返回当前全局提示控件的**借用**指针（尚未创建时为 NULL）。
 *  @details 这是 **X 扩展**（QToolTip 没有对应 API，不计入 Qt 对齐面）：
 *           Qt 侧的对齐测试经 `QApplication::topLevelWidgets()` 找
 *           `qtooltip_label` 观察落位；本框架的顶层控件注册表挂在
 *           XGuiApplication 实例上，而 `XinYueC_Static --test qt-align`
 *           宿主只建 XCoreApplication（无 GUI 应用实例）⇒ 注册表不可用。
 *           本入口为该宿主与诊断工具提供同一观察面（读 XWidget_geometry
 *           等）。返回的控件归本模块所有，调用方不得释放、隐藏或移动它。
 */
XWidget* XToolTip_tipWidget(void)
{
    return s_tooltipWidget;
}

#endif /* XWIDGET_ON */

#endif /* XGUI_ON */
