/**
 * @file       XWindowDecoration.c
 * @brief      框架级窗口装饰实现（判定/抑制/承载/输入拦截层，与桌面
 *             WM 标题栏同语义）。
 * @details    与同名头文件的公共 API 一一对应。条带绘制已迁出为树内
 *             标题条控件 XTitleBar 的 paintEvent 自绘（原 CC_TitleBar
 *             样式绘制实现单一事实源迁入该控件，本文件旧 xwd_ 绘制
 *             符号同步删除）；本模块保留归属判定（平台策略抽象）、
 *             CSD 抑制位兜底、标题条控件承载与输入拦截。输入拦截先
 *             于控件命中（XWidget_dispatchPointerEvent 头部调用），
 *             几何操作只走 XWidget/XWindow 公共 API，无平台 API 残留。
 * @author     XinYueC 团队
 */

#include "XWindowDecoration.h"
#include "XMemory.h"
#include "XObject.h"
#include "XSystem.h"
#include "XEvent.h"
#include "XStyle.h"
#include "XStyleOption.h"
#include "XScreen.h"
#include "XPlatformBackingStore.h"
#include "XImage.h" /* 拖动快照离屏图像（窗口本地全幅；XImage_reinit_ex 复用分配） */
#include "XWindow_Protected.h"
#include "XWindowEvent.h" /* 同尺寸 RESIZE 回放（全屏翻转内容区重排踢） */
#include "XWidget_Protected.h"
#include "XGestureEvent.h"   /* 手势事件载荷（减负对齐 QTouchEvent）。 */ /* XWidget_event_base：RESIZE 回放直投控件事件入口（同 XWidget.c XWidget_sendEvent 语义） */
#include "XWindowRotation.h" /* B 域条带基：rotationMapRect 正映射（像素下标口径单一实现点） */
#include "XCursor.h" /* 边缘改尺寸悬停光标：标准形状经 XWidget_setCursor 生效链 */
#include "XPlatformTheme.h"
#include "XPlatformNativeWindow.h" /* 拖拽平台指针抓取：指针出窗仍持续投递 MOVE（软件重路由的出窗盲区兜底） */
#include "XDateTime.h" /* 交互限帧计时：单调毫秒（时间源约束同 XWidget.c present 限频）；[gesture] 分相探针同源 */
#include "XTitleBar.h"
#include "XTitleBar_Protected.h"
#include "XGuiConfig.h" /* XGUIAPPLICATION_ON 开关必须先于 XGuiApplication.h 生效——否则其声明块被整体裁掉、函数按隐式声明返回 int（64 位指针截断，2026-10-04 实证；注意不可放入 FBDEV 条件块，X11 侧同样要可见） */
#include "XGuiApplication.h" /* clearOutsideWindow 扣除其他可见顶层：Z 序枚举 */
#include "XApplication.h" /* restoreExposeStrips 窗口→顶层控件反查（XApplication_topLevelWidgets） */
#include "XBackingStore.h" /* restoreExposeStrips：XBackingStore_handle 取平台后备存储 */
#include "XWindowSystemInterface.h" /* 被占顶层暴露重绘注入 */
#include <stdio.h> /* [gesture] 分相探针 stderr 报告（探针关零输出） */
#include <stdlib.h> /* XGUI_DRAG_SNAPSHOT_BLIT / XGUI_GESTURE_PROF env 门控 */
#if XGUI_ON && XPLATFORM_FBDEV_ON
#include "XPlatformDisplayDriver.h"
#endif
#if XMENU_ON
#include "XMenu.h"
#include "XAction.h"
#endif

#if XWIDGET_ON && XWINDOW_ON && XSTYLE_ON && XWINDOWEVENT_ON

/* ==================== 常量与状态 ==================== */

/** @brief 边缘改尺寸命中带宽度（W/E/S，像素）。
 *  电阻屏手指精度 ±10px 级，窄带真机实测多次才触发（昆仑通态
 *  2026-09-28 教训：6px→24px）；带与内容控件重叠按宿主双口径分流：
 *  有原生窗（桌面 WM）边缘带优先于内容子控件（对标 WM 改尺寸框帧外
 *  恒胜内容命中）；无原生窗（fbdev 直写触屏）保持子控件优先（带侵入
 *  内容区，内容可点优先）。
 *  DPI 接线：经 XStyle_dpiScaled 按屏幕逻辑 DPI 缩放（守卫下 dpr=1
 *  逐位保持 24/8 昆仑通态调校；安卓经 present 物理只会更大不会更小，
 *  dpr>1 平台自动跟随 scaleDpi）。option=NULL 恒取主屏。 */
#define XWD_RESIZE_ZONE XStyle_dpiScaled(24, NULL)
/** @brief 顶边改尺寸命中带宽度（窄带：标题栏大部分区域归拖拽移动）。 */
#define XWD_RESIZE_ZONE_N XStyle_dpiScaled(8, NULL)
/** @brief 最大化「还原并跟随拖动」的越阈判定（DPI 缩放 px）：最大化态
 *  按下标题栏只登记待定不还原，拖动越阈才「还原并跟随」，阈内松开=
 *  纯单击不还原（单击误还原根修 2026-10-11）；双击切换还原由
 *  XEVENT_TYPE_MOUSE_BUTTON_DBL_CLICK 臂承担。对标 Windows SM_CXDRAG(4)
 *  取 1.5 倍余量。 */
#define XWD_MAX_RESTORE_SLOP XStyle_dpiScaled(6, NULL)

/** @brief 无窗口管理器环境的「桌面底色」（面板原生像素）。
 *  框架即合成器：窗口外的面板区域没有 WM 铺桌面，恒为黑会被用户
 *  视作「显示不全的黑块」（昆仑通态真机 2026-09-28 用户指正）——统一
 *  填与标题栏同源的浅灰桌面底色。值为 RGB565(239,239,239)=0xEF7D（绿 6 位域 59=239；0xEBBD 曾误编码绿 30→粉紫底，真机用户指正）
 *  （本面板固定 16 位格式）；非 565 面板上呈近似深色，仅观感差异。 */
#define XWD_DESKTOP_PIXEL 0xEF7Du

/** @brief 改尺寸方向位（8 向掩码的 N/S/E/W 组合）。 */
enum {
    XWD_RZ_N = 1,
    XWD_RZ_S = 2,
    XWD_RZ_E = 4,
    XWD_RZ_W = 8
};

/**
 * @brief 单个被装饰顶层的交互状态。
 * @details 登记于静态注册表（键 = 顶层控件指针，窗口指针随查随新）；
 *          顶层控件销毁时经 XGuiApplication_removeWindow 钩子摘除。
 */
typedef struct XWindowDecorationState
{
    XWidget* m_top;        /**< 顶层控件（借用；注册表键）。 */
    XWindow* m_window;     /**< 桥接窗口（借用；ensureState 时刷新）。 */
    XWindow* m_stateLinkWindow; /**< 已连接 windowStateChanged 的窗口
                                *   （借用；注册项摘除时据此显式断开
                                *   连接——连接随任一端析构自动摘除只覆盖
                                *   "控件先亡"方向）。 */
    XWidget* m_bar;        /**< 当前生效的标题条控件（借用；自定义条优
                                先，否则为默认 XTitleBar 实例）。 */
    XWidget* m_defaultBar; /**< 本模块创建的默认 XTitleBar 实例（堆对象；
                                父=顶层；装饰失活/宿主注销时经
                                XObject_deleteLater 异步释放，见
                                xwd_dropDefaultBar，期间指针即清空）。 */
    int m_armed;           /**< 按住中的按钮子控件位（XStyleSC_TitleBar*；0 无）。 */
    int m_hot;             /**< 悬停中的按钮子控件位（0 无）。 */
    bool m_dragging;       /**< 标题栏拖拽移动进行中。 */
    XPoint m_dragLast;     /**< 拖拽上一采样点（全局坐标；窗口自身移动
                                不改变全局系，增量才不自指）。 */
    bool m_maxRestorePending; /**< 最大化态标题栏按压待定（单击误还原
                                根修 2026-10-11）：PRESS 已抓取鼠标但
                                未还原，MOVE 越阈才「还原并跟随拖动」，
                                阈内松开=纯单击不还原；双击切换还原由
                                DBL_CLICK 臂承担。 */
    XPoint m_maxPressGlobal; /**< 待定按压锚（全局坐标；越阈判定基准，
                                口径同 m_resizeAnchor）。 */
    XPoint m_maxPressLocal;  /**< 待定按压点（最大化窗口本地坐标；还原
                                时抓取点比例映射的分子——还原后窗口变
                                小，须按按下时在最大化标题栏的相对位置
                                落位，见越阈还原处注）。 */
    bool m_resizing;       /**< 边缘改尺寸进行中。 */
    bool m_shaded;         /**< 最小化=卷起态（窗口只剩标题条）。 */
    bool m_fullBarSuppressed; /**< 全屏条带抑制已应用账（窗口状态机通知链
                                    的幂等账本）：FullScreen 进入时置位
                                    （条隐藏+保留边距归零已落地），退出时
                                    清位（条回归+边距恢复）。重复通知
                                    （请求路径与 WM 回写路径各来一次）
                                    经同值短路，显隐/重排只应用一次。 */
    XRect m_preShadeGeometry; /**< 卷起前的完整几何（展开恢复）。 */
    int m_resizeMask;      /**< 改尺寸方向位掩码（XWD_RZ_* 组合）。 */
    XPoint m_resizeAnchor; /**< 按下点（全局坐标；改尺寸增量=距按下点
                                总位移）。 */
    XRect m_resizeGeometry;/**< 按下时窗口几何（改尺寸基准）。 */
    int64_t m_lastGestureStepMs; /**< 交互限帧节流戳（XDateTime 单调毫秒；
                                0=本手势首步恒放行）。拖拽移动与改尺寸
                                互斥，两路限帧闸（XGUI_PRESENT_MAX_FPS /
                                XGUI_RESIZE_REPAINT_MAX_FPS）共用本戳：
                                置手势时清零防跨手势首帧被旧戳误跳；
                                ensureState 的 XMemset 已含零初始化。 */
    int m_edgeCursor;      /**< 装饰侧边缘光标当前形状键（XCursorShape+1；
                                0=未接管，与 Arrow(0) 区分；ensureState 的
                                XMemset 清零即未接管）。 */
    XImage m_dragSnap;     /**< 拖动快照图像（窗口本地全幅；拖动开始时自
                                后备缓冲已合成内容整幅拷入，每步整块 blit
                                进 fb 可见面，拖动结束立即释放。快照模式
                                未启用时保持未初始化空壳）。 */
    bool m_dragSnapActive; /**< 拖动快照 blit 模式进行中（快照已取且平台
                                原语可用；false=本手势走既有 flush 路径）。 */
} XWindowDecorationState;

/** @brief 装饰状态注册表（懒扩容；容量以 2 的幂增长）。 */
static XWindowDecorationState* g_xwdStates = NULL;
static int g_xwdCount = 0;
static int g_xwdCapacity = 0;

/** @brief 进程内快照 blit 拖动步累计（诊断/离屏测试自证快照路径真实
 *  生效用；恒单调，成功直写一步加一，降级步不计）。定义前移至文件头：
 *  XWindowDecoration_dragSnapshotStepCount 访问器位于手势态查询区。 */
static int g_xwdDragSnapStepCount = 0;

static void xwd_windowStateChangedSlot(XObject* receiver, XVarList* args);

/* ==================== 内部辅助：注册表 ==================== */

/** @brief 按顶层控件查状态；无登记返回 NULL。 */
static XWindowDecorationState* xwd_stateFor(const XWidget* top)
{
    int i;
    for (i = 0; i < g_xwdCount; ++i) {
        if (g_xwdStates[i].m_top == top) return &g_xwdStates[i];
    }
    return NULL;
}

/** @brief 按桥接窗口反查顶层控件；无登记返回 NULL。 */
static XWidget* xwd_topForWindow(const XWindow* win)
{
    int i;
    if (!win) return NULL;
    for (i = 0; i < g_xwdCount; ++i) {
        if (g_xwdStates[i].m_window == win) return g_xwdStates[i].m_top;
    }
    return NULL;
}

/** @brief 查状态，缺失时登记新项；分配失败返回 NULL。 */
static XWindowDecorationState* xwd_ensureState(XWidget* top)
{
    XWindowDecorationState* st = xwd_stateFor(top);
    if (st) {
        st->m_window = top->m_windowHandle; /* 桥接窗口可能重建。 */
        return st;
    }
    if (g_xwdCount >= g_xwdCapacity) {
        int cap = g_xwdCapacity > 0 ? g_xwdCapacity * 2 : 8;
        XWindowDecorationState* grown = (XWindowDecorationState*)
            XMemory_realloc(g_xwdStates, (size_t)cap * sizeof(*grown),
                            XCLASS_DEFAULT_MEMORY_TYPE);
        if (!grown) return NULL;
        g_xwdStates = grown;
        g_xwdCapacity = cap;
    }
    st = &g_xwdStates[g_xwdCount++];
    XMemset(st, 0, sizeof(*st));
    st->m_top = top;
    st->m_window = top->m_windowHandle;
    st->m_stateLinkWindow = NULL;
    /* 【状态通知链接线 2026-10-23】装饰层消费窗口状态机：桥接窗口的
     * windowStateChanged 信号直连本模块槽（receiver=顶层控件，连接
     * 随任一端析构自动摘除）。此前状态变化到装饰层无任何通知链——
     * showFullScreen 后条带显隐/保留边距决策点（stripHeight/
     * marginsFor/ensureBar）读不到新状态，CSD 标题栏全屏不隐藏（真机
     * 实测缺口）。接线后两条路径同源达装饰层：软件路径（fbdev 无原生
     * 窗，XWindow_setWindowStates 尾部发射）与原生路径（X11 有 WM，
     * WM 回写 _NET_WM_STATE 经 PropertyNotify→XWindow_reportWindow
     * StateChanged 发射；无 WM 平台态不回写，由控件侧请求路径
     * XWidget_setWindowState 的直呼通知补齐，见该函数）。槽内幂等
     * （m_fullBarSuppressed 账），两路并发通知只应用一次。 */
    if (st->m_window) {
        XObject_connect((XObject*)st->m_window,
                          XSignal(XWindow_windowStateChanged_signal),
                          (XObject*)top, xwd_windowStateChangedSlot,
                          XConnectionType_Direct);
        /* 记下被连接的窗口：注册项摘除时据此显式断开（连接随任一端
         * 析构自动摘除只覆盖"控件先亡"，窗口先亡而控件仍在时连接项
         * 仍挂在已亡窗口的连接表上）。 */
        st->m_stateLinkWindow = st->m_window;
    }
    return st;
}

/* ==================== 手势态查询 ==================== */

bool XWindowDecoration_gestureActive(void)
{
    int i;
    for (i = 0; i < g_xwdCount; ++i) {
        if (g_xwdStates[i].m_dragging || g_xwdStates[i].m_resizing)
            return true;
    }
    return false;
}
/** @brief      查询顶层窗口是否处于最小化卷起态（Shade：只剩标题条）。
 *  @details    [2026-10-06] 供宿主悬浮件（如性能悬浮窗）在卷起时随内容
 *              隐藏——卷起后窗口只剩条高，右下角重锚被钳到 y=0 的悬浮件
 *              会盖住标题条（真机用户实测）。未装饰/无状态/桌面原生窗
 *              (iconify 语义, 不做卷起)一律返回 false。
 * @param      top 顶层控件；可为 NULL。
 * @return     卷起态返回 true。
 */
bool XWindowDecoration_isShaded(const XWidget* top)
{
    const XWindowDecorationState* st = xwd_stateFor(top);
    return st ? st->m_shaded : false;
}

int XWindowDecoration_dragSnapshotStepCount(void)
{
    return g_xwdDragSnapStepCount;
}

/* ==================== 内部辅助：判定与度量 ==================== */

/** @brief 宿主顶层是否处于全屏态（FullScreen 窗口状态）。
 *  @details 【全屏条带抑制 2026-10-23】装饰条带显隐/几何/命中的状态
 *  单一事实源：窗口状态机（XWindow_setWindowStates 软件路径与
 *  XWindow_reportWindowStateChanged 平台回写路径）落账的桥接窗口生效
 *  状态。句柄缺席（建窗前布局预测期）回退控件侧状态副本——两份账在
 *  XWidget_setWindowState 先写控件侧再同步桥接窗的时序下恒一致。
 *  showFullScreen → 标题栏隐藏+内容铺满整个窗口（CSD 与系统条同
 *  API 同行为）；showNormal/showMaximized 按 Qt 语义恢复。
 *  @param      top 顶层控件；可为 NULL。
 *  @return     FullScreen 态返回 true。
 */
static bool xwd_hostFullScreen(const XWidget* top)
{
    XWindow* win;
    if (!top || !top->m_isWindow) return false;
    /* 【双源合并判定 2026-10-25 真机根修】原先「有窗口句柄就只读窗口侧
     * 状态」是错的：XWidget_setWindowState 先落控件状态位、再
     * XWindow_setWindowStates 同步，而全屏请求常在首帧建窗/建条阶段发生
     * （fbdev 无 WM 尤其如此），此刻窗口侧 m_windowStates 可能尚未写入
     * FullScreen——判定返回 false，xwd_stripHeight 落到默认条高 28，保留
     * 边距不归零，全屏内容顶被永久留白一条（真机实证：品牌条从 y=28 起、
     * 上方整幅 28px 灰带；桌面因建条时序更早未暴露）。
     * 改为两源取或：任一侧报告全屏即视为全屏——控件侧是请求方权威、窗口
     * 侧是 WM 回写权威，二者语义等价，不会互相误判（非全屏态两侧都为 0）。 */
    if (top->m_windowState & (XWindowStates)XWindowState_FullScreen)
        return true;
    win = top->m_windowHandle;
    if (win)
        return XWindow_windowState(win) == XWindowState_FullScreen;
    return false;
}

/** @brief 条带高度：标题条控件实际高度优先（自定义条可高/矮于默认），
 *  无条或条未定尺寸时回退 XTitleBar_defaultHeight（原 xwd_titleBarHeight
 *  的样式 PM 度量与最小钳制一并迁入该控件）。
 *  全屏态（xwd_hostFullScreen）恒返回 0：条带让位整个窗口——保留边距
 *  （marginsFor）归零使内容区铺满、输入拦截（handlePointer 的条带域）
 *  整体失效、条带重绘（repaintStrip）空转，四个消费点同源此判定，
 *  不存在「条已隐而边距仍占位」的中间态。 */
static int xwd_stripHeight(const XWindowDecorationState* st)
{
    int h;
    /* 【全屏判定前移 2026-10-25 真机根修】此前该判定嵌在 `st->m_bar`
     * 存在性判断内：条尚未承载（m_bar==NULL，典型=showFullScreen 发生在
     * 首帧建条之前）时直接落到下方 XTitleBar_defaultHeight()，返回 28px
     * 默认条高——全屏态保留边距不归零，内容区顶被永久留白一条（昆仑通态
     * A33 实测：品牌条从 y=28 起，上方 28px 灰带）。桌面 X11 因建条时序
     * 更早未暴露。现改为先判全屏：全屏恒零条带，与条是否已建无关；四消费
     * 点（marginsFor/handlePointer/repaintStrip/ensureBar）同源本函数，
     * 保持「条已隐 ⇒ 边距必归零」的无中间态不变量。 */
    if (st && xwd_hostFullScreen(st->m_top)) return 0; /* 全屏：条带让位。 */
    if (st && st->m_bar) {
        h = XWidget_height(st->m_bar);
        if (h > 0) return h;
    }
    return XTitleBar_defaultHeight();
}

