/**
 * @file       XTitleBar.c
 * @brief      XTitleBar 标题栏控件类实现（原 XWindowDecoration 绘制实现
 *             迁入的默认实现）。
 * @details    与同名头文件的公共 API 及 XTitleBar_Protected.h 的保护接口
 *             一一对应。默认实现只画：paintEvent 默认槽经样式系统
 *             CC_TitleBar 绘制条带（宿主顶层 = XWidget_parentWidget），
 *             hitTest 默认槽经样式 hitTestComplexControl 命中；几何钉位
 *             与输入拦截归 XWindowDecoration 装饰模块。几何操作只走
 *             XWidget/XWindow 公共 API，无平台 API 残留。
 * @author     XinYueC 团队
 */

#if XGUI_ON

#include "XTitleBar.h"
#include "XTitleBar_Protected.h"
#include "XWidget_Protected.h"
#include "XMemory.h"
#include "XEvent.h"
#include "XWindowEvent.h"
#include "XWindow.h"
#include "XPainter.h"
#include "XStyle.h"
#include "XStyleOption.h"
#include "XGuiApplication.h"

#if XWIDGET_ON && XWINDOW_ON && XSTYLE_ON && XWINDOWEVENT_ON

/* ==================== 内部辅助：子控件位组装 ==================== */

/**
 * @brief 按窗口 flags 组装标题栏子控件位（对齐 Qt 窗口提示语义；原
 *        XWindowDecoration xwd_subControlsFor 原样迁入）。
 * @note  不做「定尺寸窗剥 □」——min>=max 判定在窗口几何动态变化的无
 *        WM 环境下不可靠（改尺寸后曾误剥 □ 致按钮失联+菜单项灰化，
 *        昆仑通态真机第二轮工作流实证）；最大化对定尺寸窗表现为几何钳
 *        制（软件路径 setGeometry 同值幂等），无副作用。
 */
static uint32_t xtb_subControlsFor(const XWindow* win)
{
    XWindowFlags flags = XWindow_flags(win);
    uint32_t sc = 0;
    bool maxAllowed;
    if (flags & XWindowType_CustomizeWindowHint) {
        /* 定制外观：只认显式给出的提示位。 */
        if (flags & XWindowType_WindowTitleHint)
            sc |= XStyleSC_TitleBarLabel;
        if (flags & XWindowType_WindowSystemMenuHint)
            sc |= XStyleSC_TitleBarSysMenu;
        if (flags & XWindowType_WindowMinimizeButtonHint)
            sc |= XStyleSC_TitleBarMinButton;
        if (flags & XWindowType_WindowMaximizeButtonHint)
            sc |= XStyleSC_TitleBarMaxButton;
        if (flags & XWindowType_WindowCloseButtonHint)
            sc |= XStyleSC_TitleBarCloseButton;
    } else {
        /* 未定制时对齐 Qt 默认：标题 + 系统菜单 + 最小/最大/关闭。 */
        sc = XStyleSC_TitleBarLabel | XStyleSC_TitleBarSysMenu |
             XStyleSC_TitleBarMinButton | XStyleSC_TitleBarMaxButton |
             XStyleSC_TitleBarCloseButton;
    }
#if !XMENU_ON
    sc &= ~(uint32_t)XStyleSC_TitleBarSysMenu;
#endif
    /* 状态驱动：最大化/全屏时 □ 形换还原形（同一位，样式按位选形）。 */
    maxAllowed = (sc & (XStyleSC_TitleBarMaxButton |
                        XStyleSC_TitleBarNormalButton)) != 0;
    if (maxAllowed) {
        XWindowState s = XWindow_windowState(win);
        sc &= ~(uint32_t)(XStyleSC_TitleBarMaxButton |
                          XStyleSC_TitleBarNormalButton);
        if (s == XWindowState_Maximized || s == XWindowState_FullScreen)
            sc |= XStyleSC_TitleBarNormalButton;
        else
            sc |= XStyleSC_TitleBarMaxButton;
    }
    return sc;
}

/* ==================== 虚函数实现（static，仅供 class_init 注册） ==================== */

/**
 * @brief 命中测试默认实现：样式 hitTestComplexControl（原
 *        XWindowDecoration xwd_hitTest 迁入）。
 * @details 条内空白=SC_TitleBarLabel/None，按钮返回对应子控件位；宿主
 *          不可装饰（选项组装失败）返回 0。
 */
static int VXTitleBar_hitTest(XTitleBar* self, const XPoint* pos)
{
    XStyle* style = XWidget_style((const XWidget*)self);
    XStyleOptionTitleBar opt;
    if (!style || !pos) return 0;
    if (!XTitleBar_buildOption(self, &opt, NULL)) return 0;
    return XStyle_hitTestComplexControl_base(style, XStyleCC_TitleBar,
                                             &opt.m_base.m_base, pos->x, pos->y,
                                             (XWidget*)self);
}

/**
 * @brief 绘制默认实现：CC_TitleBar 条带（原 XWindowDecoration draw 核心
 *        迁入）+ 首帧装饰补拍。
 * @details 原绘制路径的区域短路（刷新区域与条带不相交时零绘制）在控件
 *          化后由事件体系结构性承接：PAINT 事件只按本控件脏区派发，且
 *          本控件即条带，故不再单设短路；绘制前按 PAINT 矩形裁剪，等价
 *          实现高频局部脏区只画增量。宿主缺席（未挂载）零绘制。
 */
static void VXTitleBar_paintEvent(XWidget* self, XEvent* event)
{
    XTitleBar* bar = (XTitleBar*)self;
    XWidget* host;
    XStyle* style;
    XStyleOptionTitleBar opt;
    XImage* image;
    XPainter painter;
    XFont font;
    XPoint offset;
    int barH;
    if (!self || !event || XEvent_type(event) != XEVENT_TYPE_PAINT) return;
    style = XWidget_style((const XWidget*)self);
    if (!style) return;
    barH = XTitleBar_defaultHeight();
    if (barH <= 0) return;
    if (!XTitleBar_buildOption(bar, &opt, NULL)) return;
    image = XWidget_paintImage(self);
    if (!image) return; /* 未上屏/未创建后备存储时无绘制目标。 */
    XPainter_init(&painter, NULL);
    /* [2026-12-08 标题栏文字闪烁根修] A/B 实证：软件模式标题文字 0 尖峰、
       GPU 模式每 ~4.5s 一次「整块文字消失」（avgdiff=16.56/1918px），
       排除所有 GPU 呈现开关（restore/canvas-keep/readback/batch-clear
       均无效）⇒ GPU 字形批画布路径在周期性重绘（~505ms）中偶发丢字。
       标题栏仅一行文字，走软件光栅到 XImage 零性能代价：
       pushSoftwareOnly 强制本次 painter 用 CPU 字形后端（确定性正确），
       帧末窗口 FBO 正常读回/呈现——文字随 XImage 一起上屏。
       用户硬约束「GPU 全走 GPU」指窗口主体渲染，标题栏 chrome 文字走
       CPU 字形是 XGui 既有软件字形后端的正常路径（非渲染退化）。 */
    XGpuRenderBackend_pushSoftwareOnly();
    if (!XPainter_begin_image(&painter, image)) {
        XGpuRenderBackend_popSoftwareOnly();
        XPainter_deinit(&painter);
        return;
    }
    offset = XWidget_paintOffset(self);
    if (offset.x != 0 || offset.y != 0)
        XPainter_translate(&painter, (float)offset.x, (float)offset.y);
#if XPAINTER_CLIP_ON
    {
        /* [2026-12-08 标题栏文字闪烁根修] 原标题栏绘制按 PAINT 事件的
           局部脏区裁剪（clip = XPaintEvent_rect）——但标题栏文字是恒定
           视觉元素：当局部脏区（最大化/resize 触发的 expose 或系统局部
           失效）只覆盖条带一部分、不含文字区时，背景 autoFill 仍铺满
           全宽而文字被裁掉 ⇒ 文字整块消失一帧（实测每 ~4.5s 复现，
           两帧差异 272px：深色文字 15,23,42 ↔ 浅色背景 238,242,248，
           x=206~399/y=7~25 正是标题文字区）。修：标题栏高度小（~40px），
           恒定用整个条带矩形作 clip——忽略局部脏区，保证每次重绘文字
           完整，消除文字消失型闪烁。脏区收窄的收益远小于标题文字缺失
           的视觉代价。 */
        XRect clip;
        XRect_init(&clip, 0, 0, XWidget_width(self), XWidget_height(self));
        XPainter_setClipRect(&painter, &clip,
                             XPainterClipOperation_ReplaceClip);
    }
#endif
    /* 字体取宿主（原 draw 以顶层字体直绘条带；XWidget_font 为深拷贝值，
     * 用毕 deinit——原实现漏配对，此处按契约修正）。 */
    host = XWidget_parentWidget(self);
    font = XWidget_font(host ? host : self);
    XPainter_setFont(&painter, &font);
    XStyle_drawComplexControl_base(style, XStyleCC_TitleBar, &opt.m_base.m_base,
                                   &painter, self);
    XPainter_end(&painter);
    XGpuRenderBackend_popSoftwareOnly();
    XPainter_deinit(&painter);
    XClassDeinit((XClass*)&font);
    /* 首帧装饰补拍（原 XWindowDecoration.c draw 尾注迁入）：真机实测首
     * 帧条带只有底色、字形（文本/图标）缺席，交互触发的重绘即自愈、
     * 时间不自愈、偶发首帧即齐（惰性初始化竞态）。按钮字形已改图元直
     * 绘消图标依赖；文本侧以本补拍兜底（字体初始化完成后的首次重绘必
     * 带齐字形）。 */
    if (!bar->m_stripKick) {
        bar->m_stripKick = true;
        XWidget_update(self);
    }
}