/** @brief 把标题条控件钉到宿主条区几何 (0,0,宿主宽,条高)。
 *  宽度随宿主 resize 重钉的挂点核实（resize 派发链）：本框架的 RESIZE
 *  事件只派发给顶层控件自身——控件侧 XWidget_setGeometry →
 *  XWidget_recomputeGeometry（XWidget.c sendEvent(RESIZE)）、平台侧
 *  XWidgetWindow_event → XWidget_applyWindowGeometry（同样 sendEvent
 *  到顶层），两路同经 VXWidget_event 的 RESIZE 唯一漏斗，主挂点=漏斗
 *  尾的 XWindowDecoration_syncBarGeometry（槽派发后调用），任何来源
 *  （WM 拖边框/xdotool/程序化/装饰自身）同帧重钉；装饰驱动的几何变化
 *  （拖拽/改尺寸/最大化切换/卷起）在 setGeometry 之后仍立即自重钉——
 *  漏斗重钉先于此发生，同值幂等，保底不依赖外部挂点（昆仑通态定版
 *  主路径同帧正确）；handlePointer 每次事件先经 xwd_ensureBar 兜底
 *  重钉（同值幂等，无变化零开销）。
 *  高度口径：默认条恒 defaultHeight（新建子控件继承宿主几何，非 0
 *  高度不可信，见函数内注）；自定义条取其显式定高，未定（0）回退
 *  XTitleBar_defaultHeight。 */
static void xwd_pinBarGeometry(XWindowDecorationState* st)
{
    XWidget* top = st->m_top;
    XWidget* bar = st->m_bar;
    int w;
    int h;
    if (!top || !bar) return;
    w = XWidget_width(top);
    /* 【高度口径收口 2026-10-23】默认条恒钉 defaultHeight：本框架新建
     * 子控件继承宿主当前几何（实测首钉 h_cur=480/700=宿主创建期高度，
     * X11 无 WM 时序），旧「高度非 0 即用户定高」判据把继承值钉成条
     * 高——保留边距（marginsFor→stripHeight）/命中域（handlePointer
     * barH）全被放大，且随建条时序漂移（fbdev 建条早于宿主定尺寸时
     * h_cur=0 恰好回退默认，桌面时序则中招）。默认条高度没有合法的
     * 第二来源，恒取 defaultHeight；自定义条保留显式定高（用户语义），
     * 未定（0）回退默认。 */
    if (bar == st->m_defaultBar || XWidget_height(bar) <= 0)
        h = XTitleBar_defaultHeight();
    else
        h = XWidget_height(bar);
    XWidget_setGeometry(bar, 0, 0, w, h);
}

/** @brief 确保被装饰顶层挂有生效标题条控件（syncWindow 与 handlePointer
 *  的 ensureState 后调用）。
 *  承载优先级：用户经 XWidget_setTitleBarWidget 挂到顶层的自定义条
 *  （借用槽，摆位归本模块）优先；否则用/建本模块的默认 XTitleBar 实例
 *  （父=顶层，本状态只存借用指针）。槽位不限定类型：非 XTitleBar 派生
 *  的自定义条照常接管摆位与纯子控件放行，但类型化操作（命中/状态注
 *  入/选项组装）经 xwd_typedBar（XTitleBar_isBar 动态校验）降级为空白
 *  条口径，杜绝未知布局控件按 XTitleBar 强转的越界读写。装饰保持激活
 *  期间，自定义条生效时隐藏默认条防双条叠画、摘除自定义条后恢复默认
 *  条显形（两者都不销毁，避免活跃期内反复建条）；默认条的销毁只发生
 *  在装饰失活与宿主注销两个时点，一律经 XObject_deleteLater 异步释放
 *  （见 syncWindow 与 xwd_dropDefaultBar），本函数在此前指针均已清空，
 *  重激活即重建新条。 */
static void xwd_ensureBar(XWindowDecorationState* st)
{
    XWidget* custom = NULL;
    if (!st || !st->m_top || !XWindowDecoration_activeFor(st->m_top)) return;
#if XGUI_CUSTOM_TITLEBAR_ON
    custom = XWidget_titleBarWidget(st->m_top);
#endif
    if (custom) {
        /* 自定义条接管：默认条让位隐藏（未创建过则无副作用）。 */
        if (st->m_defaultBar)
            XWidget_setVisible(st->m_defaultBar, false);
        st->m_bar = custom;
    } else {
        if (!st->m_defaultBar) {
            /* flags 传 0：标题栏恒为子控件，不得作为顶层窗口。 */
            st->m_defaultBar =
                (XWidget*)XTitleBar_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                              st->m_top, 0);
            /* 全屏承载期新建的默认条不同步显形（全屏条带抑制生效中，
             * 显形即叠画内容区）；退出全屏由 notifyWindowState 统一
             * 恢复显形。 */
            if (st->m_defaultBar && !xwd_hostFullScreen(st->m_top))
                XWidget_show(st->m_defaultBar);
        } else if (!xwd_hostFullScreen(st->m_top) &&
                   XWidget_testAttribute(st->m_defaultBar,
                                         XWidgetAttribute_WState_Hidden)) {
            /* 自定义条摘除后恢复默认条显形。全屏抑制期跳过：全屏中
             * handlePointer 兜底重钉会反复经过本函数，无此守卫会把
             * notifyWindowState 隐藏的默认条逐事件重新点亮（条带复
             * 活叠画全屏内容）。 */
            XWidget_setVisible(st->m_defaultBar, true);
        }
        st->m_bar = st->m_defaultBar;
    }
    /* 【账实同步 2026-10-23】承载完成后按宿主当前状态对齐生效条的显隐
     * 与抑制账：建条期宿主已是全屏（如 restoreGeometry 携 FullScreen
     * 态先于建窗、自定义条在全屏中挂载）时，条以隐藏态出生且账本置位
     * ——否则后续「退出全屏」通知因账同（false==false）短路，条永不
     * 再现。
     * 【同值早退在调用点 2026-11-22】上一版注释写「setVisible 同值短
     * 路」与框架事实相反：XWidget_setVisible **刻意不做**同值早退
     * （XWidget.c:8888-8893，显隐承载布局激活与脏区补画，同值重复调用
     * 仍需重跑），每次都会全子树遍历（setExplicitVisibleRecursive）并
     * 激活条自身与可见父链布局。本函数在 XWindowDecoration_handlePointer
     * 开头兜底，拖动/改尺寸期每个指针事件都跑；故按显式隐藏位先比再
     * 调——XWidget_isHidden 只读 WState_Hidden（与「从未显式 show」解
     * 耦，XWidget.c:8843），同值跳过，异值照旧下发，可见行为与无条件
     * 调用完全一致。 */
    st->m_fullBarSuppressed = xwd_hostFullScreen(st->m_top);
    {
        bool want = !st->m_fullBarSuppressed;
        if (st->m_bar && (!XWidget_isHidden(st->m_bar)) != want)
            XWidget_setVisible(st->m_bar, want);
    }
    xwd_pinBarGeometry(st);
}

/** @brief 装饰失活/宿主注销时释放本模块创建的默认条（自定义条为借用，
 *  调用方只清指针，不经此处）。
 *  释放约定：XObject 派生控件一律 XObject_deleteLater 异步释放（禁止
 *  同步 XClassDelete 直调——条控件可能仍被事件派发/绘制队列
 *  引用，同步删会造成悬垂回调）。先隐藏防异步窗口期残像，再置异步删；
 *  XObject 析构会自行从父 children 摘链并撤销未派发的挂起事件
 *  （XObject.c VXObject_deinit），宿主先于延迟删被销毁亦无双重释放。
 *  生命周期随装饰：本状态指针立即清空，重激活由 xwd_ensureBar 重建。 */
static void xwd_dropDefaultBar(XWindowDecorationState* st)
{
    if (!st || !st->m_defaultBar) return;
    XWidget_setVisible(st->m_defaultBar, false);
    XObject_deleteLater((XObject*)st->m_defaultBar);
    st->m_defaultBar = NULL;
}

/** @brief fbdev 单屏面板矩形（无窗口管理器环境）；桌面环境恒返回 false。
 *
 *  2026-10-10：拖动边界钳制改为对齐 Windows 原生行为——原生窗口可拖到
 *  屏幕外任意位置（只剩一条边也能拖），不设边界。此前这里对桌面环境也
 *  返回单屏矩形钳制，窗口跨不过屏边界；改成跨屏并集后能跨屏了，但仍
 *  限制在并集内，与原生仍有差异。故桌面路径（XSCREEN_ON）直接返回
 *  false 不再钳制，位置完全由鼠标驱动。
 *  仅 fbdev 保留钳制：单块物理帧缓冲没有「屏幕之外」的概念，窗口被拖出
 *  就是真的看不见也够不着，必须拦。 */
static bool xwd_panelRect(const XWindowDecorationState* st, XRect* out)
{
#if XGUI_ON && XPLATFORM_FBDEV_ON
    const XPlatformDisplayDriverOps* ops = XPlatformDisplayDriver_active();
    XPlatformDisplayInfo info;
    if (ops && ops->probe && ops->probe(&info) &&
        info.m_width > 0 && info.m_height > 0) {
        XRect_init(out, 0, 0, info.m_width, info.m_height);
        return true;
    }
#endif /* XGUI_ON && XPLATFORM_FBDEV_ON */
    (void)st;
    (void)out;
    return false;
}

/** @brief 取当前生效条控件的 XTitleBar 类型化指针（动态类型守卫）。
 *  自定义条经 XWidget_setTitleBarWidget 的控件级通用槽挂载，槽位不限
 *  定类型（XDockWidget 等消费方接受任意控件）；仅装饰路径的类型化操作
 *  （命中测试虚槽 EXTitleBar_HitTest、活动子控件注入、CC_TitleBar 选
 *  项组装访问本类布局）要求条派生自 XTitleBar——否则虚槽越界读/结构
 *  体字段越界写（评审返修：挂载未校验的强转即崩溃根因）。非派生条在
 *  此降级：钉位摆位、树内自绘与子控件放行照常（纯 XWidget 级操作），
 *  类型化操作返回 NULL 短路（条内空白=无装饰按钮，等同空白拖拽面）。
 *  @param st 装饰状态借用指针；可为 NULL。
 *  @return 条控件确为 XTitleBar 或其派生时返回类型化借用指针；否则
 *          NULL（st/条为空或 XTitleBar_isBar 校验不过）。 */
static XTitleBar* xwd_typedBar(const XWindowDecorationState* st)
{
    if (!st || !st->m_bar) return NULL;
    if (!XTitleBar_isBar(st->m_bar)) return NULL;
    return (XTitleBar*)st->m_bar;
}

/** @brief 标题栏命中测试：转派条控件虚槽 XTitleBar_hitTest_base（样式
 *  hitTestComplexControl 的默认实现随绘制一并迁入条控件；条内空白=
 *  SC_TitleBarLabel/None，按钮返回对应子控件位）。坐标沿用顶层本地系
 *  ——条控件钉位在 (0,0)，两系数值相同（hitTest_base 契约即按条控件
 *  局部坐标取点）。经 xwd_typedBar 校验：非 XTitleBar 派生条恒返回 0
 *  （不得对未知虚表按 EXTitleBar_HitTest 槽位裸分派）。 */
static int xwd_hitTest(XWindowDecorationState* st, const XPoint* pos)
{
    XTitleBar* bar = xwd_typedBar(st);
    if (!bar) return 0;
    return XTitleBar_hitTest_base(bar, pos);
}

/** @brief 判断按钮子控件位（SysMenu/Min/Max/Normal/Close）。 */
static bool xwd_isButtonSc(int sc)
{
    return sc == XStyleSC_TitleBarSysMenu ||
           sc == XStyleSC_TitleBarMinButton ||
           sc == XStyleSC_TitleBarMaxButton ||
           sc == XStyleSC_TitleBarNormalButton ||
           sc == XStyleSC_TitleBarCloseButton;
}

/** @brief 判断命中控件是否为生效标题条的子控件（输入三分流的放行对象：
 *  树派发给用户按钮）。条控件自身与其祖先不算（空白区归装饰接管）。 */
static bool xwd_isBarChild(const XWindowDecorationState* st, XWidget* hit)
{
    XWidget* w;
    if (!st || !st->m_bar || !hit) return false;
    for (w = XWidget_parentWidget(hit); w; w = XWidget_parentWidget(w)) {
        if (w == st->m_bar) return true;
        if (w == st->m_top) break;
    }
    return false;
}

/** @brief 命中窗口边缘改尺寸带，返回方向位掩码（0=非边缘）。
 *  最大化/全屏禁用；W/E/S 宽带、顶边窄带（N 向只认条行内窄带）。 */
static int xwd_resizeZoneAt(XWidget* top, const XPoint* pos, int barH)
{
    int w;
    int h;
    int zone = 0;
    XWindow* win = top->m_windowHandle;
    if (!win) return 0;
    {
        XWindowState s = XWindow_windowState(win);
        if (s == XWindowState_Maximized || s == XWindowState_FullScreen)
            return 0;
    }
    /* 桌面（WM 管理、鼠标精度）8px 窄带：24px 触屏带宽侵入内容区会
     * 与状态栏/容器重叠形成改尺寸死区；fbdev 保持 24px 触屏口径。 */
    int band = XWD_RESIZE_ZONE;
    if (XWindow_isNativeWindowAttached(win))
        band = 8;
    w = XWidget_width(top);
    h = XWidget_height(top);
    if (pos->x < band) zone |= XWD_RZ_W;
    else if (pos->x >= w - band) zone |= XWD_RZ_E;
    if (pos->y >= barH) {
        if (pos->y >= h - band) zone |= XWD_RZ_S;
    } else {
        if (pos->y < XWD_RESIZE_ZONE_N) zone |= XWD_RZ_N;
    }
    return zone;
}

/** @brief 改尺寸方向位掩码 → 标准光标形状（同 Qt 约定：
 *  BDiag="/"=NE/SW 角、FDiag="\"=NW/SE 角，与 posix 字形映射一致）。 */
static XCursorShape xwd_resizeCursorShape(int zone)
{
    if ((zone & XWD_RZ_W) && (zone & XWD_RZ_N)) return XCursor_SizeFDiag;
    if ((zone & XWD_RZ_E) && (zone & XWD_RZ_S)) return XCursor_SizeFDiag;
    if ((zone & XWD_RZ_E) && (zone & XWD_RZ_N)) return XCursor_SizeBDiag;
    if ((zone & XWD_RZ_W) && (zone & XWD_RZ_S)) return XCursor_SizeBDiag;
    if (zone & (XWD_RZ_N | XWD_RZ_S)) return XCursor_SizeVer;
    return XCursor_SizeHor;
}

/** @brief 悬停边缘改尺寸光标反馈（仅原生窗；fbdev 无系统光标）。
 *  命中边缘带切换对应尺寸光标，离带还原 Arrow；形状键去重，同形状
 *  零开销。手势中不调用（保持手势起始形状，对标原生 WM）。
 *  [子件光标解析 2026-10-18] 离带（zone==0）不再无条件 Arrow：单窗架
 *  构下控件级光标（分割器把手 SizeVer/SizeHor 等经 XWidget_setCursor
 *  存部件层）会被悬停移动的 Arrow 重定义覆盖（目验①：把手上方恒
 *  left_ptr）——最深命中件沿父链找首个声明 SetCursor 的部件，用其光
 *  标形状；无声明回落 Arrow。 */
static void xwd_updateEdgeCursor(XWindowDecorationState* st, int zone,
                                 const XPoint* pos)
{
    XCursor cursor;
    XCursorShape shape;
    int key;
    if (!st || !st->m_top || !st->m_window) return;
    if (!XWindow_isNativeWindowAttached(st->m_window)) return;
    if (zone) {
        shape = xwd_resizeCursorShape(zone);
    } else {
        shape = XCursor_Arrow;
        if (pos) {
            XWidget* w = XWidget_childAt(st->m_top, pos);
            while (w && w != (XWidget*)st->m_top) {
                if (XWidget_testAttribute(w, XWidgetAttribute_SetCursor)) {
                    XCursor c = XWidget_cursor(w);
                    shape = XCursor_shape(&c);
                    break;
                }
                w = XWidget_parentWidget(w);
            }
        }
    }
    key = (int)shape + 1;
    if (st->m_edgeCursor == key) return;
    st->m_edgeCursor = key;
    XCursor_init(&cursor);
    XCursor_setShape(&cursor, shape);
    XWidget_setCursor(st->m_top, &cursor);
    XClassDeinit(&cursor);
}

/* ==================== 内部辅助：重绘与几何 ==================== */

/** @brief 重绘标题条条带（轻量脏区）。
 *  绘制状态单一事实源归条控件：重绘前先把装饰状态机的 armed/hot 子控
 *  件位经 XTitleBar_setActiveSubControls 注入（条控件 paintEvent 按
 *  注入值选形），再刷条带脏区。 */
static void xwd_repaintStrip(XWidget* top)
{
    XRegion region;
    XRect strip;
    XWindowDecorationState* st = xwd_stateFor(top);
    XTitleBar* bar;
    int barH = xwd_stripHeight(st);
    if (!top || barH <= 0) return;
    if (st) {
        /* 活动子控件位注入仅对 XTitleBar 派生条执行（xwd_typedBar 守
         * 卫：向未知布局控件按 XTitleBar 偏移写 m_activeSubControls 会
         * 越界写坏宿主控件字段）。 */
        bar = xwd_typedBar(st);
        if (bar)
            XTitleBar_setActiveSubControls(bar,
                                           st->m_armed ? st->m_armed
                                                       : st->m_hot);
    }
    XRect_init(&strip, 0, 0, XWidget_width(top), barH);
    XRegion_init(&region);
    XRegion_addRect(&region, &strip);
    XWidget_repaintRegion(top, &region);
    XRegion_deinit(&region);
}

/** @brief 计算几何从 oldG 变到 newG 后暴露的差带（最多 4 条），返回条数。 */
static int xwd_exposeStrips(const XRect* oldG, const XRect* newG,
                            XRect out[4])
{
    int n = 0;
    if (!oldG || !newG || !out) return 0;
    if (newG->x > oldG->x)
        XRect_init(&out[n++], oldG->x, oldG->y, newG->x - oldG->x,
                   oldG->height);
    if (newG->x + newG->width < oldG->x + oldG->width)
        XRect_init(&out[n++], newG->x + newG->width, oldG->y,
                   oldG->x + oldG->width - (newG->x + newG->width),
                   oldG->height);
    if (newG->y > oldG->y)
        XRect_init(&out[n++], oldG->x, oldG->y, oldG->width,
                   newG->y - oldG->y);
    if (newG->y + newG->height < oldG->y + oldG->height)
        XRect_init(&out[n++], newG->x, newG->y + newG->height, newG->width,
                   oldG->y + oldG->height - (newG->y + newG->height));
    return n;
}