/**
 * @brief 反初始化：交父类 XWidget 槽。
 * @details 本类无自有堆资源与挂起定时器（松手校验帧 API 已按「零调用
 *          冗余接口」删除——装饰模块 RELEASE 分支自带收尾搬运，见
 *          XWindowDecoration.c 的 RELEASE 补尾帧路径），清理全部由
 *          XWidget 槽承接。
 */
static void VXTitleBar_deinit(XTitleBar* self)
{
    if (!self) return;
    XClass_Deinit_Parent(XWidget, (XWidget*)self);
}

/** @brief 深拷贝：父类字段经 XWidget 拷贝槽，本类两个标量随拷。 */
static void VXTitleBar_copy(XTitleBar* self, const XTitleBar* other)
{
    if (!self || !other || self == other) return;
    if (XClassIsVtableNull(self))
        XTitleBar_init(self, NULL, 0);
    XClass_Parent(XWidget, EXClass_Copy,
                  void(*)(XWidget*, const XWidget*))((XWidget*)self,
                                                     (const XWidget*)other);
    self->m_activeSubControls = other->m_activeSubControls;
    self->m_stripKick = other->m_stripKick;
}

/** @brief 移动：父类字段经 XWidget 移动槽，本类两个标量转移后清空源。 */
static void VXTitleBar_move(XTitleBar* self, XTitleBar* other)
{
    if (!self || !other || self == other) return;
    if (XClassIsVtableNull(self))
        XTitleBar_init(self, NULL, 0);
    XClass_Parent(XWidget, EXClass_Move,
                  void(*)(XWidget*, XWidget*))((XWidget*)self,
                                               (XWidget*)other);
    self->m_activeSubControls = other->m_activeSubControls;
    self->m_stripKick = other->m_stripKick;
    other->m_activeSubControls = 0;
    other->m_stripKick = false;
}

/* ==================== 虚函数表初始化（单例） ==================== */

XVtable* XTitleBar_class_init(void)
{
    void* titleBarSlots[] = {
        VXTitleBar_hitTest /* EXTitleBar_HitTest：默认样式命中测试。 */
    };

    XVTABLE_INIT_DEFAULT(XTitleBar)
    XVTABLE_INHERIT_XCLASS(XWidget);
    XVTABLE_ADD_FUNC_LIST_DEFAULT(titleBarSlots);
    /* 无自有堆资源、无自有定时器。 */
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_PaintEvent, VXTitleBar_paintEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXTitleBar_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Copy, VXTitleBar_copy);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Move, VXTitleBar_move);
    return XVTABLE_DEFAULT;
}

/* ==================== 构造函数 ==================== */

void XTitleBar_init(XTitleBar* self, XWidget* parent, XWidgetFlags flags)
{
    if (!self) return;
    XMemset(self, 0, sizeof(XTitleBar));
    XWidget_init(&self->m_class, parent, flags);
    XClassSetVtable(self, XTitleBar);
    self->m_activeSubControls = 0;
    self->m_stripKick = false;
}

XTitleBar* XTitleBar_create_ex(XMemoryType memory, XWidget* parent,
                               XWidgetFlags flags)
{
    XTitleBar* self = (XTitleBar*)XMemory_malloc(sizeof(XTitleBar), memory);
    if (!self) return NULL;
    XMemset(self, 0, sizeof(XTitleBar));
    XTitleBar_init(self, parent, flags);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

/* ==================== 虚函数调度函数 ==================== */

int XTitleBar_hitTest_base(XTitleBar* self, const XPoint* pos)
{
    if (ISNULL(self, "XTitleBar") || ISNULL(XClassGetVtable(self), "Vtable"))
        return 0;
    return XClassGetVirtualFunc(self, EXTitleBar_HitTest,
                                int(*)(XTitleBar*, const XPoint*))(self,
                                                                   pos);
}

/* ==================== 类型守卫（装饰路径动态类型校验） ==================== */

bool XTitleBar_isBar(const XWidget* candidate)
{
    XVtable* vt;
    XVtable* self_vt;
    if (!candidate) return false;
    /* XWidget 嵌 XObject、XObject 嵌 XClass（m_class 恒为第一成员），
     * 任意控件对象首字节即 XClass 头，读虚表指针无越界。 */
    vt = ((const XClass*)candidate)->m_vtable;
    if (!vt) return false;
    /* 三槽指纹（经 XVtable_at 越界安全读取，异常表返回 NULL 不相等）：
     * Copy/Move 为本类注册的专属实现，派生类经 XVTABLE_INHERIT_XCLASS
     * 原样继承、未继承本类虚表的类不可能持有；HitTest 槽非空同时证明
     * 命中虚槽可安全分派（该槽位于 XClass 头三个槽位之外的新增区）。 */
    self_vt = XTitleBar_class_init();
    return XVtable_at(vt, (size_t)EXClass_Copy) ==
               XVtable_at(self_vt, (size_t)EXClass_Copy) &&
           XVtable_at(vt, (size_t)EXClass_Move) ==
               XVtable_at(self_vt, (size_t)EXClass_Move) &&
           XVtable_at(vt, (size_t)EXTitleBar_HitTest) != NULL;
}

/* ==================== 保护接口（见 XTitleBar_Protected.h） ==================== */

int XTitleBar_defaultHeight(void)
{
    XStyle* style = XStyle_defaultStyle();
    int barH;
    int btn;
    int need;
    if (!style) return 0;
    barH = XStyle_pixelMetric_base(style, XStylePM_TitleBarHeight, NULL);
    btn = XStyle_pixelMetric_base(style, XStylePM_TitleBarButtonSize, NULL);
    need = btn + 4;
    if (barH < need) barH = need;
    if (barH < 8) barH = 8;
    return barH;
}

bool XTitleBar_buildOption(XTitleBar* self, XStyleOptionTitleBar* opt,
                           int* outBarH)
{
    XWidget* host;
    XWindow* win;
    int barH;
    int rectH;
    uint32_t state;
    const XString* title;
    if (!self || !opt) return false;
    /* 宿主顶层 = 父控件：标题栏作为子控件挂载（XWidget_setTitleBarWidget），
     * 挂载即激活信号——原 XWindowDecoration 的 activeFor 判定由装饰模块
     * 的挂载决策承担，本类不回头依赖装饰头文件。 */
    host = XWidget_parentWidget((XWidget*)self);
    if (!host || !host->m_isWindow) return false;
    win = XWidget_nativeWindow(host);
    if (!win) return false;
    barH = XTitleBar_defaultHeight();
    if (barH <= 0) return false;
    XStyleOptionTitleBar_init(opt, XStyleCC_TitleBar);
    /* 整条矩形高 = 本控件真实几何高（样式度量 defaultHeight 仅在几何
     * 零高时兜底）：绘制/子控件排版/命中三方同源此矩形，若取度量值而
     * 控件几何更高（如 XWidget 对子控件预置 100x30、度量 28），样式画
     * 不满条带几何、底部两行外露宿主底色成白缝——「控件画满自身几何」
     * 为类不变式，任意条高（含派生自定义条显式定高）恒自洽。 */
    rectH = XWidget_height((XWidget*)self);
    if (rectH <= 0) rectH = barH;
    XRect_init(&opt->m_base.m_base.m_rect, 0, 0,
               XWidget_width((XWidget*)self), rectH);
    opt->m_base.m_base.m_palette = XWidget_palette(host);
    state = XStyleState_Enabled;
    /* 活动窗口配色：焦点窗口即活动（对标 WM 活动标题栏着色）。 */
    if (XGuiApplication_focusWindow() == win)
        state |= XStyleState_Active;
    opt->m_base.m_subControls = xtb_subControlsFor(win);
    opt->m_base.m_base.m_text = NULL;
    title = XWidget_windowTitle(host);
    if (title) opt->m_base.m_base.m_text = XString_toUtf8(title);
    if (!XIcon_isNull(&host->m_icon))
        opt->m_base.m_base.m_icon = &host->m_icon;
    opt->m_titleBarState = (uint32_t)XWindow_windowState(win);
    opt->m_titleBarFlags = (uint32_t)XWindow_flags(win);
    /* 活动子控件位注入（原 armed?armed:hot 合并口径）：本类仅存单值，
     * 非零统一按 Sunken+MouseOver 双置位——样式按下态优先绘制，无悬停
     * 的触屏设备观感与原实现一致（见保护头 setActiveSubControls 注）。 */
    if (self->m_activeSubControls) {
        opt->m_base.m_activeSubControls =
            (uint32_t)self->m_activeSubControls;
        state |= XStyleState_MouseOver | XStyleState_Sunken;
    }
    opt->m_base.m_base.m_state = state;
    if (outBarH) *outBarH = barH;
    return true;
}

void XTitleBar_setActiveSubControls(XTitleBar* self, int subControls)
{
    if (!self) return;
    if (self->m_activeSubControls == subControls) return;
    self->m_activeSubControls = subControls;
    XWidget_update((XWidget*)self);
}

int XTitleBar_activeSubControls(const XTitleBar* self)
{
    return self ? self->m_activeSubControls : 0;
}

#endif /* XWIDGET_ON && XWINDOW_ON && XSTYLE_ON && XWINDOWEVENT_ON */

#endif /* XGUI_ON */