/** @brief fbdev 直写面板判定：显示驱动已注册且探测成功（框架即合成器
 *  的无 WM 环境）。桌面（无驱动注册）为 false——条带恢复整体不启用，
 *  行为与旧实现逐位一致（fill 在桌面本就 no-op，WM 自管重铺）。 */
static bool xwd_fbdevPanelDirect(void)
{
    XRect panel;
    return xwd_panelRect(NULL, &panel);
}

/** @brief 把 work[0..wn) 逐矩形扣除 cut（上下左右四条带切分，与
 *  xwd_clearOutsideWindow 同款切分语义），结果回写 work 并返回新条数。
 *  容量不足返回 -1（调用方降级，work 内容不再可信）；cap 上限 12。 */
static int xwd_rectListSubtract(XRect* work, int wn, int cap,
                                const XRect* cut)
{
    XRect next[12];
    int nn = 0;
    int i;
    int cutR = cut->x + cut->width;
    int cutB = cut->y + cut->height;
    for (i = 0; i < wn; ++i)
    {
        const XRect* r = &work[i];
        int rR = r->x + r->width;
        int rB = r->y + r->height;
        int ix0 = r->x > cut->x ? r->x : cut->x;
        int iy0 = r->y > cut->y ? r->y : cut->y;
        int ix1 = cutR < rR ? cutR : rR;
        int iy1 = cutB < rB ? cutB : rB;
        if (ix1 <= ix0 || iy1 <= iy0)
        {
            /* 不相交：整段保留。 */
            if (nn >= cap) return -1;
            next[nn++] = *r;
            continue;
        }
        /* 相交：保留上下左右四条带（均不含扣除矩形）。 */
        if (iy0 > r->y)
        {
            if (nn >= cap) return -1;
            XRect_init(&next[nn], r->x, r->y, r->width, iy0 - r->y);
            ++nn;
        }
        if (iy1 < rB)
        {
            if (nn >= cap) return -1;
            XRect_init(&next[nn], r->x, iy1, r->width, rB - iy1);
            ++nn;
        }
        if (ix0 > r->x)
        {
            if (nn >= cap) return -1;
            XRect_init(&next[nn], r->x, iy0, ix0 - r->x, iy1 - iy0);
            ++nn;
        }
        if (ix1 < rR)
        {
            if (nn >= cap) return -1;
            XRect_init(&next[nn], ix1, iy0, rR - ix1, iy1 - iy0);
            ++nn;
        }
    }
    XMemcpy(work, next, (size_t)nn * sizeof(XRect));
    return nn;
}

/** @brief 窗口逻辑几何 → 屏上占位 footprint（面板设备域，B 域正映射）。
 *  @details 【B 域条带基 2026-10-22】与 present 直写原点迁移
 *           （xpbs_topLevelDeviceRect）同域收口：fbdev 面板在位时按整
 *           窗逻辑几何对**桌面逻辑域**（90/270 换轴后的面板宽高）做
 *           rotationMapRect 正映射——非原点窗（对话框）的面板占位不再
 *           是「原点不变仅对调宽高」的旧口径（A 域），90° 逻辑
 *           (100,200 400x300) 正确映射 (524,100 300x400)。rot=0 恒等
 *           返回（与旧值逐字段一致，rot=0 行为不变的硬保障）；无面板
 *           （桌面 WM）时维持旧 A 域口径（原点不变仅对调宽高）——该
 *           环境条带消费方 fill 本就 no-op，X11 行为逐位不变。消费方
 *           全部为面板坐标域条带账本（restoreExposeStrips/
 *           clearOutsideWindow），与 restorePanelRects（面板落笔矩形
 *           +B 域锚点逆查）配套。oldG/newG 是几何快照（不一定任何窗
 *           口的现几何），不能走 XWindow_screenFootprint（其 A 域旧口
 *           径另有消费方，不在此翻转），故按传入旋转角逐矩形换算。 */
static XRect xwd_footprintRect(int rot, const XRect* g)
{
    XRect out;
    XRect panel;
    if (!g)
    {
        XRect_init(&out, 0, 0, 0, 0);
        return out;
    }
    out = *g;
    if (rot == 0) return out;
    if (xwd_panelRect(NULL, &panel))
    {
        /* B 域：桌面逻辑域尺寸=面板换轴（90/270）或同源（180），整窗
         * 逻辑几何正映射定面板设备矩形（xpbs_topLevelDeviceRect 同
         * 式）。 */
        int W = XWindow_rotationSwapsAxes(rot) ? panel.height : panel.width;
        int H = XWindow_rotationSwapsAxes(rot) ? panel.width : panel.height;
        int ox = 0;
        int oy = 0;
        int ow = 0;
        int oh = 0;
        XWindow_rotationMapRect(rot, W, H, &g->x, &g->y, &g->width,
                                &g->height, &ox, &oy, &ow, &oh);
        XRect_init(&out, ox, oy, ow, oh);
    }
    else if (XWindow_rotationSwapsAxes(rot))
    {
        /* 无 fbdev 面板（桌面 WM）：旧 A 域口径兜底（原点不变仅对调
         * 宽高），X11 行为逐位不变。 */
        int t = out.width;
        out.width = out.height;
        out.height = t;
    }
    return out;
}

/** @brief 拖拽移动/改尺寸让位条带归位还原（拖动对话框白块根修
 *  2026-10-05）：本窗从 oldG 让出到 newG 的条带按「谁住着还谁」还原
 *  ——条带与其他可见顶层几何的交集自各归属顶层的后备缓冲直搬两缓冲
 *  （Z 序低→高遍历，高层覆写，与 present 遮挡剔除同 Z 约定），裸露
 *  面板余部（真桌面暴露）维持旧实现填桌面底色。
 *  2026-10-21 旋转条带基根修：oldG/newG 先按本窗内容旋转角换算成屏
 *  上占位 footprint，差带/命中交/扣除/余部全程在**面板坐标**域进行——
 *  旋转窗在屏上的占位是 footprint 而非逻辑矩形，旧实现把逻辑几何当面
 *  板矩形，非方形旋转窗错位：footprint 内逻辑矩形之外的条带（如
 *  1024×600 面板转 90° 主窗逻辑 600×1024 时 x∈[600,1024) 带）既不
 *  blit 也无 expose 兜底，被 fillPanelRects 洗成桌面色且松手无自愈。
 *  归属还原按归属窗自身旋转角分流：rot=0 走 blitPanelRects 原行拷贝
 *  （逐字节不变）；rot≠0 走 restorePanelRects 目标锚定逆变换（条带已
 *  是面板坐标，逐设备像素反查归属窗逻辑帧）。expose 兜底与被占顶层
 *  注入保持逻辑几何（expose 域=窗口本地逻辑坐标，与旋转无关）。
 *  2026-10-22 B 域条带基收口：footprint 换算迁 xpbs_topLevelDevice
 *  Rect 同式正映射（xwd_footprintRect，面板设备域）——present 直写原
 *  点已迁 B 域，本通道若仍按「原点不换仅对调宽高」的 A 域算条带，90°
 *  拖非原点装饰窗（对话框）时让位带按旧逻辑位擦/还原错带。rot=0 恒
 *  等、无面板桌面兜底旧口径，两环境逐位不变。
 *  @details 旧实现无条件把让位条带填桌面底色：弹层拖动场景条带住着
 *  父窗内容，每步被洗成桌面色（真机白块，松手 clearOutsideWindow 的
 *  扣除+整窗 expose 才擦平）。归属顶层还原不走 present/翻页（blit
 *  PanelRects 与 fill 同款双缓冲直写），单步仍只一次本窗整窗直提、
 *  无翻页等待；也不逐帧注入 expose（EXPOSE 处理恒整窗重合成，60 档
 *  拖拽烧穿 A33 单核）。源未合成（归属顶层无后备图像）退回整窗
 *  expose 兜底（罕见：可见但从未画过的顶层）；桌面无 fbdev 显示驱动
 *  时整体短路（调用方分流），X11 行为不变。工作集（12 槽）溢出降
 *  级：不填余部、已处理归属保留（绝不洗其他窗），残带留待松手清扫
 *  自愈。
 *  @param    ownerMayHoldMovedPixels 本窗的旧像素是否可能仍留在归属顶层
 *             的后备缓冲里（脱靠前的子控件像素）——true ⇒ 旧位另标脏给
 *             归属顶层（fbdev Expose 等价物，逼其重绘该区）；false ⇒
 *             本窗像素只在本窗后备缓冲里，归属顶层该区本就是当前内容，
 *             标脏纯属多余重绘（拖动路径零重绘/FPS 战役锁），跳过。 */
static void xwd_restoreExposeStrips(const XRect* oldG, const XRect* newG,
                                    XWindow* self,
                                    bool ownerMayHoldMovedPixels)
{
    XRect strips[4];
    XRect hits[12];
    XRect work[12];
    int wn = 0;
    int i;
    int n;
    int rot;
    XRect oldF;
    XRect newF;
    bool truncated = false;
    XVector* tops;
    if (!oldG || !newG || !self) return;
    /* 【旋转条带基 2026-10-21】面板带=footprint 差带：rot=0/180 时
     * footprint 与几何逐字段一致（恒等退化），90/270 才对调宽高。 */
    rot = XWindow_contentRotationDegrees(self);
    oldF = xwd_footprintRect(rot, oldG);
    newF = xwd_footprintRect(rot, newG);
    n = xwd_exposeStrips(&oldF, &newF, strips);
    for (i = 0; i < n && wn < 12; ++i) work[wn++] = strips[i];
    /* 【子窗口同列 2026-10-31】归属枚举必须含**子窗口**（XWindowType_Window
     * 挂父的独立窗，如 demo「打开主窗口」= 演示主窗的子窗口）：只看无父
     * 顶层看不见它 ⇒ 腾空区找不到归属 ⇒ 被当「裸露面板余部」填桌面底色
     * （真机：让位区一片桌面灰 / 灰白底+半截文字）。对标 X11：子窗口与
     * 顶层窗口同在一个窗口树里按 Z 序合成（子窗口恒在其父之上），fbdev
     * 无合成器、框架自任合成器 ⇒ 枚举口径必须含子窗口（登记序=Z 序）。 */
    tops = XGuiApplication_allWindows();
    if (tops)
    {
        size_t ti;
        int tiI;
        size_t topCount = XVector_size_base(tops);
        size_t selfIndex = topCount; /* 本窗在 Z 序中的位次（下方=更靠上层）。 */
        for (ti = 0; ti < topCount; ++ti) {
            if (*(XWindow**)XVector_at_base(tops, (int64_t)ti) == self) {
                selfIndex = ti;
                break;
            }
        }
        /* 【Z 序归属 2026-10-31】让位区的归属必须取**盖在它上面的最上
         * 层窗口**（本窗之下、覆盖该条带者中 Z 序最高者），而不是登记序
         * 最靠前者：旧实现自下（低 Z）向上遍历并在命中后把该区域从工作集
         * 扣除 ⇒ 最底层窗口独占该区、其上的窗口再无机会覆写 ⇒ 真机让位区
         * 显示的是演示主窗（最底层全屏窗）的页面底色/文字，而非主窗口
         * 自己的内容（用户现场「灰白底+半截文字」＝demo 页面文字被搬进
         * 让位区）。对标 X11：露出区显示的是该处最上层的窗口内容。 */
        for (tiI = (int)selfIndex - 1; tiI >= 0 && !truncated; --tiI)
        {
            ti = (size_t)tiI;
            XWindow* other = *(XWindow**)XVector_at_base(tops, (int64_t)ti);
            XRect og;
            XRect fo;
            int hitCount = 0;
            int wi;
            if (!other || other == self || !XWindow_isVisible(other))
                continue;
            og = XWindow_geometry(other);
            /* 【B 域条带基 2026-10-22】他窗占位按其自身旋转角正映射面板
             * 设备矩形（xwd_footprintRect 内 fbdev 在位走 B 域、rot=0
             * 恒等；无面板桌面维持旧 screenFootprint 口径）——与
             * present/输入命中的 B 域落板同域，A 域旧口径在 90° 下对非
             * 原点他窗取旧逻辑位，条带交集还原/扣除全错带。 */
            fo = xwd_footprintRect(XWindow_contentRotationDegrees(other),
                                   &og);
            /* 收集本顶层与余部条带的交集（面板坐标；旋转态按屏上占位
             * footprint 而非逻辑矩形——90/270 占位宽高对调，逻辑矩形
             * 会漏掉 footprint 内逻辑矩形之外的占位、又虚报逻辑矩形内
             * 不在屏上的部分）。 */
            for (wi = 0; wi < wn && hitCount < 12; ++wi)
            {
                const XRect* r = &work[wi];
                int ix0 = r->x > fo.x ? r->x : fo.x;
                int iy0 = r->y > fo.y ? r->y : fo.y;
                int ix1 = r->x + r->width < fo.x + fo.width
                              ? r->x + r->width : fo.x + fo.width;
                int iy1 = r->y + r->height < fo.y + fo.height
                              ? r->y + r->height : fo.y + fo.height;
                if (ix1 > ix0 && iy1 > iy0)
                {
                    XRect_init(&hits[hitCount], ix0, iy0, ix1 - ix0,
                               iy1 - iy0);
                    ++hitCount;
                }
            }
            if (hitCount > 0)
            {
                /* 归位还原：自归属顶层后备缓冲直搬（rot=0 图像坐标=条
                 * 带-窗全局原点，与 present fbOrigin 同口径；rot≠0 条
                 * 带已是面板坐标，见下方分流）。 */
                /* 桥接窗口→归属顶层控件直查（虚表同一性）：此前经
                 * XApplication_topLevelWidgets 反查，在仅创建
                 * XGuiApplication（XApplication 基层未初始化，g_xapp
                 * 空）的进程恒不命中——让位条带归位每次都退化为整窗
                 * expose 兜底（EXPOSE 处理恒整窗重合成，逐帧拖拽烧穿
                 * A33 单核；真机 demo 与离屏测试 2026-10-06 同链实证，
                 * 对话框/标题栏/键盘拖拽三路同缺陷）。 */
                XWidget* ownerTop = XWidget_find(other);
                /* [fbdev 腾空区还原 2026-10-31] 旧位**标脏给下层顶层**
                 * （对标桌面 X11 语义：窗口移开 → Expose → 下层窗自绘）。
                 * 缓冲层「备份搬运」不能替代它：备份是搬移时刻的快照，
                 * 含被搬走内容的旧像素（真机实证：浮动面板移走后旧位留下
                 * 面板自身的灰白底 + 半截文字 ⇒ 还原成鬼影）。标脏后由
                 * present 用下层窗的后备缓冲重绘该区 ⇒ 旧位显示真实下层
                 * 内容。仅 fbdev 直写面需要（X11 由 X 服务器负责腾空区重绘，
                 * 不重复请求）。
                 * 【窄门 2026-10-31】本步只在「本窗旧像素可能仍留在归属
                 * 顶层后备缓冲里」时才有必要（ownerMayHoldMovedPixels）：
                 * 本窗是独立顶层时（屏幕键盘紧凑悬浮拖移）像素只在本窗
                 * 自己的后备缓冲里，归属顶层该区本就是当前内容、直搬即
                 * 可还原正确，标脏纯属多余重绘——紧凑拖移每步多一次宿
                 * 主 flush（A33 FPS 5.9 战役锁）。 */
                if (ownerMayHoldMovedPixels && xwd_fbdevPanelDirect() &&
                    ownerTop)
                {
                    int hi;
                    XPoint zeroOrg;
                    /* 【域一致性闸 2026-10-31】命中矩形 hits 在**面板
                     * 设备域**（B 域，见 xwd_footprintRect 正映射），而
                     * zeroOrg 是归属顶层的**逻辑**全局原点（mapToGlobal）：
                     * 只有两侧旋转角都为 0 时两域才逐字段相等（footprint
                     * 恒等退化）。rot≠0 时两者相减得到的是**错位**矩形
                     * ⇒ 归属顶层被标脏到无关位置（既修不到让位区，又白
                     * 白重画一块不相干区域）。此时**跳过标脏**，让位区还
                     * 原交给下方 rot≠0 直搬路径（restorePanelRects 目标
                     * 锚定逆变换），不得标错位。 */
                    if (XWindow_contentRotationDegrees(self) == 0 &&
                        XWindow_contentRotationDegrees(other) == 0)
                    {
                        XPoint_init(&zeroOrg, 0, 0);
                        zeroOrg = XWidget_mapToGlobal(ownerTop, &zeroOrg);
                        /* 【挂起遮挡 2026-11-04】腾空条带标脏走 owner 的
                         * update——owner（demo 顶层/宿主）的不透明子控件
                         * 会把条带整块扣掉（collectOpaqueChildren）⇒
                         * PAINT 区域空、无人重画 ⇒ 面板路径像素永留
                         * （真机：回停靠拖动轨迹的左下包络阶梯残迹）。
                         * 挂起期内失效畅通，条带由 owner PAINT 重画。 */
                        XWidget_suspendDirtyOcclusion();
                        for (hi = 0; hi < hitCount; ++hi)
                        {
                            XRect local;
                            local.x = hits[hi].x - zeroOrg.x;
                            local.y = hits[hi].y - zeroOrg.y;
                            local.width = hits[hi].width;
                            local.height = hits[hi].height;
                            if (local.width > 0 && local.height > 0)
                                XWidget_updateRect(ownerTop, &local);
                        }
                        XWidget_resumeDirtyOcclusion();
                    }
                }
                {
                    XBackingStore* bs =
                        ownerTop ? XWidget_backingStore(ownerTop) : NULL;
                    XPlatformBackingStore* pbs =
                        bs ? XBackingStore_handle(bs) : NULL;
                    XImage* img =
                        pbs ? XPlatformBackingStore_paintDevice(pbs) : NULL;
                    if (pbs && img)

                    {
                        if (XWindow_contentRotationDegrees(other) != 0)
                        {
                            /* 旋转态：条带已是面板坐标（B 域
                             * footprint 基差带），目标锚定逆变换落板
                             * （入口内参考原点=归属窗面板设备原点，与
                             * present 同域；2026-10-22 收口）。
                             * blitPanelRects 前向映射契约（矩形=窗口局
                             * 部逻辑坐标，正变换定落笔区）刻意不动——
                             * 键盘整窗直提路矩形=整窗逻辑几何，依赖前
                             * 向变换落到 footprint。 */
                            XPlatformBackingStore_restorePanelRects(
                                pbs, hits, hitCount);
                        }
                        else
                        {
                            XPoint origin;
                            XPoint_init(&origin, og.x, og.y);
                            XPlatformBackingStore_blitPanelRects(pbs, hits,
                                                                 hitCount,
                                                                 &origin);
                        }
                    }
                    else
                    {
                        /* 兜底：源未合成，整窗 expose 让归属顶层自绘
                         * （present 遮挡剔除保证更高层不被覆盖）。 */
                        XRegion expose;
                        XRect local;
                        XRegion_init(&expose);
                        XRect_init(&local, 0, 0, og.width, og.height);
                        XRegion_addRect(&expose, &local);
                        XWindowSystemInterface_handleExposeEvent(other,
                                                                 &expose);
                        XRegion_deinit(&expose);
                    }
                }
            }
            /* 从余部扣除本顶层屏上占位（后续归属与桌面余部不再含它；
             * 旋转态按 footprint 扣除——逻辑矩形会漏扣/虚扣，留幻影
             * 面板余部被洗成桌面色）。 */
            {
                int sub = xwd_rectListSubtract(work, wn, 12, &fo);
                if (sub < 0)
                {
                    truncated = true;
                    break;
                }
                wn = sub;
            }
        }
        XClassDelete(tops);
    }
    /* 裸露面板余部=真桌面暴露：维持旧实现填桌面底色两缓冲（余部已随
     * 条带基 footprint 化为面板坐标：rot=0/180 与逻辑坐标同域、数值
     * 逐字段不变；90/270 落在真实占位之外，不再把 footprint 内逻辑矩
     * 形之外的活内容洗成底色）。截断降级不填色（绝不洗其他窗），已处
     * 理归属的还原已落地，残带留待松手 clearOutsideWindow 清扫自愈。 */
    if (!truncated)
        XPlatformBackingStore_fillPanelRects(work, wn, XWD_DESKTOP_PIXEL);
}

XRect XWindowDecoration_fbdevPanelRect(void)
{
    XRect panel;
    XRect out;
    /* 与装饰内部 xwd_panelRect(NULL,·) 同语义：仅 fbdev 显示驱动在位时
     * 成立（桌面 WM 环境 XScreen 回退需窗口上下文，NULL 恒 false）。
     * [按值返回 2026-11-25] 不在位 ⇒ 零矩形（原 bool false 的等价判定）。 */
    XRect_init(&out, 0, 0, 0, 0);
    if (!xwd_panelRect(NULL, &panel)) return out;
    return panel;
}

void XWindowDecoration_restoreExposeStrips(const XRect* oldG,
                                           const XRect* newG,
                                           XWindow* selfWindow)
{
    /* 让位条带按归属归位还原（装饰拖拽同款机制；消费方=非装饰拖移路径
     * 屏幕键盘紧凑悬浮拖移）。调用契约见头注：先落几何后调用。
     * 旧位标脏默认开启（ownerMayHoldMovedPixels=true）：本窗的旧像素
     * 可能仍留在归属顶层的后备缓冲里（脱靠前的子控件像素）——保守
     * 口径，宁多一次重绘不可留鬼影。 */
    xwd_restoreExposeStrips(oldG, newG, selfWindow, true);
}

void XWindowDecoration_restoreExposeStripsEx(const XRect* oldG,
                                             const XRect* newG,
                                             XWindow* selfWindow,
                                             bool ownerMayHoldMovedPixels)
{
    /* 同上，但旧位标脏由调用方显式声明（见头注）：本窗像素不可能留在
     * 归属顶层后备缓冲里时传 false——归属顶层该区本就是当前内容，直搬
     * 即可还原正确，标脏纯属多余重绘（拖动路径零重绘/FPS 战役锁）。 */
    xwd_restoreExposeStrips(oldG, newG, selfWindow, ownerMayHoldMovedPixels);
}

/** @brief 拖拽/改尺寸结束的兜底清扫：窗口外全部面板区域填桌面底色
 *  两缓冲（逐帧差带只覆盖增量；松手一次清干净=桌面 WM 每次几何变化
 *  整屏重铺）。
 *  2026-10-04 增「扣除其他可见顶层」：本窗之外的面积里还住着父窗/
 *  其他弹层（拖动对话框场景 panel\对话框 含主窗全区），整片直填会把
 *  它们洗成桌面底色（真机拖动对话框全屏白屏实证）。改为逐顶层矩形
 *  扣除：裸露面板余部填底色，被占部分注入 expose 由归属顶层自行
 *  重绘（expose 处理=整窗直提，一次即可）。工作集溢出降级为「不填
 *  色、已见顶层走 expose」，绝不洗别的窗。
 *  2026-10-21 旋转条带基根修：四条让位带与逐顶层扣除全部按屏上占位
 *  footprint 在面板坐标域计算（本窗按自窗旋转角换算、他窗按
 *  XWindow_screenFootprint）——旧实现拿设备面板矩形对逻辑几何做差，
 *  90/270 非方形窗出「footprint 内逻辑矩形外」的幻影带（1024×600 面
 *  板转 90° 主窗逻辑 600×1024 时 x∈[600,1024) 全高带），扣除又用逻
 *  辑矩形挡不住真实占位，把旋转主窗活内容洗成桌面色且松手无自愈。
 *  rot=0/180 时 footprint 与几何逐字段一致，全部算式恒等退化（行为
 *  逐字节不变）。 */
static void xwd_clearOutsideWindow(XWindowDecorationState* st)
{
    XRect panel;
    XRect g;
    XRect fo;
    XRect bands[4];
    XRect work[12];
    int wn = 0;
    int i;
    bool truncated = false;
    XVector* tops;
    if (!xwd_panelRect(st, &panel)) return;
    g = XWidget_geometry(st->m_top);
    /* 【旋转条带基 2026-10-21】本窗让位带=面板矩形 \ 本窗屏上占位
     * footprint（rot=0/180 恒等退化，四条带算式逐字段不变）。 */
    fo = xwd_footprintRect(
        st->m_window ? XWindow_contentRotationDegrees(st->m_window) : 0,
        &g);
    XRect_init(&bands[0], panel.x, panel.y, fo.x - panel.x, panel.height);
    XRect_init(&bands[1], fo.x + fo.width, panel.y,
               panel.x + panel.width - (fo.x + fo.width), panel.height);
    XRect_init(&bands[2], fo.x, panel.y, fo.width, fo.y - panel.y);
    XRect_init(&bands[3], fo.x, fo.y + fo.height, fo.width,
               panel.y + panel.height - (fo.y + fo.height));
    for (i = 0; i < 4; ++i)
    {
        if (bands[i].width > 0 && bands[i].height > 0 && wn < 12)
            work[wn++] = bands[i];
    }
    tops = XGuiApplication_allWindows();
    if (tops)
    {
        size_t ti;
        size_t topCount = XVector_size_base(tops);
        for (ti = 0; ti < topCount && !truncated; ++ti)
        {
            XWindow* other = *(XWindow**)XVector_at_base(tops, (int64_t)ti);
            XRect og;
            XRect fsub;
            int oi;
            bool anyHit = false;
            if (!other || other == st->m_window || !XWindow_isVisible(other))
                continue;
            og = XWindow_geometry(other);
            /* 【B 域条带基 2026-10-22】扣除域同 restoreExposeStrips：按
             * 他窗自身旋转角正映射面板设备矩形（xwd_footprintRect），
             * 与 present 落板/本窗让位带同域。 */
            fsub = xwd_footprintRect(XWindow_contentRotationDegrees(other),
                                     &og);
            /* 扣除：work 各矩形 \ 本顶层屏上占位 footprint（上下左右
             * 四条带切分；expose 注入仍按逻辑几何，见下方 local 域）。 */
            for (oi = 0; oi < wn && !truncated; ++oi)
            {
                XRect next[12];
                int nn = 0;
                const XRect* r = &work[oi];
                int rx1 = r->x + r->width;
                int ry1 = r->y + r->height;
                int ix0 = r->x > fsub.x ? r->x : fsub.x;
                int iy0 = r->y > fsub.y ? r->y : fsub.y;
                int ix1 = rx1 < fsub.x + fsub.width ? rx1
                                                    : fsub.x + fsub.width;
                int iy1 = ry1 < fsub.y + fsub.height ? ry1
                                                     : fsub.y + fsub.height;
                if (ix1 <= ix0 || iy1 <= iy0)
                {
                    /* 不相交：整段保留。 */
                    if (nn < 12) next[nn++] = *r;
                    else truncated = true;
                }
                else
                {
                    anyHit = true;
                    if (iy0 > r->y)
                    {
                        if (nn < 12)
                        {
                            XRect_init(&next[nn], r->x, r->y, r->width,
                                       iy0 - r->y);
                            ++nn;
                        }
                        else truncated = true;
                    }
                    if (iy1 < ry1)
                    {
                        if (nn < 12)
                        {
                            XRect_init(&next[nn], r->x, iy1, r->width,
                                       ry1 - iy1);
                            ++nn;
                        }
                        else truncated = true;
                    }
                    if (ix0 > r->x)
                    {
                        if (nn < 12)
                        {
                            XRect_init(&next[nn], r->x, iy0, ix0 - r->x,
                                       iy1 - iy0);
                            ++nn;
                        }
                        else truncated = true;
                    }
                    if (ix1 < rx1)
                    {
                        if (nn < 12)
                        {
                            XRect_init(&next[nn], ix1, iy0, rx1 - ix1,
                                       iy1 - iy0);
                            ++nn;
                        }
                        else truncated = true;
                    }
                }
                if (!truncated)
                {
                    int ci;
                    for (ci = 0; ci < nn; ++ci) work[ci] = next[ci];
                    wn = nn;
                }
            }
            /* 被本顶层占据的部分交还它自己重绘（expose 处理恒整窗
             * 直提，一次即可；present 遮挡剔除保证更高层不被覆盖）。 */
            if (anyHit && !truncated)
            {
                XRegion expose;
                XRect local;
                XRegion_init(&expose);
                XRect_init(&local, 0, 0, og.width, og.height);
                XRegion_addRect(&expose, &local);
                XWindowSystemInterface_handleExposeEvent(other, &expose);
                XRegion_deinit(&expose);
            }
        }
        XClassDelete(tops);
    }
    /* 截断降级不填色（绝不洗其他窗）：被占顶层已 expose 重绘，裸露
     * 面板余部留待后续帧差带自愈。 */
    if (!truncated)
        XPlatformBackingStore_fillPanelRects(work, wn, XWD_DESKTOP_PIXEL);
}

/* ==================== 拖动快照 blit 模式（Qt4 QWS 同款语义） ==================== */

/** @brief [gesture] 分相探针累计（env XGUI_GESTURE_PROF 门控，关闭恒
 *  零成本：开关静态缓存，结构体只在 begin 时触碰）。 */
typedef struct XwdGestureProf
{
    bool m_active;       /**< 手势探针进行中（begin 置位，report 清零）。 */
    bool m_snapshot;     /**< 本手势启用快照 blit 模式。 */
    int m_steps;         /**< 落地步数（增量非零的 applyMove）。 */
    int m_snapSteps;     /**< 其中快照直写步数（拒绝降级步归 legacy）。 */
    int m_geomMs;        /**< 几何相累计（setGeometry+条重钉）。 */
    int m_stripMs;       /**< 条带相累计（归属还原/桌面填色）。 */
    int m_submitMs;      /**< 提交相累计（快照 blit 或整窗 flush）。 */
    int m_totalMs;       /**< 步耗时累计。 */
    int m_minMs;         /**< 单步最小耗时。 */
    int m_maxMs;         /**< 单步最大耗时。 */
} XwdGestureProf;
static XwdGestureProf g_xwdProf;

/** @brief XGUI_DRAG_SNAPSHOT_BLIT env 门控（每次手势开始现读：A/B 对照
 *  可在拖动间隙 setenv 生效，手势内不翻转）。默认开；值恰为 "0" 时回退
 *  既有 flush 路径。 */
static bool xwd_dragSnapshotEnvOn(void)
{
    const char* env = getenv("XGUI_DRAG_SNAPSHOT_BLIT");
    return !(env && env[0] == '0' && env[1] == '\0');
}

/** @brief XGUI_GESTURE_PROF env 门控（开关静态缓存：运行期不改）。 */
static bool xwd_gestureProfOn(void)
{
    static int on = -1;
    if (on < 0) on = getenv("XGUI_GESTURE_PROF") ? 1 : 0;
    return on != 0;
}

/** @brief 拖拽位移诊断门控（env `XWD_DRAG_TRACE=1`，正式诊断路径）。
 *
 *  2026-11-16 现场报「拖标题栏窗口朝鼠标反方向走」——静态链路
 *  （`dx = g - m_dragLast`、`nx = g.x + dx`、平台 client→frame 常量内缩）
 *  自洽，需要一次现场采样定位是「global 坐标不随窗口移动更新」还是
 *  「dpr/内缩换算反乘」。开启后每条 MOVE 打一行：本次全局采样点、
 *  delta、几何前后、平台应用后的几何。默认关（关时零开销：一次
 *  getenv 静态缓存）。 */
static bool xwd_dragTraceOn(void)
{
    static int on = -1;
    if (on < 0) on = getenv("XWD_DRAG_TRACE") ? 1 : 0;
    return on != 0;
}

/** @brief 手势探针开工（上一次报告残留不续账：整体清零）。 */
static void xwd_gestureProfBegin(bool snapshotMode)
{
    if (!xwd_gestureProfOn()) return;
    XMemset(&g_xwdProf, 0, sizeof(g_xwdProf));
    g_xwdProf.m_active = true;
    g_xwdProf.m_snapshot = snapshotMode;
}

/** @brief 记一步分相（探针关零成本：调用方已在 prof 分支内取好戳）。 */
static void xwd_gestureProfStep(bool prof, bool snapshot, int geomMs,
                                int stripMs, int submitMs, int totalMs)
{
    if (!prof) return;
    ++g_xwdProf.m_steps;
    if (snapshot) ++g_xwdProf.m_snapSteps;
    g_xwdProf.m_geomMs += geomMs;
    g_xwdProf.m_stripMs += stripMs;
    g_xwdProf.m_submitMs += submitMs;
    g_xwdProf.m_totalMs += totalMs;
    if (g_xwdProf.m_steps == 1 || totalMs < g_xwdProf.m_minMs)
        g_xwdProf.m_minMs = totalMs;
    if (totalMs > g_xwdProf.m_maxMs) g_xwdProf.m_maxMs = totalMs;
}

/** @brief 手势探针收工报告（stderr 一行；无落地步不输出）。 */
static void xwd_gestureProfReport(void)
{
    if (!g_xwdProf.m_active) return;
    g_xwdProf.m_active = false;
    if (g_xwdProf.m_steps <= 0) return;
    fprintf(stderr,
            "[xgesture] drag mode=%s steps=%d snap=%d total=%dms "
            "avg=%.1fms min=%dms max=%dms | geom avg=%.2fms "
            "strips avg=%.2fms submit avg=%.2fms\n",
            g_xwdProf.m_snapshot ? "snapshot" : "legacy",
            g_xwdProf.m_steps, g_xwdProf.m_snapSteps,
            g_xwdProf.m_totalMs,
            (double)g_xwdProf.m_totalMs / (double)g_xwdProf.m_steps,
            g_xwdProf.m_minMs, g_xwdProf.m_maxMs,
            (double)g_xwdProf.m_geomMs / (double)g_xwdProf.m_steps,
            (double)g_xwdProf.m_stripMs / (double)g_xwdProf.m_steps,
            (double)g_xwdProf.m_submitMs / (double)g_xwdProf.m_steps);
}

/** @brief 拖动快照预备（PRESS 臂拖拽认领时调用）：满足条件时把窗口
 *  当前像素自后备缓冲已合成内容整幅拷入窗口大小离屏快照。
 *  @details 快照源=后备缓冲 paintDevice 图像而非 fb 本体：DIRECT 路径
 *  上一帧 flush 的提交源即本图像，与 fb 可见像素同源同值；比读 fb 免去
 *  高层弹层像素污染（弹层只改 fb 不改本窗后备缓冲）。启用条件（任一
 *  不满足即整手势回退既有 flush 路径，逐位旧行为）：env
 *  XGUI_DRAG_SNAPSHOT_BLIT 非 "0"（默认开）；fbdev 直写面板（框架即
 *  合成器；桌面 WM 环境零参与）；后备存储/绘制图像在；快照格式与面板
 *  扫描格式协商一致（直写零转换）；快照离屏分配成功（A33 内存紧张，
 *  失败即回退=红线）。PRESS 时条带重绘（requestActivate 触发）已在
 *  repaintRegion 同步语义下落进后备缓冲，快照不会捕到旧条带色。 */
static void xwd_dragSnapshotBegin(XWindowDecorationState* st)
{
    XWidget* top;
    XBackingStore* bs;
    XPlatformBackingStore* pbs;
    XImage* img;
    XImageFormat fmt;
    int w;
    int h;
    int y;
    int srcBpl;
    int dstBpl;
    size_t pixelBytes;
    size_t rowBytes;
    const uint8_t* s;
    uint8_t* d;
    st->m_dragSnapActive = false;
    if (!st || !st->m_window || !st->m_top) return;
    if (!xwd_dragSnapshotEnvOn()) return;
    if (!xwd_fbdevPanelDirect()) return; /* 桌面 WM 环境：整手势旧路径。 */
    top = st->m_top;
    bs = XWidget_backingStore(top);
    pbs = bs ? XBackingStore_handle(bs) : NULL;
    img = pbs ? XPlatformBackingStore_paintDevice(pbs) : NULL;
    if (!img || !img->m_data || XImage_isNull(img)) return;
#if XGUI_ON && XPLATFORM_FBDEV_ON
    {
        /* 显示驱动在位 + 快照格式可直写（与 present 直写同款协商）；
         * 任一不满足整手势回退旧路径。 */
        const XPlatformDisplayDriverOps* ops;
        XPlatformDisplayInfo info;
        XImageFormat panel = XImageFormat_Invalid;
        ops = XPlatformDisplayDriver_active();
        if (!ops || !ops->probe || !ops->probe(&info)) return;
        fmt = XImage_format(img);
        if (!ops->formatNegotiate(fmt, &panel) || panel != fmt) return;
    }
#else
    return; /* 非 fbdev 构建不可达（上方 fbdevPanelDirect 已短路）。 */
#endif
    w = XImage_width(img);
    h = XImage_height(img);
    if (w <= 0 || h <= 0) return;
    /* 快照分配失败=整手势回退旧路径（A33 内存紧张红线）。 */
    if (!XImage_reinit_ex(&st->m_dragSnap, w, h, fmt)) return;
    srcBpl = XImage_bytesPerLine(img);
    dstBpl = XImage_bytesPerLine(&st->m_dragSnap);
    pixelBytes = (size_t)((XImageFormat_bitDepth(fmt) + 7) / 8);
    rowBytes = (size_t)w * pixelBytes;
    s = XImage_constBits(img);
    d = XImage_bits(&st->m_dragSnap);
    if (!s || !d || srcBpl <= 0 || dstBpl <= 0)
    {
        XClassDeinit(&st->m_dragSnap);
        XMemset(&st->m_dragSnap, 0, sizeof(st->m_dragSnap));
        return;
    }
    for (y = 0; y < h; ++y)
        XMemcpy(d + (size_t)y * (size_t)dstBpl, s + (size_t)y * (size_t)srcBpl,
                rowBytes);
    st->m_dragSnapActive = true;
}

/** @brief 拖动结束：快照释放 + 结算（settle）+ 探针报告。
 *  @details settle=true 时经 XWidget_update 挂整窗脏区——下一事件循环
 *  周期 PAINT→paintTree 整窗重绘→flush→present（差带账本把拖动期写入
 *  可见面的行带补进后台缓冲并恢复轮换翻页），即「拖动结束必须真实落
 *  定」红线；纯移动内容零变化，结算帧与快照帧逐像素同值，无闪变。
 *  settle=false 用于残手势清理（PRESS 重臂）与宿主注销（窗口将亡，
 *  无可结算）：fb 在快照模式下逐步保持正确，无需补偿。快照无论路径
 *  立即释放（A33 内存红线）。 */
static void xwd_dragSnapshotEnd(XWindowDecorationState* st, bool settle)
{
    if (!st) return;
    if (st->m_dragSnapActive)
    {
        st->m_dragSnapActive = false;
        /* 真实落定=同步【整窗】重绘（2026-10-06 键盘拖移战役根修）：
         * 原为 XWidget_update（异步 PAINT，区域=m_dirty 快照）——手势
         * 期 m_dirty 残留按压条带矩形时，落定 present 只盖标题条，内
         * 容区欠账留给「另一缓冲恰好还住着拖动前完整帧」的运气（旧路
         * 每步归属 expose 翻缓冲+往返回到原点恰好掩盖；归属反查根修
         * 后翻停了，离屏 DM 测试 release sweep 即现半窗残缺）。repaint
         * 同步整窗 flush，把「快照 blit 只写可见面、另一缓冲欠账由落
         * 定整窗差带同步补齐」的契约真正落死。 */
        if (settle && st->m_top) XWidget_repaint(st->m_top);
        XClassDeinit(&st->m_dragSnap);
        XMemset(&st->m_dragSnap, 0, sizeof(st->m_dragSnap));
    }
    xwd_gestureProfReport();
}

/** @brief 拖动手势开工（PRESS 臂）：探针开工 + 快照预备。 */
static void xwd_dragGestureBegin(XWindowDecorationState* st)
{
    xwd_dragSnapshotBegin(st);
    xwd_gestureProfBegin(st ? st->m_dragSnapActive : false);
}

/** @brief 拖动手势收工：快照释放 + （可选）真实落定 + 探针报告。 */
static void xwd_dragGestureEnd(XWindowDecorationState* st, bool settle)
{
    xwd_dragSnapshotEnd(st, settle);
}

/** @brief 平台指针抓取开关（仅原生窗；fbdev 无原生窗 no-op）。
 *  @details 软件抓取（g_mouseGrabWidget 重路由）只在事件抵达本窗口时
 *           生效——收缩拖拽中窗口边缘向指针「逃逸」，指针出窗后 MOVE
 *           断流、改尺寸冻结在中途宽度（dde 实测）。平台 XGrabPointer
 *           owner_events=True 使指针在窗外仍向本窗投递（坐标可为窗外
 *           值，装饰增量按全局锚点计算天然兼容），松手即解。 */
static void xwd_platformGrab(XWindowDecorationState* st, bool grab)
{
    if (!st || !st->m_window) return;
    if (!XWindow_isNativeWindowAttached(st->m_window)) return;
    XPlatformNativeWindow_setMouseGrabEnabled(st->m_window, grab);
}

/** @brief 终止拖拽/改尺寸状态机并解除鼠标抓取。
 *  真机教训（昆仑通态 2026-09-28）：双击序列 DBL_CLICK 在按住中途到
 *  来，抓取与增量锚若穿越几何切换，后续 MOVE 按旧锚点产生伪增量把窗
 *  口平移到非预期位置——任何几何切换前必须先走这里。 */
static void xwd_endInteractions(XWindowDecorationState* st)
{
    if (st->m_dragging || st->m_resizing) {
        XWidget_releaseMouse(st->m_top);
        xwd_platformGrab(st, false);
    }
    if (st->m_resizing)
        XPlatformNativeWindow_deferGeometry(st->m_window, false);
    if (st->m_dragging)
        xwd_dragGestureEnd(st, true); /* 快照释放+真实落定+探针报告。 */
    st->m_dragging = false;
    st->m_resizing = false;
    st->m_armed = 0;
    st->m_hot = 0;
}

#if XGUI_RESIZE_REPAINT_MAX_FPS > 0
/** @brief 改尺寸限帧闸（XGUI_RESIZE_REPAINT_MAX_FPS）：返回 1=本步跳过。
 *  @details 节流戳全局连续、【不在手势 PRESS 清零】——TSC2007 电阻屏
 *           幻触（press/release 抖动）会在拖拽中段插入 PRESS，清戳等于
 *           每次幻触都把闸打穿回手指速率（真机实测 HUD 100+ 的根因）；
 *           跨手势首步至多等一个间隔（≤16.7ms，无感）。间隔取
 *           1000.0/fps（double 除，60fps=16.67ms 真口径；整数地板
 *           1000/60=16ms 会给出 62.5fps 超标）；宏 >0 时编译期常量，
 *           运行期无除零。跳过的整步不落地不重绘——xwd_applyResize
 *           无状态（几何恒由按下锚 m_resizeGeometry + 距按下点总位移
 *           重算），被跳的中间位移天然合并，下一放行帧一次落到位；
 *           RELEASE 分支补一次无条件落地保尾帧（见 handlePointer）。
 *           整闸（落地+重绘一起限）：只限重绘不限落地时，桌面 X11 每
 *           MOVE 仍 syncWindowGeometry→Expose→整窗 flush，帧率限不住
 *           反而多烧重排与缓冲重建。 */
static int xwd_resizeThrottleSkip(XWindowDecorationState* st)
{
    int64_t nowMs = XDateTime_currentMSecsSinceEpoch();
    if (st->m_lastGestureStepMs != 0 &&
        (double)(nowMs - st->m_lastGestureStepMs) <
            1000.0 / (double)XGUI_RESIZE_REPAINT_MAX_FPS)
        return 1;
    st->m_lastGestureStepMs = nowMs;
    return 0;
}
#endif

#if XGUI_RESIZE_REPAINT_MAX_FPS > 0
/** @brief 拖拽移动直提限帧闸（XGUI_RESIZE_REPAINT_MAX_FPS）：返回 1=本
 *  步跳过。
 *  @details 用户裁定 2026-09-29：拖拽移动与改尺寸同归手势宏——applyMove
 *           免重绘直提后备缓冲（绕过 flushBackingStore 的呈现限频闸），
 *           PRESENT 宏管不到，移动限帧必须在 MOVE 源头。跳帧时调用方
 *           【不得推进 m_dragLast】——增量恒=g−m_dragLast 逐事件累计，
 *           闸与锚推进同进退，下一放行帧一次搬到位（自然合并零丢失），
 *           写错即位移丢失；RELEASE 分支补一次无条件搬运收尾。纯移动
 *           内容零变化（后备缓冲仍是上一帧合法合成结果），跳帧零损失。 */
static int xwd_moveThrottleSkip(XWindowDecorationState* st)
{
    int64_t nowMs = XDateTime_currentMSecsSinceEpoch();
    if (st->m_lastGestureStepMs != 0 &&
        (double)(nowMs - st->m_lastGestureStepMs) <
            1000.0 / (double)XGUI_RESIZE_REPAINT_MAX_FPS)
        return 1;
    st->m_lastGestureStepMs = nowMs;
    return 0;
}
#endif

/** @brief 最小化=卷起/展开（Shade）：嵌入式无 shell/任务栏，「最小化」
 *  旧 demo 仅按压反馈（如实降级）。现做成真行为：卷起=窗口收起只剩
 *  标题条（高度=条高），展开=恢复原几何；再点 — 或系统菜单「最小化」
 *  往返切换。卷起暴露的下方区域铺桌面底色（同复原路径，禁
 *  requestPanelClear——延迟清零会打黑刚铺的桌面色）。桌面 WM 管理下
 *  不进本函数（见 xwd_minimizeAction 分流）。 */
static void xwd_setShade(XWindowDecorationState* st, bool on)
{
    XRect g;
    int barH;
    if (!st || !st->m_top || on == st->m_shaded) return;
    xwd_endInteractions(st);
    barH = xwd_stripHeight(st);
    if (on) {
        g = XWidget_geometry(st->m_top);
        if (g.height <= barH) return; /* 已是条态，防重入。 */
        st->m_preShadeGeometry = g;
        st->m_shaded = true;
        XWidget_setGeometry(st->m_top, g.x, g.y, g.width, barH);
        xwd_pinBarGeometry(st); /* 卷起后宿主宽未变，重钉幂等保底。 */
        xwd_clearOutsideWindow(st);
        XWidget_repaint(st->m_top);
    } else {
        st->m_shaded = false;
        XWidget_setGeometryRect(st->m_top, &st->m_preShadeGeometry);
        xwd_pinBarGeometry(st); /* 展开恢复后同上保底。 */
        XWidget_repaint(st->m_top);
    }
}

/** @brief 最小化动作（按宿主环境分流语义）：窗口挂有原生窗（桌面
 *  WM 管理）时走 XWidget_showMinimized——ICCCM/EWMH 图标化进任务栏，
 *  与系统标题栏语义对齐（用户裁定 2026-09-29：桌面不做卷起）；无原
 *  生窗（fbdev 直写面板、无 shell/任务栏）保持卷起/展开（Shade）定
 *  版口径：窗口收起只剩标题条，再点往返，暴露区铺桌面底色。 */
static void xwd_minimizeAction(XWindowDecorationState* st)
{
    if (!st || !st->m_top) return;
    if (st->m_window && XWindow_isNativeWindowAttached(st->m_window)) {
        xwd_endInteractions(st);
        XWidget_showMinimized(st->m_top);
        return;
    }
    xwd_setShade(st, !st->m_shaded);
}

/** @brief 拖拽移动：按增量平移窗口并钳到面板内；暴露差带先填两缓冲
 *  （逐帧路径禁 requestPanelClear——整屏 memset 含可见缓冲会整体频闪，
 *  真机 2026-09-28 实测教训）；末尾不经 paintTree 重新合成，把既有后
 *  备缓冲整窗直提（纯移动免重绘，见函数尾注）。
 *  快照 blit 模式（XGUI_DRAG_SNAPSHOT_BLIT 默认开）：差带账本重搬/软件
 *  双缓冲互同步/整窗 flush 全部旁路——拖动开始时已快照窗口像素，每步
 *  只做「条带归位 + 窗口快照整块直写 fb 可见面 + 收窄 cacheSync + pan
 *  收敛」（Qt4 QWS moveWindow→blit 同款语义），cacheSync 只碰窗口一块
 *  矩形；镜像帧同步经 notifyPresentRegion 与旧 flush 同形通知。拖动结
 *  束由 xwd_dragSnapshotEnd 真实整窗 PAINT 落定并恢复轮换写。 */
static void xwd_applyMove(XWindowDecorationState* st, int dx, int dy)
{
    XWidget* top = st->m_top;
    XRect g = XWidget_geometry(top);
    XRect panel;
    XRect newG;
    XRect exposed[4];
    XBackingStore* store;
    XRegion region;
    XRect whole;
    int nx;
    int ny;
    int stripCount;
    /* [gesture] 分相戳（探针关恒 0 开销：xwd_gestureProfOn 静态缓存）。 */
    bool prof = xwd_gestureProfOn();
    int64_t tGeom0 = 0;
    int64_t tSub0 = 0;
    int geomMs = 0;
    int stripMs = 0;
    int submitMs = 0;
    int totalMs = 0;
    bool snapBlit = false;
    if (prof) tGeom0 = XDateTime_currentMSecsSinceEpoch();
    if (!dx && !dy) return;
    nx = g.x + dx;
    ny = g.y + dy;
    if (xwd_panelRect(st, &panel)) {
        if (nx < panel.x) nx = panel.x;
        if (ny < panel.y) ny = panel.y;
        if (nx + g.width > panel.x + panel.width)
            nx = panel.x + panel.width - g.width;
        if (ny + g.height > panel.y + panel.height)
            ny = panel.y + panel.height - g.height;
    }
    if (nx == g.x && ny == g.y) return;
    XRect_init(&newG, nx, ny, g.width, g.height);
    stripCount = xwd_exposeStrips(&g, &newG, exposed);
    /* 先落几何再还原条带（拖动对话框白块根修 2026-10-05，原顺序为
     * 「先填桌面色后移窗」）：归属顶层的条带还原与 expose 兜底都以
     * 「本窗已离开旧位」为前提——present 遮挡剔除按现几何收集弹层矩
     * 形，移动前直提会被旧位弹层矩形整条剔空（等于没还原）。 */
    XWidget_setGeometry(top, nx, ny, g.width, g.height);
    xwd_pinBarGeometry(st); /* 纯移动不改宿主宽，重钉同值幂等零开销。 */
    if (prof) geomMs = (int)(XDateTime_currentMSecsSinceEpoch() - tGeom0);
    tGeom0 = XDateTime_currentMSecsSinceEpoch();
    if (stripCount > 0)
    {
        if (xwd_fbdevPanelDirect()) /* fbdev 无 WM：条带按归属归位。 */
            /* 装饰窗是独立顶层：其像素只在本窗后备缓冲里，归属顶层
             * 后备缓冲该区本就是当前内容——但本路径非热路径（弹窗
             * 拖拽），保守口径仍标脏（true），不动既有行为。 */
            xwd_restoreExposeStrips(&g, &newG, st->m_window, true);
        else /* 桌面 WM 环境：旧实现口径（fill 桌面本就 no-op）。 */
            XPlatformBackingStore_fillPanelRects(exposed, stripCount,
                                           XWD_DESKTOP_PIXEL);
    }
    if (prof)
    {
        stripMs = (int)(XDateTime_currentMSecsSinceEpoch() - tGeom0);
        tSub0 = XDateTime_currentMSecsSinceEpoch();
    }
    /* 快照 blit 步：窗口快照整块直写 fb 可见面（含弹层遮挡剔除），
     * 零 flush/零账本/零重绘；直写被拒（驱动/格式/首帧前异常）时落
     * 入下方既有 flush 路径，本步按 legacy 计。 */
    if (st->m_dragSnapActive)
    {
        XBackingStore* snapStore;
        XPlatformBackingStore* snapPbs;
        XPoint origin;
        bool ok;
        /* 入参保持逻辑域契约（矩形=逻辑几何、origin=逻辑左上）；
         * rot≠0 的面板落笔原点由入口内部正映射迁 B 域
         * （xpbs_topLevelDeviceRect，与 present 直写同域，2026-10-22
         * 收口）——调用方不再自行换域，勿在此「修正」回平台侧。 */
        XPoint_init(&origin, newG.x, newG.y);
        ok = XPlatformBackingStore_blitSnapshotPanelRects(
            &st->m_dragSnap, &newG, 1, &origin, st->m_window);
        if (ok)
        {
            ++g_xwdDragSnapStepCount;
            snapBlit = true;
            /* 镜像帧同步：与旧 flush 路径同形区域通知（窗口坐标全幅、
             * offset 零点）。未挂镜像会话时回调内部即刻短路，开销为
             * 一次区域深拷贝。 */
            snapStore = XWidget_backingStore(top);
            snapPbs = snapStore ? XBackingStore_handle(snapStore) : NULL;
            if (snapPbs)
            {
                XRegion_init(&region);
                XRect_init(&whole, 0, 0, g.width, g.height);
                XRegion_addRect(&region, &whole);
                XPlatformBackingStore_notifyPresentRegion(snapPbs, &region,
                                                          NULL);
                XRegion_deinit(&region);
            }
        }
        if (prof)
        {
            submitMs = (int)(XDateTime_currentMSecsSinceEpoch() - tSub0);
            if (ok)
            {
                totalMs = geomMs + stripMs + submitMs;
                xwd_gestureProfStep(prof, true, geomMs, stripMs, submitMs,
                                    totalMs);
            }
            /* 直写拒绝：不在此记步，落入下方 flush 路径统一记一次。 */
        }
        if (ok) return;
        submitMs = 0; /* 直写拒绝：本步提交相归 flush 重计。 */
    }
    /* 纯移动免重绘：拖拽只改位置不改内容，后备缓冲仍是上一帧的合法合
     * 成结果——不再 paintTree 逐事件同步整窗重绘，直接把既有内容整窗
     * 重提交（对标 Qt 移动窗口不走 repaint 的合成语义）。直提按提交时
     * 刻几何搬运：fbdev 直写路径的 fbOrigin 由 present 内
     * xpbs_windowFbOrigin 按 XWindow_geometry 现算
     * （XPlatformBackingStore_posix.c），双缓冲差带账本
     * g_xpbsFbBackDirty 只承担「写前把上一帧落笔行带从可见缓冲补进写
     * 入缓冲」，不参与拷贝主循环的执行与否——账本为空仅补齐步空转，
     * 整窗矩形照常 memcpy 落到新位置，账本结论=直提可行。暴露条带已在
     * 上方填两缓冲，直提无旧位残影；高层弹层遮挡剔除在同一直写路径内
     * 生效。store 缺席退回 update 合帧保底：位置变化经 update 合帧——
     * 同一事件循环周期内多步移动只挂脏区投递一次 PAINT（对标 Qt
     * move→update 语义）。 */
#if XBACKINGSTORE_ON && XPLATFORMBACKINGSTORE_ON && XPLATFORMINTEGRATION_ON
    /* [2026-12-09 桌面纯移动免提交·拖动闪烁根修] 桌面窗口系统（Windows
       DWM / X11 服务器）移动窗口时**整体搬移已呈现内容**——GDI 重定向
       表面与 VK/GL 交换链 alike，纯移动既不需要重绘也不需要重提交（对标
       Qt 移动窗口不走 repaint 的合成语义）。
       此前的整窗 flush 直提在 GPU 直通窗上是**白屏闪烁源**：GPU swap
       模式帧末不读回不同步 DIB（P1-1 口径），CPU 侧后备图像停在空白；
       装饰腿经 XBackingStore_flush 把空白 DIB 整窗 BitBlt 上屏，盖掉
       GPU 刚呈现的正常帧，与下一拍 GPU 呈现交替 = 拖动时整窗闪烁
       （2026-12-09 插桩实锤：[WINBLT] 白 src 与 GPU 帧逐帧交替；
       PrintWindow 连续帧「全白↔全内容」振荡）。fbdev 无窗口系统代搬，
       直提仍是必要的，保留原路径。 */
    if (!xwd_fbdevPanelDirect())
    {
        /* 桌面：SetWindowPos 已完成像素搬移，零动作收尾。 */
    }
    else
#endif /* 平台后备存储裁剪时直提不可用，落下方保底。 */
    {
        store = XWidget_backingStore(top);
        if (store) {
            XRect_init(&whole, 0, 0, g.width, g.height);
            XRegion_init(&region);
            XRegion_addRect(&region, &whole);
            XBackingStore_flush(store, &region, st->m_window, NULL);
            XRegion_deinit(&region);
        } else {
            XWidget_update(top);
        }
    }
    if (prof)
    {
        submitMs += (int)(XDateTime_currentMSecsSinceEpoch() - tSub0);
        totalMs = geomMs + stripMs + submitMs;
        xwd_gestureProfStep(prof, snapBlit, geomMs, stripMs, submitMs,
                            totalMs);
    }
}

/** @brief 边缘改尺寸：按方向位掩码应用「距按下点总位移」（逐帧刷新
 *  锚点会使增量回摆、边框只跟一小段——真机实测教训），钳最小尺寸与
 *  面板边界；暴露差带先填两缓冲。 */
static void xwd_applyResize(XWindowDecorationState* st, int dx, int dy)
{
    XWidget* top = st->m_top;
    XRect g = st->m_resizeGeometry;
    XRect newG = g;
    XRect panel;
    XRect exposed[4];
    int stripCount;
    int zone = st->m_resizeMask;
    XSize minSize = XWindow_minimumSize(st->m_window);
    if (!zone || (!dx && !dy)) return;
    if (zone & XWD_RZ_E) newG.width = g.width + dx;
    if (zone & XWD_RZ_S) newG.height = g.height + dy;
    if (zone & XWD_RZ_W) {
        newG.x = g.x + dx;
        newG.width = g.width - dx;
    }
    if (zone & XWD_RZ_N) {
        newG.y = g.y + dy;
        newG.height = g.height - dy;
    }
    /* 最小尺寸钳制（W/N 向同时收位移防几何翻转；未设最小尺寸时按 1px
       底限，禁零/负几何）。 */
    if (minSize.width <= 0) minSize.width = 1;
    if (minSize.height <= 0) minSize.height = 1;
    if (newG.width < minSize.width) {
        if (zone & XWD_RZ_W) newG.x = g.x + g.width - minSize.width;
        newG.width = minSize.width;
    }
    if (newG.height < minSize.height) {
        if (zone & XWD_RZ_N) newG.y = g.y + g.height - minSize.height;
        newG.height = minSize.height;
    }
    if (xwd_panelRect(st, &panel)) {
        if (newG.x < panel.x) {
            newG.width += newG.x - panel.x;
            newG.x = panel.x;
        }
        if (newG.y < panel.y) {
            newG.height += newG.y - panel.y;
            newG.y = panel.y;
        }
        if (newG.x + newG.width > panel.x + panel.width)
            newG.width = panel.x + panel.width - newG.x;
        if (newG.y + newG.height > panel.y + panel.height)
            newG.height = panel.y + panel.height - newG.y;
    }
    if (newG.width < 1) newG.width = 1;
    if (newG.height < 1) newG.height = 1;
    if (newG.width == g.width && newG.height == g.height &&
        newG.x == g.x && newG.y == g.y)
        return;
    stripCount = xwd_exposeStrips(&g, &newG, exposed);
    /* 先落几何再还原条带：同 xwd_applyMove 的顺序论证（归属顶层还原
     * 与 expose 兜底都要求本窗已离开旧位，遮挡剔除按现几何收集）。 */
    XWidget_setGeometry(top, newG.x, newG.y, newG.width, newG.height);
    xwd_pinBarGeometry(st); /* 宿主宽变化→条宽同步重钉（挂点核实见该函数注）。 */
    if (stripCount > 0)
    {
        if (xwd_fbdevPanelDirect()) /* fbdev 无 WM：条带按归属归位。 */
            /* 装饰窗是独立顶层：其像素只在本窗后备缓冲里，归属顶层
             * 后备缓冲该区本就是当前内容——但本路径非热路径（弹窗
             * 拖拽），保守口径仍标脏（true），不动既有行为。 */
            xwd_restoreExposeStrips(&g, &newG, st->m_window, true);
        else /* 桌面 WM 环境：旧实现口径（fill 桌面本就 no-op）。 */
            XPlatformBackingStore_fillPanelRects(exposed, stripCount,
                                           XWD_DESKTOP_PIXEL);
    }
    /* resizeEvent 已随 setGeometry 派发；W/N 向钳制后尺寸未变的纯位移
       无 resizeEvent，显式补一帧保底。位置/尺寸变化经 update 合帧——
       同一事件循环周期内多步缩放只挂脏区并投递一次 PAINT（对标 Qt
       move→update 语义），替代逐事件同步整窗重绘（改尺寸内容随几何
       变化，须走 paintTree 重新合成，无直提可省）。 */
    XWidget_update(top);
}

#if XMENU_ON

/* ==================== 内部辅助：系统菜单 ==================== */

/** @brief 系统菜单动作槽：还原。接收者=菜单本体（父挂顶层控件）。 */
static void xwd_restoreSlot(XObject* receiver, XVarList* args)
{
    XWidget* top = receiver ? (XWidget*)XObject_parent(receiver) : NULL;
    (void)args;
    if (top) XWidget_showNormal(top);
}

/** @brief 系统菜单动作槽：最小化。 */
static void xwd_minimizeSlot(XObject* receiver, XVarList* args)
{
    XWidget* top = receiver ? (XWidget*)XObject_parent(receiver) : NULL;
    (void)args;
    {
        XWindowDecorationState* st = top ? xwd_ensureState(top) : NULL;
        /* 与标题条 — 钮同分流：WM 管理下图标化，无 WM 卷起。 */
        if (st) xwd_minimizeAction(st);
    }
}

/** @brief 系统菜单动作槽：最大化（已最大化时还原）。 */
static void xwd_maximizeSlot(XObject* receiver, XVarList* args)
{
    XWidget* top = receiver ? (XWidget*)XObject_parent(receiver) : NULL;
    XWindow* win;
    (void)args;
    if (!top) return;
    win = top->m_windowHandle;
    if (win && (XWindow_windowState(win) == XWindowState_Maximized ||
                XWindow_windowState(win) == XWindowState_FullScreen))
        XWidget_showNormal(top);
    else
        XWidget_showMaximized(top);
}

/** @brief 系统菜单动作槽：关闭（标准 CloseEvent 链，同 WM ✕/WM_DELETE）。 */
static void xwd_closeSlot(XObject* receiver, XVarList* args)
{
    XWidget* top = receiver ? (XWidget*)XObject_parent(receiver) : NULL;
    (void)args;
    if (top) XWidget_close(top);
}

/** @brief 在指定条内局部坐标弹出系统菜单（还原/最小化/最大化/关闭，
 *  按当前状态与提示位灰化；DeleteOnClose 关闭自删，与全库菜单同构）。
 *  提示位/状态驱动的子控件位经条控件 buildOption 取得（原
 *  xwd_subControlsFor 组装逻辑随绘制一并迁入条控件，消除冗余）。 */
static void xwd_openSystemMenu(XWindowDecorationState* st,
                               const XPoint* localPos)
{
    XMenu* menu;
    XAction* action;
    XPoint global;
    XWindowState s;
    XStyleOptionTitleBar opt;
    XTitleBar* bar;
    uint32_t sc;
    if (!st->m_top || !st->m_window) return;
    menu = XMenu_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, st->m_top, NULL);
    if (!menu) return;
    XWidget_setAttribute((XWidget*)menu, XWidgetAttribute_DeleteOnClose,
                         true);
    s = XWindow_windowState(st->m_window);
    /* 子控件位组装仅对 XTitleBar 派生条执行（xwd_typedBar 守卫）；非派
     * 生条 sc=0：系统菜单仍可弹（还原/关闭按状态可用，最小化/最大化灰
     * 化），等同无按钮的空白条口径。 */
    bar = xwd_typedBar(st);
    sc = (bar && XTitleBar_buildOption(bar, &opt, NULL))
             ? opt.m_base.m_subControls : 0;
    action = XMenu_addAction_2(menu, "还原(&R)");
    if (action) {
        XAction_setEnabled(action, s == XWindowState_Maximized ||
                                       s == XWindowState_FullScreen);
        XObject_connect((XObject*)action,
                          XSignal(XAction_triggered_signal),
                          (XObject*)menu, xwd_restoreSlot,
                          XConnectionType_Direct);
    }
    action = XMenu_addAction_2(menu, "最小化(&N)");
    if (action) {
        XAction_setEnabled(action,
                           (sc & XStyleSC_TitleBarMinButton) != 0 &&
                               s != XWindowState_Minimized);
        XObject_connect((XObject*)action,
                          XSignal(XAction_triggered_signal),
                          (XObject*)menu, xwd_minimizeSlot,
                          XConnectionType_Direct);
    }
    action = XMenu_addAction_2(menu, "最大化(&O)");
    if (action) {
        XAction_setEnabled(action,
                           (sc & (XStyleSC_TitleBarMaxButton |
                                  XStyleSC_TitleBarNormalButton)) != 0 &&
                               s != XWindowState_Maximized &&
                               s != XWindowState_FullScreen);
        XObject_connect((XObject*)action,
                          XSignal(XAction_triggered_signal),
                          (XObject*)menu, xwd_maximizeSlot,
                          XConnectionType_Direct);
    }
    XMenu_addSeparator(menu);
    action = XMenu_addAction_2(menu, "关闭(&C)");
    if (action) {
        XObject_connect((XObject*)action,
                          XSignal(XAction_triggered_signal),
                          (XObject*)menu, xwd_closeSlot,
                          XConnectionType_Direct);
    }
    /* [弹窗随转·逻辑全局 2026-10-22] mapToGlobal 返回设备全局（旋转正
       变换后），XMenu_popup→setGeometryRect 需逻辑全局——90/270 下系统
       菜单错位（同 XComboBox xcombo_popupReposition 根修）。自持父链累
       加逻辑偏移+顶层逻辑原点，rot==0 与 mapToGlobal 逐位一致。 */
    XPoint_init(&global, 0, 0);
    {
        XWidget* topW = XWidget_topLevelWidget(st->m_top);
        const XWidget* w = (const XWidget*)st->m_top;
        while (w && !w->m_isWindow) {
            global.x += w->m_windowRect.x;
            global.y += w->m_windowRect.y;
            w = (const XWidget*)XObject_parent((XObject*)w);
        }
        if (topW) {
            global.x += topW->m_windowRect.x;
            global.y += topW->m_windowRect.y;
        }
    }
    global.x += localPos->x;
    global.y += localPos->y;
    XMenu_popup(menu, &global);
}

#else /* !XMENU_ON */

/** @brief 无菜单模块时系统菜单入口退化为空（按钮也不出现：条控件
 *  buildOption 组装的子控件位在无 XMenu 模块时不含 SysMenu）。 */
static void xwd_openSystemMenu(XWindowDecorationState* st,
                               const XPoint* localPos)
{
    (void)st;
    (void)localPos;
}

#endif /* XMENU_ON */

/* ==================== 内部辅助：按钮动作 ==================== */

/** @brief 标题栏最大化/还原切换（几何切换前先终止拖拽/改尺寸状态机，
 *  见 xwd_endInteractions 的真机教训注）。 */
static void xwd_toggleMaximize(XWindowDecorationState* st)
{
    XWidget* top = st->m_top;
    XWindowState s;
    bool wasZoom;
    xwd_setShade(st, false); /* 展开卷起态，防条态几何进还原基准。 */
    s = XWindow_windowState(st->m_window);
    wasZoom = s == XWindowState_Maximized || s == XWindowState_FullScreen;
    xwd_endInteractions(st);
    if (wasZoom)
        XWidget_showNormal(top);
    else
        XWidget_showMaximized(top);
    xwd_pinBarGeometry(st); /* 最大化/还原改宿主宽→条宽同帧重钉。 */
    if (XWindow_isNativeWindowAttached(st->m_window)) return; /* WM 重铺。 */
    if (wasZoom) {
        /* 复原：窗口缩回，暴露的窗外区域立即铺桌面底色（不能走
         * requestPanelClear——其清零延迟到下次 present 才执行，会把
         * 刚铺的桌面色再次打黑）。 */
        xwd_clearOutsideWindow(st);
    }
    /* 进最大化不清屏：整屏即被全幅重绘覆盖（软件状态路径经
     * handleGeometryChange 回推控件层，resize 链强制整窗更新）。曾在此
     * 调 requestPanelClear——其整段清零延迟到「下一次 present」才执
     * 行，而最大化后的下一次 present 常是 HUD 秒级小区域：整屏清黑
     * 只画小悬浮窗=99.6% 黑屏且纯脏区 present 永不恢复（昆仑通态真
     * 机 2026-09-28 工作流量化定位）。 */
}

/** @brief 触发标题栏按钮动作（松开时在钮内才调用）。 */
static void xwd_activateButton(XWindowDecorationState* st, int sc)
{
    switch (sc) {
    case XStyleSC_TitleBarSysMenu: {
        XRect r;
        XStyle* style = XStyle_defaultStyle();
        XStyleOptionTitleBar opt;
        XTitleBar* bar;
        XPoint pos;
        /* 选项组装仅对 XTitleBar 派生条执行（xwd_typedBar 守卫；本函数
         * 只在 armed 命中按钮后可达，armed 又只能来自经守卫的 hitTest，
         * 此处守卫为纵深防御）。 */
        bar = xwd_typedBar(st);
        if (style && bar && XTitleBar_buildOption(bar, &opt, NULL)) {
            r = XStyle_subControlRect_base(style, XStyleCC_TitleBar,
                                           &opt.m_base.m_base,
                                           XStyleSC_TitleBarSysMenu, st->m_top);
            XPoint_init(&pos, r.x + r.width / 2, r.y + r.height / 2);
        } else {
            XPoint_init(&pos, 0, 0);
        }
        xwd_openSystemMenu(st, &pos);
        break;
    }
    case XStyleSC_TitleBarMinButton:
        xwd_minimizeAction(st);
        break;
    case XStyleSC_TitleBarMaxButton:
    case XStyleSC_TitleBarNormalButton:
        xwd_toggleMaximize(st);
        break;
    case XStyleSC_TitleBarCloseButton:
        XWidget_close(st->m_top);
        break;
    default:
        break;
    }
}

/* ==================== 公共 API ==================== */

/** @brief 装饰判定内核（activeFor/activeForFlags 共用）：按给定 flags
 *  与原生窗挂接态预测，读侧一律不经窗口（窗口侧 m_flags 在
 *  setWindowFlags 动态路径滞后于控件侧，见 activeForFlags 注）。 */
static bool xwd_activeForImpl(const XWidget* top, XWindowFlags flags,
                              bool nativeAttached)
{
    XPlatformThemeDecorationMode mode;
    int type;
    /* 装饰归属问平台策略抽象（原 xwd_forceMode 的 XGUI_CSD 环境变量
     * 解析与优先级逻辑迁入 XPlatformThemeDecoration_effectiveMode，
     * 消除双份事实源）：Framework=强制框架自绘、System=交 WM、
     * Auto=保留 fbdev 探测分支。 */
    mode = XPlatformThemeDecoration_effectiveMode();
    if (mode == XPlatformThemeDecoration_System) return false;
    type = (int)(flags & XWindowType_TypeMask);
    switch (type) {
    case XWindowType_Window:
    case XWindowType_Dialog:
    case XWindowType_Tool:
        break;
    default:
        /* Popup/ToolTip/SplashScreen/Desktop 等瞬态类型永不装饰。 */
        return false;
    }
    if (flags & XWindowType_FramelessWindowHint) return false;
    if (mode == XPlatformThemeDecoration_Framework)
        return true; /* XGUI_CSD=1/运行时 setMode：桌面目验/调试强制自绘。 */
    /* Auto：仅在框架确为显示合成方时接管标题栏：fbdev 显示驱动已注册
     * 并探测成功（真正的无窗口管理器环境）。不能以「无原生窗」作判据
     * ——无显示的测试环境（回归/自测二进制，X11 连接失败回落虚拟
     * winId）同样无原生窗，合成事件直投控件树的用例会被装饰拦截（鼠
     * 标派发三连败教训）；桌面 X11 原生窗交 WM（flags 走
     * _MOTIF_WM_HINTS）。 */
#if XGUI_ON && XPLATFORM_FBDEV_ON
    if (!nativeAttached) {
        const XPlatformDisplayDriverOps* ops = XPlatformDisplayDriver_active();
        XPlatformDisplayInfo info;
        if (ops && ops->probe && ops->probe(&info) &&
            info.m_width > 0 && info.m_height > 0)
            return true;
    }
#endif
    /* (void)top：保留形参对称性（状态查询类扩展位），当前判定只用
     * flags/挂接态。 */
    (void)top;
    return false;
}

bool XWindowDecoration_activeFor(const XWidget* top)
{
    XWindow* win;
    XWindowFlags flags;
    bool nativeAttached;
    if (!top || !top->m_isWindow) return false;
    /* 句柄未建（显示前的布局期）也能预测：flags 取控件侧副本（建窗
     * 时原样同步），未创建恒视为未挂原生窗——否则 marginsFor 在布局
     * 期返回 0，子控件按零边距排布后 show 再变 24 也不重排（CSD 下
     * autotest 页签点击落空根因）。 */
    win = top->m_windowHandle;
    flags = win ? XWindow_flags(win) : (XWindowFlags)top->m_windowFlags;
    nativeAttached = win ? XWindow_isNativeWindowAttached(win) : false;
    return xwd_activeForImpl(top, flags, nativeAttached);
}

bool XWindowDecoration_activeForFlags(const XWidget* top, XWindowFlags flags)
{
    XWindow* win;
    bool nativeAttached;
    if (!top || !top->m_isWindow) return false;
    /* [2026-10-17 抑制位竞态根修] 按调用方给定 flags 预测（窗口侧
     * m_flags 尚未同步的 setWindowFlags 动态路径专用）：XWidget_
     * setWindowFlags 里抑制位先于 XWindow_setFlags 落位，若经 activeFor
     * 读窗口侧旧值，Frameless→正常翻转时读到陈旧 Frameless 位误判
     * 「不装饰」，Motif hints 按 DECOR_ALL 下发=强制 CSD 下系统标题栏
     * 出现且不再恢复（DDE 实测；kwin 因装饰切换时序侥幸不显）。 */
    win = top->m_windowHandle;
    nativeAttached = win ? XWindow_isNativeWindowAttached(win) : false;
    return xwd_activeForImpl(top, flags, nativeAttached);
}

XMargins XWindowDecoration_marginsFor(const XWidget* top)
{
    XMargins margins;
    XMargins_init(&margins, 0, 0, 0, 0);
    if (!XWindowDecoration_activeFor(top)) return margins;
    /* 【保留边距的全屏闸 2026-10-25 真机根修】不能只依赖 xwd_stripHeight：
     * 它经 xwd_stateFor(top) 取装饰状态，而状态对象在首次 ensureState 之前
     * 为 NULL——此时 xwd_stripHeight(NULL) 直接返回 XTitleBar_defaultHeight()
     * （28px），全屏保留边距不归零，内容区顶永久留白一条（真机实证：品牌条
     * 从 y=28 起、上方整幅 28px 灰带）。这里在取状态之前先判全屏：全屏态
     * 与是否已建条/已建状态对象无关，保留边距恒零。 */
    if (xwd_hostFullScreen(top)) return margins;
    margins.top = xwd_stripHeight(xwd_stateFor(top));
    return margins;
}

void XWindowDecoration_syncWindow(XWidget* top)
{
    XWindow* win;
    XMargins old;
    XMargins now;
    XWindowDecorationState* st;
    if (!top || !top->m_isWindow) return;
    win = top->m_windowHandle;
    if (!win) return;
    /* CSD 抑制位兜底刷新：建窗前首次预置由 XWidget_createWindow 负责
     * （原生平台窗在其函数体内创建，早于本调用；平台后端首次组装
     * _MOTIF_WM_HINTS 依赖该预置位），此处承接动态 flags 变化
     * （XWidget_setWindowFlags 路径）与自定义条挂载/摘除
     * （XWidget_setTitleBarWidget 路径）后的重算。 */
    XWindow_setCsdFrameSuppressed(win, XWindowDecoration_activeFor(top));
    old = XWindow_frameMargins(win);
    now = XWindowDecoration_marginsFor(top);
    XWindow_setFrameMargins(win, &now);
    if (old.top != now.top || old.left != now.left ||
        old.right != now.right || old.bottom != now.bottom) {
        /* 保留边距变化（如 FramelessWindowHint 动态切换）：条带出现/
           消失区必须整窗重绘，单刷条带会留下旧标题栏残影。 */
        XWidget_update(top);
    }
    /* 承载标题条控件（ensureState 后）：装饰仍激活时确保默认条/自定义
     * 条就位并重钉条区几何；装饰停用（如动态切 FramelessWindowHint/
     * 切系统条模式）时默认条随装饰失活异步释放（先隐藏防残像，条带出/
     * 消失区的重绘由上方保留边距变化分支的整窗 update 承担），状态指针
     * 立即清空；自定义条为借用，只解挂清指针不释放（所有权归创建方，
     * 挂载/摘除语义归 XWidget_setTitleBarWidget）。 */
    if (XWindowDecoration_activeFor(top)) {
        st = xwd_ensureState(top);
        if (st) xwd_ensureBar(st);
    } else {
        st = xwd_stateFor(top);
        if (st) {
            xwd_dropDefaultBar(st);
            st->m_bar = NULL;
        }
    }
}

void XWindowDecoration_syncBarGeometry(XWidget* top)
{
    XWindowDecorationState* st;
    if (!top || !top->m_isWindow) return; /* 非顶层：子控件 resize 热路径单位测试即短路。 */
    if (!XWindowDecoration_activeFor(top)) return; /* 未装饰零开销（env 缓存+类型/flags 判定）。 */
    st = xwd_stateFor(top);
    /* 只重钉既有条，不反向造状态/造条（承载语义归 syncWindow，
     * 见头文件注）；RESIZE 到达时句柄必已建，缺条只可能是状态未登记
     * 或装饰刚失活，静默返回即可。 */
    if (!st || !st->m_bar) return;
    xwd_pinBarGeometry(st); /* 同值幂等：XWidget_setGeometry 短路；变宽随双失效触发条重绘。 */
}

/* P2-49：XWindowDecoration_draw 空壳已删（函数体只 (void) 三参短路）。
 * 条带绘制早在树内标题条控件 XTitleBar 的 paintEvent 自绘（随
 * XWidget_paintTree 按子控件 Z 序正常绘制，首帧补拍由条控件
 * paintEvent 默认实现承担）。删除配套：XWidget.c 的
 * xwidget_drawWindowDecoration 包装与两处调用点已同批移除
 * （P2-49 由本批 + 主线程终轮两侧共同收口），故本文件不再有悬空
 * 调用。 */

bool XWindowDecoration_handlePointer(XWidget* top, XEvent* event)
{
    XWindowDecorationState* st;
    XMouseEvent* mouse;
    int barH;
    XPoint pos;
    if (!top || !event || !top->m_isWindow) return false;
    if (!XWindowDecoration_activeFor(top)) return false;
    if (XTitleBar_defaultHeight() <= 0) return false;
    st = xwd_ensureState(top);
    if (!st) return false;
    /* 【抓取优先 2026-10-31 真机残留根修】显式鼠标抓取在位、而装饰自身
     * 没有拖拽/改尺寸/最大化待定状态 ⇒ 事件归抓取者，装饰**不得**按
     * 条带吞掉。fbdev 无 WM、标题条由框架自绘（CSD）：停靠面板脱靠成
     * 浮动态后（此时面板自身即顶层窗、装饰挂在它身上），抓取在面板控件
     * 上，而手指正落在 CSD 标题条带内 ⇒ 装饰吞掉 MOVE/RELEASE ⇒
     * ①面板不跟手（浮动后每步 MOVE 到不了面板控件）；②抬起时的 RELEASE
     * 也被吞 ⇒ 拖动永不收口、落点指示器留屏＝真机「拖动有残留、脱手不
     * 重绘」根因。桌面 WM 态装饰不接管（原生标题条由 WM 画）⇒ 桌面不
     * 复现，与「桌面无残留、fbdev 屏有残留」的现场一致。
     * 装饰自身发起的拖拽/改尺寸：其抓取者即本窗口且 m_dragging/
     * m_resizing 为真 ⇒ 不受此门影响（MOVE/RELEASE 仍须先到装饰推进
     * 状态机）。 */
    if (XWidget_mouseGrabber() != NULL && !st->m_dragging &&
        !st->m_resizing && !st->m_maxRestorePending)
        return false;
    /* 承载条控件确保（ensureState 后）：每次指针事件先兜底重钉条区几
     * 何（宽度随宿主 resize 自愈，挂点核实见 xwd_pinBarGeometry 注；
     * 同值幂等，常态零开销）。 */
    xwd_ensureBar(st);
    barH = xwd_stripHeight(st); /* 条控件实际高度（自定义条可异高）。 */
    if (barH <= 0) return false;
    switch (XEvent_type(event)) {
#if XGESTURE_ON
    case XEVENT_TYPE_TOUCH_DRAG: {
        const XGestureEvent* drag = (const XGestureEvent*)event;
        /* 触摸按住拖动手势判定（DragBegin）：起点落在条内空白→接受认领，
         * 框架转左键按住拖动仿真（press 续持+MOVE 随行），本装饰既有的
         * 标题拖拽状态机（PRESS 已起拖+显式抓取）直接驱动移窗；用户按钮
         * 上放行（交按钮树）；最大化/全屏禁拖（对标桌面，同 PRESS 臂）。
         * 判定域=手势序列起点（touch 侧保证），越阈指尖滑出条区不误判。
         * 其余手势种类（Tap/DoubleTap/LongPress 通知）不认领。 */
        /* [减负对齐 QTouchEvent 2026-10-29] 手势载荷改 XGestureEvent：
           平移手势的 Started 状态=拖动判定。 */
        if (XGestureEvent_gestureType(drag) != (int)XGestureEventType_Pan ||
            XGestureEvent_state(drag) != (int)XGestureState_Started)
            return false;
        pos = XGestureEvent_position(drag);
        if (pos.y < 0 || pos.y >= barH) return false;
        if (xwd_isBarChild(st, XWidget_childAt(top, &pos))) return false;
        if (XWindow_windowState(st->m_window) == XWindowState_Maximized ||
            XWindow_windowState(st->m_window) == XWindowState_FullScreen)
            return false;
        XEvent_accept(event);
        return true;
    }
#endif /* XGESTURE_ON */
    case XEVENT_TYPE_WHEEL: {
        XWheelEvent* wheel = (XWheelEvent*)event;
        /* 输入三分流（条带内先 childAt）：命中条控件子控件（用户按钮
         * /自定滚动区）放行树派发；条内空白吞掉（对标 WM：标题栏不响
         * 应滚轮，也不漏给条下控件）。默认条无子控件，全部吞掉与历史
         * 口径等价。 */
        if (wheel->m_position.y < 0 || wheel->m_position.y >= barH)
            return false;
        if (xwd_isBarChild(st, XWidget_childAt(top, &wheel->m_position)))
            return false;
        return true;
    }
    case XEVENT_TYPE_CONTEXT_MENU: {
        XContextMenuEvent* ctx = (XContextMenuEvent*)event;
        if (ctx->m_position.y < 0 || ctx->m_position.y >= barH) return false;
        /* 右键落在用户按钮上：放行交按钮自身上下文菜单语义。 */
        if (xwd_isBarChild(st, XWidget_childAt(top, &ctx->m_position)))
            return false;
        XPoint_init(&pos, ctx->m_position.x, ctx->m_position.y);
        xwd_openSystemMenu(st, &pos);
        XEvent_accept(event);
        return true;
    }
    case XEVENT_TYPE_MOUSE_BUTTON_PRESS:
        mouse = (XMouseEvent*)event;
        pos = XMouseEvent_position(mouse);
        if (XMouseEvent_button(mouse) == XMouseButton_LeftButton) {
            int sc;
            /* 新按压=新手势：先清上一手势残留（松开事件在注入/裁剪边
               界偶发丢失时，m_resizing/m_dragging 卡真会吞掉后续全部
               标题拖拽而改尺寸假活——真机第二轮工作流实测）。最大化
               还原待定位同口径清残（其鼠标抓取与拖拽共用，卡真会吞
               掉下一次按下后的 MOVE 越阈判定）。 */
            if (st->m_maxRestorePending) {
                st->m_maxRestorePending = false;
                XWidget_releaseMouse(top);
                xwd_platformGrab(st, false);
            }
            if (st->m_dragging || st->m_resizing) {
                st->m_dragging = false;
                st->m_resizing = false;
                XPlatformNativeWindow_deferGeometry(st->m_window, false);
                xwd_dragGestureEnd(st, false); /* 残手势快照释放（fb 已
                                                * 逐步收敛，无需结算）。 */
                XWidget_releaseMouse(top);
                xwd_platformGrab(st, false);
            }
            /* 边缘改尺寸带（四边+四角）先于一切条带命中判定：桌面 WM
             * 的改尺寸框在帧外、恒胜标题栏按钮与内容命中——CSD 带若让
             * 位于条子控件/装饰按钮，N 向角带（W+N/E+N）与 min/close
             * 按钮几何重叠处按钮先赢，角点拉伸永不可用（真机实测：左
             * 上/右上角按下变按钮按压）。原生窗（桌面 WM 口径）zone 非
             * 零直接接管；无原生窗（fbdev 直写触屏）保持既有顺序——
             * 24px 触屏带宽侵入内容区，条子控件/内容可点优先，仅空白区
             * 接管（带与按钮重叠处触屏用户点按钮意图优先，原口径保
             * 留）。增量锚取全局坐标：本地系随窗口移动自指（见拖拽处
             * 注释）。
             * 例外（2026-10-03 带内死区修复）：命中声明了
             * XWidgetAttribute_HitEdgeBand 的贴边交互件（分割条细条/
             * 把手类）时让位树派发——贴边停靠控件在 WM parity 带内曾
             * 永不可点；未声明属性的内容区维持接管口径不变（门禁
             * resize_follow_gate 的 E/NE 带拖拽锚定依赖该口径）。 */
            {
                int zone = xwd_resizeZoneAt(top, &pos, barH);
                if (zone && XWindow_isNativeWindowAttached(st->m_window)) {
                    XWidget* hitChild = XWidget_childAt(top, &pos);
                    if (hitChild && hitChild != (XWidget*)top &&
                        hitChild != st->m_bar &&
                        XWidget_testAttribute(hitChild,
                                              XWidgetAttribute_HitEdgeBand))
                        return false; /* 贴边交互件优先，放行树派发。 */
                    st->m_resizing = true;
                    st->m_resizeMask = zone;
                    st->m_resizeAnchor =
                        XMouseEvent_globalPosition(mouse);
                    st->m_resizeGeometry = XWidget_geometry(top);
                    /* 几何挂起至 present 批内落地：拖拽每步若立即
                       XClassMoveResizeWindow，服务器按 background_pixel=0
                       （ForgetGravity 口径整窗）当场填黑扩区，盖黑帧要
                       等下一轮 PAINT——桌面 X11 四方位同源的单帧黑闪
                       根因；挂起后几何与整窗内容同一请求批生效，黑态
                       无窗口期。 */
                    XPlatformNativeWindow_deferGeometry(st->m_window, true);
                    /* 节流戳不清零（全局连续间隔）：幻触 PRESS 清戳
                       会打穿限帧闸，见 xwd_resizeThrottleSkip 注。 */
                    XWidget_grabMouse(top);
                    xwd_platformGrab(st, true);
                    XEvent_accept(event);
                    return true;
                }
            }
            /* 三分流（fbdev 口径及条内非边缘区）：条带内命中条控件子
             * 控件（用户按钮）放行树派发（子控件优先）。 */
            if (pos.y >= 0 && pos.y < barH &&
                xwd_isBarChild(st, XWidget_childAt(top, &pos)))
                return false;
            if (pos.y >= 0 && pos.y < barH)
                XWindow_requestActivate(st->m_window); /* 点条亦移焦。 */
            /* 按钮几何只存在于条带内，条外 hitTest 自然落空。 */
            sc = xwd_hitTest(st, &pos);
            if (xwd_isButtonSc(sc)) {
                if (st->m_armed != sc) {
                    st->m_armed = sc;
                    st->m_hot = sc;
                    xwd_repaintStrip(top);
                }
                XEvent_accept(event);
                return true;
            }
            /* fbdev 双口径残余：边缘带命中内容子控件时放行（上方原生
             * 窗分支已接管全部 zone；此处仅无原生窗且条外贴边命中）。 */
            {
                int zone = xwd_resizeZoneAt(top, &pos, barH);
                if (zone) {
                    XWidget* hitChild = XWidget_childAt(top, &pos);
                    bool childTakes = hitChild && hitChild != (XWidget*)top &&
                                      hitChild != st->m_bar;
                    if (childTakes)
                        return false; /* 边缘命中子控件（fbdev 口径，条内外一致放行）。 */
                    st->m_resizing = true;
                    st->m_resizeMask = zone;
                    st->m_resizeAnchor =
                        XMouseEvent_globalPosition(mouse);
                    st->m_resizeGeometry = XWidget_geometry(top);
                    XWidget_grabMouse(top);
                    xwd_platformGrab(st, true);
                    XEvent_accept(event);
                    return true;
                }
            }
            /* 条内空白区：开始拖拽移动（须显式抓取鼠标——框架对 MOVE
               逐事件重命中，斜向拖出条区即断流，真机教训）。增量锚取全
               局坐标：窗口本地系会随窗口自身移动而平移，按本地增量拖
               曳自指减半（Xvfb 目验实测 +200 指针只走 +100，dx_k=d−
               dx_{k−1} 交替归零）。
               最大化「还原并跟随拖动」两段式（2026-10-11 单击误还原根
               修）：按下只登记待定+抓取鼠标，**不**还原——拖动越
               XWD_MAX_RESTORE_SLOP 才在 MOVE 臂「还原并跟随拖动」（原生
               语义，比例映射续接见彼处注），阈内松开=纯单击不还原，双
               击切换还原归 DBL_CLICK 臂。2026-10-10 版曾「按下即还原」：
               Windows 确实是按住最大化标题栏拖动即还原，但还原时机挂在
               PRESS 上，点击标题栏任意空白处（本意只是激活/准备双击）
               都会意外整窗翻变（用户实测驳回）；改由 MOVE 越阈判定后，
               原生「拖动还原跟手」与「单击不还原」两不误。全屏无标题
               栏可拖，维持禁拖（仅吞事件）。 */
            if (pos.y >= 0 && pos.y < barH) {
                XWindowState wsNow = XWindow_windowState(st->m_window);
                if (wsNow != XWindowState_Maximized &&
                    wsNow != XWindowState_FullScreen) {
                    st->m_dragging = true;
                    st->m_dragLast = XMouseEvent_globalPosition(mouse);
                    xwd_dragGestureBegin(st); /* 探针开工+快照预备（条件
                                               * 不满足整手势走旧路径）。 */
                    /* 节流戳不清零，同改尺寸臂（幻触免役）。 */
                    XWidget_grabMouse(top);
                    xwd_platformGrab(st, true);
                }
                else if (wsNow == XWindowState_Maximized) {
                    /* 最大化：登记待定（锚=全局按压点，供越阈判定；本
                     * 地按压点存档，供越阈还原时抓取点比例映射——还原
                     * 后窗口变小，量纲映射必须用按下时的最大化几何），
                     * 抓取鼠标保证后续 MOVE/RELEASE 不漏（斜向拖出条区
                     * 断流同上）。是否还原全权交给 MOVE 臂。 */
                    st->m_maxRestorePending = true;
                    st->m_maxPressGlobal = XMouseEvent_globalPosition(mouse);
                    st->m_maxPressLocal = pos;
                    XWidget_grabMouse(top);
                    xwd_platformGrab(st, true);
                }
                XEvent_accept(event);
                return true;
            }
            return false; /* 条外非边缘：交控件树。 */
        }
        if (XMouseEvent_button(mouse) == XMouseButton_RightButton) {
            if (pos.y < 0 || pos.y >= barH) return false;
            if (xwd_isBarChild(st, XWidget_childAt(top, &pos)))
                return false;
            xwd_openSystemMenu(st, &pos);
            XEvent_accept(event);
            return true;
        }
        if (pos.y >= 0 && pos.y < barH) {
            if (xwd_isBarChild(st, XWidget_childAt(top, &pos)))
                return false; /* 其余按键落用户按钮：放行。 */
            XEvent_accept(event); /* 条内其余按键吞掉。 */
            return true;
        }
        return false;
    case XEVENT_TYPE_MOUSE_BUTTON_DBL_CLICK: {
        mouse = (XMouseEvent*)event;
        pos = XMouseEvent_position(mouse);
        if (pos.y < 0 || pos.y >= barH) return false;
        /* 双击落在用户按钮上：放行交按钮自身双击语义。 */
        if (xwd_isBarChild(st, XWidget_childAt(top, &pos))) return false;
        /* 双击条内空白区切换最大化/还原（WM 标题栏双击语义）；按钮上
           双击维持无动作。 */
        if (XMouseEvent_button(mouse) == XMouseButton_LeftButton &&
            !xwd_isButtonSc(xwd_hitTest(st, &pos)))
            xwd_toggleMaximize(st);
        XEvent_accept(event);
        return true;
    }
    case XEVENT_TYPE_MOUSE_BUTTON_RELEASE:
        mouse = (XMouseEvent*)event;
        pos = XMouseEvent_position(mouse);
        if (st->m_maxRestorePending) {
            /* 最大化待定内松开=未越阈的纯单击：不还原，仅解除 PRESS
               建立的抓取收尾（单击误还原根修 2026-10-11 的另一半）；
               双击切换还原由 DBL_CLICK 臂在两次释放之间承接。 */
            st->m_maxRestorePending = false;
            XWidget_releaseMouse(top);
            xwd_platformGrab(st, false);
            XEvent_accept(event);
            return true;
        }
#if XGUI_PRESENT_MAX_FPS > 0
        if (st->m_dragging) {
            /* 尾帧必达（限帧零丢失收尾）：限帧闸跳过的移动由本补齐——
               release 自带全局坐标，零新增状态；未跳帧时增量恒 0，
               applyMove 头部空增量早退，幂等零开销。 */
            XPoint rg = XMouseEvent_globalPosition(mouse);
            xwd_applyMove(st, rg.x - st->m_dragLast.x,
                          rg.y - st->m_dragLast.y);
        }
#endif
#if XGUI_RESIZE_REPAINT_MAX_FPS > 0
        if (st->m_resizing) {
            /* 尾帧必达（限帧零丢失收尾）：限帧闸跳过的落地由本补齐——
               release 自带全局坐标，零新增状态；未跳帧时与末次 MOVE 同
               增量（几何恒由按下锚+总位移重算），applyResize 同值早退，
               幂等零开销。 */
            XPoint rg = XMouseEvent_globalPosition(mouse);
            xwd_applyResize(st, rg.x - st->m_resizeAnchor.x,
                            rg.y - st->m_resizeAnchor.y);
        }
#endif
        if (st->m_dragging) {
            st->m_dragging = false;
            XWidget_releaseMouse(top);
            xwd_platformGrab(st, false);
            xwd_clearOutsideWindow(st);
            /* 快照释放 + 真实落定（红线）：整窗 PAINT→paintTree→flush→
               present 收尾——差带账本把拖动期直写可见面的行带补进后台
               缓冲并恢复轮换翻页，条带清扫与快照帧在结算帧收口。 */
            xwd_dragGestureEnd(st, true);
            XEvent_accept(event);
            return true;
        }
        if (st->m_resizing) {
            st->m_resizing = false;
            /* 尾帧挂起几何由松手后的整窗 PAINT present 消费（release 末次
               applyResize 已重挂同值），此处仅恢复立即落窗。 */
            XPlatformNativeWindow_deferGeometry(st->m_window, false);
            XWidget_releaseMouse(top);
            xwd_platformGrab(st, false);
            xwd_clearOutsideWindow(st);
            XEvent_accept(event);
            return true;
        }
        if (st->m_armed) {
            int armed = st->m_armed;
            int sc = xwd_hitTest(st, &pos);
            st->m_armed = 0;
            xwd_repaintStrip(top);
            XEvent_accept(event);
            if (sc == armed) xwd_activateButton(st, armed);
            return true;
        }
        if (pos.y >= 0 && pos.y < barH) {
            /* 无主释放：落条控件子控件必须放行——用户按钮的 press 已
               由树派发，release 不可达会让按钮卡在按住态。 */
            if (xwd_isBarChild(st, XWidget_childAt(top, &pos)))
                return false;
            XEvent_accept(event); /* 条内无主释放吞掉。 */
            return true;
        }
        return false;
    case XEVENT_TYPE_MOUSE_MOVE:
        mouse = (XMouseEvent*)event;
        pos = XMouseEvent_position(mouse);
        if (st->m_resizing) {
            /* 全局坐标口径：增量=距按下点总位移（本地系随窗口移动自
               指，见 PRESS 处注释）。 */
            XPoint g = XMouseEvent_globalPosition(mouse);
#if XGUI_RESIZE_REPAINT_MAX_FPS > 0
            /* 改尺寸限帧整闸（默认 60fps，见 XGuiConfig.h 与本函数
               xwd_resizeThrottleSkip 注）：跳过的中间位移由「按下锚+
               总位移」无状态重算天然合并，RELEASE 补尾帧零丢失。 */
            if (xwd_resizeThrottleSkip(st)) {
                XEvent_accept(event);
                return true;
            }
#endif
            xwd_applyResize(st, g.x - st->m_resizeAnchor.x,
                            g.y - st->m_resizeAnchor.y);
            XEvent_accept(event);
            return true;
        }
        if (st->m_maxRestorePending) {
            /* 最大化待定→拖动越阈判定（单击误还原根修 2026-10-11）：
               阈内维持待定（窗口保持最大化，无任何几何翻变）；越阈才
               真正「还原并跟随拖动」。抓取已于 PRESS 臂建立，此处只做
               状态迁移。 */
            XPoint g = XMouseEvent_globalPosition(mouse);
            int adx = g.x - st->m_maxPressGlobal.x;
            int ady = g.y - st->m_maxPressGlobal.y;
            if (adx < 0) adx = -adx;
            if (ady < 0) ady = -ady;
            if (adx <= XWD_MAX_RESTORE_SLOP && ady <= XWD_MAX_RESTORE_SLOP) {
                XEvent_accept(event);
                return true;
            }
            {
                /* 越阈还原：抓取点比例映射续接（原生语义）。映射分子须
                 * 取**按下时**的本地坐标（存于 m_maxPressLocal）与**还原
                 * 前**的最大化几何——pos 是最大化时的窗口内坐标，还原后
                 * 窗口只有普通宽度，直接复用会量纲不匹配把窗口甩到角落
                 * （用户实测）。原生做法是保持抓取点的相对位置：按下时
                 * 在标题栏的哪个比例处，还原后就落在还原后标题栏的同一
                 * 比例处。故：
                 *   ratio = press.x / 最大化宽度      （0..1）
                 *   目标局部 x = ratio × 还原后宽度
                 *   增量 dx = now.x − (post.x + ratio×post.width)
                 * 纵向同理（条高通常不变，按比例无碍；仍用同一公式保持
                 * 一致）。 */
                XRect pre = XWidget_geometry(top);
                int preW = pre.width > 0 ? pre.width : 1;
                int preH = pre.height > 0 ? pre.height : 1;
                XWidget_showNormal(top);
                xwd_pinBarGeometry(st);
                st->m_maxRestorePending = false;
                st->m_dragging = true;
                xwd_dragGestureBegin(st); /* 须在还原后：探针基准取普通态几何 */
                {
                    XPoint now = XMouseEvent_globalPosition(mouse);
                    XRect post = XWidget_geometry(top);
                    int rx = (st->m_maxPressLocal.x * post.width) / preW;
                    int ry = (st->m_maxPressLocal.y * post.height) / preH;
                    int dx = now.x - (post.x + rx);
                    int dy = now.y - (post.y + ry);
                    if (dx || dy) xwd_applyMove(st, dx, dy);
                    st->m_dragLast = now;
                }
            }
            XEvent_accept(event);
            return true;
        }
        if (st->m_dragging) {
            XPoint g = XMouseEvent_globalPosition(mouse);
#if XGUI_RESIZE_REPAINT_MAX_FPS > 0
            /* 拖拽移动直提限频闸（默认 60fps，用户裁定移动同归手势宏；
               见 xwd_moveThrottleSkip 注）：跳帧时不同步推进 m_dragLast
               （增量逐事件累计，下一放行帧一次搬到位），RELEASE 补尾帧
               零丢失。 */
            if (xwd_moveThrottleSkip(st)) {
                XEvent_accept(event);
                return true;
            }
#endif
            {
                int dx = g.x - st->m_dragLast.x;
                int dy = g.y - st->m_dragLast.y;
                if (xwd_dragTraceOn()) {
                    XRect gb = XWidget_geometry(top);
                    fprintf(stderr,
                            "[drag-trace] global=(%d,%d) last=(%d,%d) "
                            "delta=(%d,%d) geomBefore=(%d,%d %dx%d)\n",
                            g.x, g.y, st->m_dragLast.x, st->m_dragLast.y,
                            dx, dy, gb.x, gb.y, gb.width, gb.height);
                }
                if (dx || dy)
                {
                    xwd_applyMove(st, dx, dy);
                }
                st->m_dragLast = g;
                if (xwd_dragTraceOn()) {
                    XRect ga = XWidget_geometry(top);
                    fprintf(stderr,
                            "[drag-trace] geomAfter=(%d,%d %dx%d)\n",
                            ga.x, ga.y, ga.width, ga.height);
                }
            }
            XEvent_accept(event);
            return true;
        }
        /* 边缘改尺寸光标反馈先于按钮放行：press 臂按桌面 WM 口径让角/
         * 边带恒胜按钮命中，光标必须同口径——悬停进角带（含按钮几何重
         * 叠区）即切尺寸形状，否则 press 是缩放而光标仍是箭头的反馈错
         * 位（真机实测左上/右上角）。CSD 无原生帧，装饰层自补（原生窗
         * 口径；fbdev 无系统光标内部早退）。 */
        xwd_updateEdgeCursor(st, xwd_resizeZoneAt(top, &pos, barH), &pos);
        /* 三分流（MOVE）：移入/移经用户按钮放行，让按钮收到自身 MOVE
         *（按住态跟随/悬停效果）；装饰侧悬停/武装位同步清零防残像。 */
        if (pos.y >= 0 && pos.y < barH &&
            xwd_isBarChild(st, XWidget_childAt(top, &pos))) {
            if (st->m_armed || st->m_hot) {
                st->m_armed = 0;
                st->m_hot = 0;
                xwd_repaintStrip(top);
            }
            return false;
        }
        if (!(XMouseEvent_buttons(mouse) &
              (XMouseButton_LeftButton | XMouseButton_RightButton |
               XMouseButton_MiddleButton))) {
            /* 悬停热跟踪：钮形翻底色；按住后移出钮外解除武装（松开不
               再触发，桌面按钮同语义）。 */
            int hot = pos.y >= 0 && pos.y < barH ? xwd_hitTest(st, &pos) : 0;
            if (!xwd_isButtonSc(hot)) hot = 0;
            if (hot != st->m_hot) {
                st->m_hot = hot;
                xwd_repaintStrip(top);
            }
            if (st->m_armed && st->m_armed != hot) {
                st->m_armed = 0;
                xwd_repaintStrip(top);
            }
        }
        /* 条内移动吞掉，防悬停/滚轮语义漏给条下子控件。 */
        return pos.y >= 0 && pos.y < barH;
    default:
        return false;
    }
}

void XWindowDecoration_handleLeave(XWidget* top)
{
    XWindowDecorationState* st;
    if (!top) return;
    st = xwd_stateFor(top);
    if (st && st->m_hot) {
        st->m_hot = 0;
        xwd_repaintStrip(top);
    }
}

/** @brief 断开装饰状态项与桥接窗口的 windowStateChanged 连接。
 *  @details 注册项摘除时调用：连接随**任一端**析构自动摘除只覆盖"控件
 *           先亡"方向——窗口先亡而控件仍在时，连接项仍挂在已亡窗口的连接
 *           表上（悬垂槽目标）。此处显式断开，补齐释放缺口。 */
static void xwd_releaseStateLink(XWindowDecorationState* st)
{
    if (!st || !st->m_stateLinkWindow) return;
    XObject_disconnect((XObject*)st->m_stateLinkWindow,
                         XSignal(XWindow_windowStateChanged_signal),
                         (XObject*)st->m_top, xwd_windowStateChangedSlot);
    st->m_stateLinkWindow = NULL;
}

void XWindowDecoration_notifyWindowDestroyed(XWindow* win)
{
    int i;
    if (!win) return;
    for (i = 0; i < g_xwdCount; ++i) {
        /* 【悬垂读根修 2026-11-07】命中判据只认 m_window（注册时与
         * m_top->m_windowHandle 同源赋值的权威副本，见 ensureState）。
         * 旧判据 `g_xwdStates[i].m_window == win ||
         * (top && top->m_windowHandle == win)` 的第二个分支会解引用
         * m_top —— 顶层控件可能已先于本窗口消亡（析构未走
         * notifyTopDestroyed 的路径，如 apitest 里栈上构造的
         * XMainWindow 随函数返回失效：ASan stack-use-after-return
         * @ 本函数读 top->m_windowHandle）。m_window 是值拷贝，读它恒
         * 安全；两字段同源赋值 ⇒ 去掉兜底分支不改变任何正常命中语义。 */
        if (g_xwdStates[i].m_window == win) {
            /* 宿主注销清理：本模块创建的默认条随装饰状态一并异步释放
             * （XObject_deleteLater；顶层控件未随窗口一起销毁时条控件
             * 不能残留叠画，已销毁则经析构撤销挂起事件，无双重释放）：
             * 注册表项随即摘除，之后若同顶层重建窗口，ensureBar 会重建
             * 新条。自定义条为借用，条所有权归创建方，此处只随状态丢弃
             * 借用指针。 */
            xwd_dropDefaultBar(&g_xwdStates[i]);
            /* 拖动快照随宿主注销释放（若手势中被销毁）：快照模式未启用
             * 时零开销，探针一并收口。 */
            xwd_dragGestureEnd(&g_xwdStates[i], false);
            /* 断开窗口状态通知连接（窗口先亡方向的悬垂连接补漏）。 */
            xwd_releaseStateLink(&g_xwdStates[i]);
            /* 尾交换摘除（注册表无序，O(1) 删除）。 */
            g_xwdStates[i] = g_xwdStates[g_xwdCount - 1];
            --g_xwdCount;
            return;
        }
    }
}

void XWindowDecoration_notifyTopDestroyed(XWidget* top)
{
    int i;
    if (!top) return;
    for (i = 0; i < g_xwdCount; ++i) {
        if (g_xwdStates[i].m_top == top) {
            /* 控件先于其窗口消亡的摘项路径（VXWidget_deinit 调用，见
               XWindowDecoration_Protected.h）：默认条 deleteLater 契约
               同 notifyWindowDestroyed——子树析构随后撤销挂起事件，无
               双重释放；借用自定义条只随状态丢弃指针。 */
            xwd_dropDefaultBar(&g_xwdStates[i]);
            /* 拖动快照随顶层消亡释放（快照模式未启用时零开销）。 */
            xwd_dragGestureEnd(&g_xwdStates[i], false);
            /* 断开窗口状态通知连接（窗口先亡方向的悬垂连接补漏）。 */
            xwd_releaseStateLink(&g_xwdStates[i]);
            /* 尾交换摘除（注册表无序，O(1) 删除）。 */
            g_xwdStates[i] = g_xwdStates[g_xwdCount - 1];
            --g_xwdCount;
            if (g_xwdCount == 0) {
                /* 全部摘除后释放块并复位，避免峰值容量长期占住；
                 * 置空指针防悬挂（ensureState 按 NULL 重新懒分配）。 */
                XMemory_free(g_xwdStates, XCLASS_DEFAULT_MEMORY_TYPE);
                g_xwdStates = NULL;
                g_xwdCapacity = 0;
            }
            return;
        }
    }
}

void XWindowDecoration_notifyActivation(XWindow* win)
{
    XWidget* top = xwd_topForWindow(win);
    if (top && XWindowDecoration_activeFor(top)) xwd_repaintStrip(top);
}

void XWindowDecoration_notifyAppearanceChanged(XWidget* top)
{
    if (!top) return;
    if (XWindowDecoration_activeFor(top)) xwd_repaintStrip(top);
}

/* ==================== 窗口状态消费（全屏条带抑制 2026-10-23） ==================== */

/** @brief windowStateChanged 信号槽：转派公共通知入口。
 *  @details 接收者=登记装饰状态时的顶层控件（xwd_ensureState 接线）。
 *  两路状态变化同源至此：软件路径（fbdev，XWindow_setWindowStates 尾
 *  部发射）与原生路径（X11 有 WM，WM 属性回写经 XWindow_reportWindow
 *  StateChanged 发射）。args 携带新状态，但槽内改读现值（xwd_host
 *  FullScreen）——信号在途期间状态可能再变，以现值为准防陈旧应用。 */
static void xwd_windowStateChangedSlot(XObject* receiver, XVarList* args)
{
    (void)args;
    if (receiver) XWindowDecoration_notifyWindowState((XWidget*)receiver);
}

bool XWindowDecoration_notifyWindowState(XWidget* top)
{
    XWindowDecorationState* st;
    bool full;
    if (!top || !top->m_isWindow) return false;
    if (!XWindowDecoration_activeFor(top)) return false;
    st = xwd_stateFor(top);
    /* 条未承载（建窗早期）：条显隐无处落地，等 syncWindow→ensureBar
     * 的承载判定（建条分支已按全屏态跳过显形）。 */
    if (!st || !st->m_bar) return false;
    full = xwd_hostFullScreen(top);
    if (full == st->m_fullBarSuppressed) return false; /* 幂等：重复通知同值短路。 */
    st->m_fullBarSuppressed = full;
    /* 手势/待定态先于任何几何·视觉切换终止（xwd_endInteractions 真机
     * 教训同款：几何切换穿越抓取/锚点会把窗口甩飞）；最大化「还原待
     * 定」不在 endInteractions 管辖（其为 PRESS 臂登记态），显式清账
     * 解抓取——全屏翻转后待定锚已失效，残留会让后续 MOVE 误还原。 */
    if (st->m_maxRestorePending) {
        st->m_maxRestorePending = false;
        XWidget_releaseMouse(st->m_top);
        xwd_platformGrab(st, false);
    }
    xwd_endInteractions(st);
    if (full) {
        /* 进全屏：条隐藏（内容铺满整个窗口），卷起态作废（全屏几何
         * 接管，展开基准不再适用；退出全屏按 showNormal/showMaximized
         * 语义恢复，不回卷起）。 */
        st->m_shaded = false;
        XWidget_setVisible(st->m_bar, false);
    } else {
        /* 出全屏：条回归（showNormal→普通形态标题栏；showMaximized→
         * 最大化形态标题栏在），重钉宽度（全屏期宿主宽可能已变）。 */
        XWidget_setVisible(st->m_bar, true);
    }
    xwd_pinBarGeometry(st);
    /* 保留边距重算落账（stripHeight 全屏归零/退出恢复条高）+ 变化整窗
     * update（syncWindow 内边距变化分支）；抑制位/承载判定同函数兜底
     * 刷新，与建窗/flags 变化共用同一收口。 */
    XWindowDecoration_syncWindow(top);
    /* 【同尺寸内容区重排踢 2026-10-24】装饰保留边距是状态应变量（全屏
     * 归零/退出恢复条高），但**几何未变**的状态翻转（最大化↔全屏同面板
     * 几何；X11 无 WM 平台态不落几何）没有 RESIZE 事件——resizeEvent
     * 驱动的顶层自定义布局（XMainWindow xmw_layout、demo 内容区等）
     * 不会重跑，内容区停在旧让位偏移（全屏底条留白/退出顶条叠盖、
     * FullScreen→Maximized 直切后标题栏压品牌条=桌面实机复现 2a）。
     * 此踢放在本函数（条显隐+边距翻转已落地之后）：请求路径
     * （XWidget_setWindowState 直呼）与 WM 回写路径（signal 槽转派，
     * 回写与 WM 几何 ConfigureNotify 先后时序不定）同源收口——任一路
     * 径的翻转都保证布局按新边距至少重解算一次。回放同尺寸 RESIZE 走
     * 既有唯一漏斗（resizeEvent 虚槽→自定义布局→syncBarGeometry 重钉），
     * 布局全链同值幂等；几何真变的翻转此处回放与真实 RESIZE 等价重入，
     * 无害。隐藏窗口跳过（show 分支沿父链激活布局兜底，同
     * LAYOUT_REQUEST 口径；showNormal/showFullScreen 都是先 setState
     * 后 setVisible，进全屏首跳由 show 兜底）。 */
    if (XWidget_isVisible(top)) {
        XResizeEvent replay;
        XSize newSize;
        XSize oldSize;
        XSize_init(&newSize, XWidget_width(top), XWidget_height(top));
        XSize_init(&oldSize, newSize.width, newSize.height);
        XResizeEvent_init(&replay, XEVENT_TYPE_RESIZE, &newSize, &oldSize);
        /* 直投控件事件入口（XWidget_event_base=XObject_event_base）：
           与 XWidget.c 内部 XWidget_sendEvent 同一语义（栈区事件，
           派发后原地复用，绕过 notify 过滤器——重排踢不是输入事件，
           无过滤器消费诉求）。 */
        XWidget_event_base(top, (XEvent*)&replay);
        XClassDeinit(&replay);
    }
    return true;
}

#endif /* XWIDGET_ON && XWINDOW_ON && XSTYLE_ON && XWINDOWEVENT_ON */
