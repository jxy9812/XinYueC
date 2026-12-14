/******************************************************************************
 * @file       XWidget.c
 * @brief      XWidget 控件基类实现（对标 Qt 6.8 QWidget 的嵌入式 API）。
 * @details    本文件实现 XWidget 已覆盖行为的 Qt 6.8 语义，逐一与 Qt 6.8
 *             qwidget.cpp / qwidget_p.h / qwidgetwindow.cpp 对齐：
 *              - 生命周期与属性：XObject 继承、控件属性位集（XWidgetAttribute
 *                与 Qt 数值一致）、窗口标志/类型（复用 XWindowFlags/XWindowType）；
 *              - 几何体系：pos/size/rect/geometry/frameGeometry/normalGeometry、
 *                move/resize/setGeometry/setFixedSize，尺寸按最小/最大约束
 *                钳位（上限 XWIDGET_MAX_SIZE=16777215，与 Qt QWINDOWSIZE_MAX
 *                一致），变化时派发 move/resize 事件；
 *              - 尺寸约束与提示：minimumSize/maximumSize/baseSize/
 *                sizeIncrement/sizeHint/minimumSizeHint 与 XWidgetSizePolicy
 *                （对标 QSizePolicy：4 位策略、5 位控件类型编码、双向拉伸、
 *                heightForWidth/widthForHeight/retainSizeWhenHidden）；
 *              - 控件树：setParent 走 XObject 父子登记，childAt 按子控件
 *                矩形逆序命中测试递归查找，mapToGlobal/mapFromGlobal 沿
 *                父链累加并在顶层桥接窗口存在时以 XWindow_mapToGlobal 为准；
 *              - 可见性与窗口状态：setVisible/show/hide 维护
 *                m_explicitShow/m_visible（生效可见状态含父链），顶层控件
 *                惰性创建内部 XWidgetWindow（XWindow 子类）并同步标题/图标/
 *                文件路径/透明度/模态/几何/光标，首次显示发送 SHOW 事件，
 *                隐藏发送 HIDE 事件并向子控件传播；
 *              - 焦点：模块静态 g_focusWidget 保存焦点控件，setFocusReason
 *                先发 FOCUS_OUT 再登记应用焦点（XGuiApplication_setFocusWindow
 *                与 XApplication_setFocusWidget 联动）后发 FOCUS_IN；
 *              - 绘制闭环：update/updateRect/updateRegion 把区域折算到顶层
 *                控件脏区（XWidget_paintOffset 平移量）并投递 PAINT，
 *                repaint 同步驱动 XWidget_flushBackingStore；flushBackingStore
 *                确保 XBackingStore 存在后 beginPaint(region) -> 顶层 paintEvent
 *                递归子控件（区域逐层裁剪）-> endPaint -> flush 上屏 ->
 *                完成区域确认并保留绘制期间新增脏区，默认 paintEvent 按
 *                autoFillBackground 填充 XPaletteColorRole_Window 底色；
 *              - 事件分派：XWidget_event_base 继承自 XObject（宏复用
 *                XObject_event_base），经虚表 EXObject_Event 进入
 *                VXWidget_event；VXWidget_event 按 XEventType 分派到 25 个
 *                事件虚函数槽（paintEvent/resizeEvent/moveEvent/closeEvent/
 *                focusInEvent/focusOutEvent/enterEvent/leaveEvent/keyPressEvent/
 *                keyReleaseEvent/inputMethodEvent/dragEnterEvent/dragMoveEvent/
 *                dragLeaveEvent/dropEvent/mousePressEvent/mouseReleaseEvent/
 *                mouseDoubleClickEvent/mouseMoveEvent/wheelEvent/showEvent/
 *                hideEvent/changeEvent），未识别事件回退 XObject 默认
 *                Event 实现；
 *                鼠标/滚轮/进入事件经 XWidget_childAt 命中测试改写局部坐标
 *                后投递，未接受事件可沿父链冒泡（位置逐层换算）。
 *             本模块不依赖任何平台 API；窗口/后备存储/平台差异全部由
 *             XWindow/XBackingStore 与 Drive 后端隔离，嵌入式可用。
 * @note       模块总开关 XWIDGET_ON 定义于 XGuiConfig.h；置 0 时本文件
 *             实现体整体裁剪。依赖子开关 XWINDOW_ON / XGUIAPPLICATION_ON /
 *             XAPPLICATION_ON / XCURSOR_ON / XBACKINGSTORE_ON，关闭时对应
 *             接口按头文件回退语义退化为空实现或空指针，保证可裁剪编译。
 * @author     XinYueC 团队
 ******************************************************************************/
#include "XGuiConfig.h"
#if XGUI_ON

#include <stdio.h>
#include <string.h> /* strncmp：_q_platform_ 动态属性前缀判定（对标 Qt qstrncmp） */
#include <math.h> /* DPR 逻辑↔设备矩形映射的 floorf（XBackingStore.c 同款） */
#include "XWidget.h"
#include "XMemory.h"
/* 场景图代理回读 / 原生窗口嵌入容器（2026-11-23）：
 * 仅本 .c 内部 include 完整类型，公共头 XWidget.h 只前向声明，避免头文件互含。 */
#include "XVariant.h"
#include "XString.h"
#if XPAINTER_PATH_ON
#include "XGraphicsProxyWidget.h" /* 控件析构时反通知代理清悬空回指（自愈）。 */
#endif /* XPAINTER_PATH_ON */
#if XWINDOW_ON
#include "XWindowContainer.h"
#endif /* XWINDOW_ON */

#include "XAlgorithm.h"
#include "XWidget_Protected.h"
#include "XGestureEvent.h"   /* [减负对齐 QTouchEvent 2026-10-29] 手势事件载荷。 */
#include "XGestureRecognizer.h" /* 手势识别器订阅与帧投递。 */
/* XGestureRecognizer_nowMs（int64_t 手势时钟）为保护接口，按约束必须显式
 * include，不得依赖传递——缺声明时 C99 隐式声明按 int 截断返回值。 */
#include "XGestureRecognizer_Protected.h"
#include "XVector.h"           /* 手势识别器列表容器。 */
#include "XAction.h"           /* 动作列表族（对标 QWidget actions/addAction）。 */
#include "XShortcut.h"
#include "XVarList.h"
/* ShortcutOverride 询问接收侧（对标 QLineEdit/QPlainTextEdit::event 的
 * ShortcutOverride 分支）：行编辑/多行编辑壳头文件仅供下方取编辑控制器与
 * 转交判定用，不扩任何契约头（XEVENT_TYPE_SHORTCUT_OVERRIDE 见
 * XEventType.h:49，早已定义）。 */
#if XLINEEDIT_ON && XLINECONTROL_ON
#include "XLineEdit.h"
#endif /* XLINEEDIT_ON && XLINECONTROL_ON */
#if XTEXTCONTROL_ON && XPLAINTEXTEDIT_ON
#include "XPlainTextEdit.h"
#endif /* XTEXTCONTROL_ON && XPLAINTEXTEDIT_ON */
#if XByteArray_ON
#include "XByteArray.h"
#endif /* XByteArray_ON */
#include "XStringUtils.h"
#include "XHoverEvent.h" /* 悬停事件族（HoverEnter/Leave/Move）：指针移动的
                          * WA_Hover 父链扇出与顶层 LEAVE 伴生事件。
                          * 不随 XWINDOWEVENT_ON 裁剪——桥接窗口的 LEAVE
                          * 分支（VXWidgetWindow_event）恒编译。 */
#if XSCREEN_ON
#include "XScreen.h"      /* 屏幕归属（对标 QWidget::screen 的主屏幕回落）。 */
#endif /* XSCREEN_ON */
#if XWINDOWEVENT_ON
#include "XWindowEvent.h"
#if XWINDOWSYSTEMINTERFACE_ON && XWINDOW_ON && XWINDOWEVENT_ON
#include "XWindowSystemInterface.h"
#endif
#include "XWindowRotation.h" /* 内容旋转换算（mapToGlobal/mapFromGlobal 偏移链）。 */
#endif /* XWINDOWEVENT_ON */
#include "XGuiApplication.h"
#if XSTYLEHINTS_ON && XGUIAPPLICATION_ON
#include "XStyleHints.h"        /* 长按间隔 mousePressAndHoldInterval 读取
                                   （手势参数模式对标 XLineEdit.c 参数读取） */
#endif /* XSTYLEHINTS_ON && XGUIAPPLICATION_ON */
#if XINPUTMETHOD_ON
#include "XInputMethod.h"       /* setInputMethodHints → 输入法 update 刷 hints 缓存 */
#endif
#include "XImage.h"
#include "XToolTip.h"       /* hover → XToolTip_showText（工具提示链）。 */
#include "XWhatsThis.h"     /* What's This 帮助模式（§B13：模式/浮层）。 */
#include "XWhatsThisEvent.h" /* XHelpEvent 载荷探测（裸事件降级）。 */
#include "XPlatformIntegration.h" /* show() 平台默认窗口态查询。 */
#include "XPixmap.h"            /* setMask_2 位图 → 区域遮罩转换（XPixmap_toImage）。 */
#include "XBitmap.h"            /* setMask_2 单色位图入参（XBitmap 继承 XPixmap）。 */
#include "XPainter.h"
#include "XPaintDevice.h"
#include "XCoreApplication.h"
#include "XBackingStore.h"
#include "XPlatformBackingStore.h"
#include "XWindowDecoration.h"
/* XWindow_setCsdFrameSuppressed 原型（createWindow/setWindowFlags 的 CSD
   抑制位预置两处调用）：保护接口按约束必须显式 include，不得依赖传递。 */
#include "XWindow_Protected.h"
/* XWindowDecoration_notifyTopDestroyed 原型（VXWidget_deinit 装饰注册表
   摘项）：同为保护接口，显式 include。 */
#include "XWindowDecoration_Protected.h"
/* XSystem_environment 原型（本文件 GPU present 模式与脏区回退两处调用）；
   缺原型时 MSVC 隐式声明 int 返回，Win64 下指针截断（C4047）。 */
#include "XSystem.h"
#include "XDateTime.h"        /* present 限频计时：单调毫秒（约束文档时间源规则） */
#include "XPrintf.h"          /* [wprof] flush per-leg profiling summary line */
#if defined(__GLIBC__) && defined(__linux__)
#include <execinfo.h>         /* [rprof] 大失效 backtrace 归因（诊断门控） */
/* backtrace/backtrace_symbols 是 glibc 专有，MSVC 下无声明亦无定义：
   include 与下方发射处必须共用此开关，否则隐式声明过编译、链接期 LNK2019。 */
#define XWIDGET_HAVE_BACKTRACE 1
#endif
#include "XStyle.h"           /* XStyle_invalidateStyleSheetRenderCache（setStyleSheet 缓存失效联动，deferred#4） */
#if XSTYLE_ON
#include "XCssStyleSheet.h"   /* qproperty-* 声明结构与解析（setStyleSheet 应用链的动态属性写入） */
#include "XVariant.h"         /* XVariant_data/create_int64（qproperty 值承载与已应用账本） */
#endif /* XSTYLE_ON */

/* TEMP：paintTree 派发 paintEvent 时的上屏目标图像（表面裁剪限定用）。 */
static XImage* g_paintTargetImage;
/* [wprof] frame-chain stamps (XGPU_W_FRAME_PROF=1, fourth round): the
   per-frame 60ms gap sits outside flushBackingStore (third round: flush
   6.5ms vs frame 73.9ms), inside update -> event loop -> PAINT dispatch.
   Threaded through XWidget_addDirtyRegion (early in this file, hence the
   forward decl and gate mirror), the PAINT case of the top-level event
   switch, and the flush entry/exit. */
static int xwidget_wprofOn;                /**< gate mirror for early hooks. */
static int xwidget_wprof_gate(void);
static void xwidget_wprof_add(int slot, int64_t startNs);
static int64_t xwidget_wprofFrameStartNs;  /**< first dirty-enqueue of frame. */
static int64_t xwidget_wprofPaintDispNs;   /**< PAINT dispatch stamp. */
static int64_t xwidget_wprofFlushEndNs;    /**< previous flush exit stamp. */
/* frame-chain slot ids: defined here because the addDirtyRegion hook and
   the PAINT dispatch case run textually before the wprof block below */
#define XW_WPROF_SEG_FR 15
#define XW_WPROF_SEG_GAP 16
#define XW_WPROF_SEG_DISP 17
#define XW_WPROF_SEG_PEV 18
static bool xwidget_flushFullFallbackRequested(void);
static bool xwidget_flushBboxMergeRequested(void);
static bool xwidget_dirtyVisibleClipDisabled(void);

#if XPLATFORMINTEGRATION_ON && XGPU_ON
#include "XGpuRenderBackend.h"
#endif /* XPLATFORMINTEGRATION_ON && XGPU_ON */
#if XLAYOUT_ON
#include "XLayout.h"
#include "XLayout_Internal.h"
#endif /* XLAYOUT_ON */
#if XAPPLICATION_ON && XGUIAPPLICATION_ON
#include "XApplication.h"
#endif /* XAPPLICATION_ON */
#if XWINDOW_ON && XACCESSIBLE_ON
#include "XPlatformAccessibility.h"
#endif /* XWINDOW_ON && XACCESSIBLE_ON */
#if XCURSOR_ON
#include "XCursor.h"
#endif /* XCURSOR_ON */
#include "XGraphicsEffect.h"

/* 插桩计数器前置声明（2026-10-05 判据E战役代为解除构建阻塞）：定义在本文件
 * 尾部 XWidget_flushBackingStore 之前（volatile unsigned long，仅递增不改行为），
 * 首次使用点在 VXWidgetWindow_event 的 EXPOSE 分支（约 2933 行），C 要求先声明
 * 后使用。归属插桩战役所有，此处仅声明前置、语义中立。 */
extern volatile unsigned long g_exposeEvtCount;
volatile unsigned long g_postPaintCount;
extern volatile unsigned long g_exposeEvtCount;
volatile unsigned long g_postPaintCount;
volatile unsigned long g_flushBsCount;

/* [绘制期标脏抑制 2026-10-25] 顶层 flush 派发 paintTree 期间置 1：
 * 期间由 paintEvent 内部触发的 update()/repaint() 只并入脏区、不重投
 * PAINT 事件。没有这道门时「paint → setText → update → postPaint →
 * paint」自激成环：安卓真机打开下拉框（大面积重绘放大命中率）即卡死，
 * 原生栈自旋在 XBTree_SpinLL（定时器红黑树左旋，限频重投反复插定时器）。
 * 脏区由 XWidget_flushBackingStore 尾部的「保留绘制期间脏区并重投」
 * 收口，不会丢更新。 */
static int g_paintDispatching = 0;

/* [绘制期正在派发 paintEvent 的控件 2026-11-08] paintTree 在调用某控件的
 * paintEvent 前后置位/复原（同帧嵌套时栈式保存）。用途=判定绘制期标脏的
 * 归属：若标脏方是该控件的**严格后代**，则 paintTree 先父后子，它本帧稍后
 * 仍会以新状态重画（伪脏）；其余情形（自己改自己 / 兄弟改兄弟 / 祖先链
 * 之外）一律按「像素可能已陈旧」保守处理，见 addDirtyRegion 的抑制分支与
 * g_paintCoveredDirty 注。 */
static const XWidget* g_paintDispatchWidget = NULL;

/* [effect 源提示继承 2026-11-17 / fxhints] paintTree 派发某控件 paintEvent
 * 期间置为该控件的 m_paintHints（0=不干预），派发返回即复原（同帧嵌套
 * 派发栈式保存）。消费方：
 *   ① 框架自有绘制器（XWidget_drawContentCached 的缓存绘制器）经
 *      XWidget_applyPaintHints 逐位应用；
 *   ② 控件自建绘制器经 XWidget_currentPaintHints 取值后同一助手应用
 *      （Qt 无 QWidget 级提示，控件在 paintEvent 内就地设定——本环境
 *      变量把"声明集合"变成绘制期可读事实，控件无需自存副本）；
 *   ③ 效果控件源取源：XGraphicsEffect_drawWidget 读 m_paintHints 填
 *      ctx->m_renderHints（与图形项源 qgraphicsitem.cpp:11114 同口径）。
 * 不用线程局部：XGui 的绘制闭环单线程（paintTree 同步派发），与
 * g_paintDispatchWidget/g_paintTargetImage 同款全局。 */
static uint32_t g_paintHints = 0u;

/* [绘制期抑制的重投计数 2026-10-26 回归根修] 上游 2026-10-25 的绘制期
 * 抑制门与 flush 尾部的重投条件互相抵消，导致绘制期产生的脏区**永久
 * 丢失**：addDirtyRegion 抑制路径先把 PendingUpdate 置真才 return，而
 * flush 尾部以「!alreadyPending」为重投前提——该位刚被抑制路径置真，
 * 条件永不成立，脏区滞留 m_dirty 却不再派发 PAINT。
 * 真机症状（昆仑通态 A33 192.168.1.252）：触摸后画面完全不刷新、只有
 * 软件光标跟随点击；A/B 对照=合并前旧版（md5 3fbef457）点击正常响应，
 * 合并后版本（md5 2695a470）点击无任何反应（导航区指纹点击前后全同）。
 * 本计数记录「本次绘制期被抑制的标脏次数」，flush 尾部据此**强制补投**，
 * 兑现上游注释承诺的「不会丢更新」，同时保留抑制门防自激的意图
 * （补投发生在绘制之外的事件队列，非绘制栈内递归）。 */
static int g_paintSuppressedDirty = 0;

/* [绘制期「他人标脏」计数 2026-11-08 自激环收窄] 与 g_paintSuppressedDirty
 * 分账的另一半：绘制期由**别的控件**（典型=父/祖先 paintEvent 喂子控件
 * 文本）产生的标脏。paintTree 先父后子，该子件本帧稍后仍会以新状态重画，
 * 其脏区若落在本帧绘制区内即无需补投。flush 尾部用本帧绘制区（whole）
 * 扣减这部分后，仅当仍有未覆盖脏区（或存在 ① 自脏）才补投。
 * 与 g_paintSuppressedDirty 一样按帧栈式记账（见 flush 首部注），不跨帧、
 * 不跨顶层残留。 */
static int g_paintCoveredDirty = 0;

/* [rprof] 区域尺寸画像状态（XGPU_W_FRAME_PROF 同门控，2026-10-14）。
 * 脏区架构的量化口：入队侧（update*→addDirtyRegion，本文件前部——
 * 故独立于文件尾部的 wprof 状态体在此提前定义）按裁剪后矩形累计像素
 * 并记录最大单笔失效的控件类名；帧侧（flushBackingStore）按 whole
 * 区域统计矩形像素和与包围盒。触摸阵发的「谁在刷整件」直接读 enq
 * 归因，无需抓帧猜。汇总打印与复位在 wprof 3s 窗口内一并完成。 */
#define XWIDGET_RPROF_CLASS_MAX 16   /**< 入队直方图类槽数（诊断用）。 */
typedef struct XWidgetRprofState
{
    unsigned long long enqPix;         /**< 入队像素累计（裁剪后）。 */
    long enqHits;                      /**< 入队矩形笔数。 */
    unsigned long long maxEnqPix;      /**< 最大单笔失效像素。 */
    const char* maxEnqSrc;             /**< 最大单笔的控件类名（借用）。 */
    int maxEnqW;                       /**< 最大单笔宽。 */
    int maxEnqH;                       /**< 最大单笔高。 */
    long frmHits;                      /**< 帧数（flush 携带区域）。 */
    unsigned long long frmSumPix;      /**< 帧区域矩形像素和累计。 */
    unsigned long long frmBboxPix;     /**< 帧包围盒像素累计。 */
    unsigned long long maxFrmSumPix;   /**< 最大帧像素和。 */
    unsigned long long maxFrmBboxPix;  /**< 最大帧包围盒像素。 */
    int btPrinted;                     /**< 本窗大失效 backtrace 已打。 */
    long srcExpose;                    /**< EXPOSE 整窗 flush 帧数。 */
    long srcEvt;                       /**< PAINT 区域帧数。 */
    long srcDirty;                     /**< 脏区回退帧数。 */
    long srcFull;                      /**< 脏区空整窗兜底帧数。 */
    /* [入队按类直方图 2026-11-08] 「谁在按固定节拍标脏」只靠 max 单笔看不
     * 出来（无变化时的入队每笔都很小、但笔数多）。这里按控件类名累计入队
     * 笔数，3s 窗口打印前 8 名：稳态下哪一类的笔数≈帧数，它就是唤醒源。
     * 表小且线性查找（≤16 项），只在 XGPU_W_FRAME_PROF 开启时付成本。 */
    struct {
        const char* name;              /**< 控件类名（借用，虚表静态名）。 */
        const char* parentName;        /**< 父控件类名（借用）。 */
        long hits;                     /**< 本窗口入队笔数。 */
        unsigned long long pix;        /**< 本窗口入队像素。 */
        int maxW;                      /**< 该类最大单笔宽。 */
        int maxH;                      /**< 该类最大单笔高。 */
        char sample[64];               /**< 样本：XLabel 的当前文本（诊断）。 */
    } cls[XWIDGET_RPROF_CLASS_MAX];
    int clsCount;                      /**< 已登记类数。 */
} XWidgetRprofState;
volatile int g_xgui_rprofFlushSrc = 0; /**< EXPOSE→flush 来源旗（诊断）。 */
static XWidgetRprofState xwidget_rprof;

/** @brief 入队直方图记账（按控件类名累计笔数/像素；表满后不再登记新类）。
 *  @note  只在 `rprofOn` 分支内调用，画像门关闭时零开销。 */
static void xwidget_rprofClassAdd(const XWidget* self, int w, int h,
                                  unsigned long long pix);

#if XWIDGET_ON

/* ==================== 内部常量与私有结构 ==================== */

/** @brief 控件尺寸上限（与 Qt QWINDOWSIZE_MAX / XWindow 保持一致）。 */
#ifndef XWIDGET_MAX_SIZE
#define XWIDGET_MAX_SIZE 16777215
#endif /* XWIDGET_MAX_SIZE */

/** @brief 控件属性位偏移：属性值可达 129，32 位不够容纳，改用 192 位位段。 */
#define XWIDGET_ATTR_WORD(Attr) ((unsigned int)(Attr) >> 6)
#define XWIDGET_ATTR_MASK(Attr) (1ull << ((unsigned int)(Attr) & 63))

/** @brief 内部桥接窗口虚表枚举（XWidgetWindow 仅重载 Event 总入口）。 */
XCLASS_DEFINE_BEGING(XWidgetWindow)
XCLASS_DEFINE_EXTEND_END(XWidgetWindow, XWindow)

/**
 * @brief 顶层控件内嵌桥接窗口（内部类，XWindow 子类）。
 * @details XWidgetWindow 把平台/事件环投递到 XWindow 的事件转译为控件
 *          事件：鼠标/滚轮/进入先命中测试子控件并改写局部坐标，RESIZE
 *          先同步几何字段，PAINT 驱动顶层后备存储刷新；不回调 XWindow
 *          默认事件槽，避免双重分派。
 */
typedef struct XWidgetWindow
{
    XWindow m_base;      /**< 基类 XWindow；必须是第一个成员。 */
    XWidget* m_widget;   /**< 归属的顶层控件（借用指针，控件拥有窗口）。 */
} XWidgetWindow;

/** @brief 模块静态焦点控件；控件域内全局唯一（对标 QApplication::focusWidget）。 */
static XWidget* g_focusWidget = NULL;

/** @brief 模块静态鼠标抓取控件（对标 QApplication::mouseGrabber；控件抓取期间事件直投）。 */
static XWidget* g_mouseGrabWidget = NULL;
/** @brief 模块静态「窗口域」鼠标抓取控件（2026-11-13，对标 Qt 弹层的
 *  窗口级抓取语义：QGuiApplicationPrivate::grabForPopup 对弹层原生窗
 *  setMouseGrabEnabled——QGuiApplicationPrivate::processMouseEvent 把
 *  其它窗口收到的鼠标事件改投弹层窗，随后 QWidgetWindow::handleMouseEvent
 *  在弹层窗内照常按命中测试分派，子控件（如弹层里的滚动条/复选框）
 *  照常收事件）。
 *  与 g_mouseGrabWidget（QWidget::grabMouse，事件直投抓取控件、绕过
 *  childAt）的分工：窗口域只做「跨顶层改道」，窗内命中分派保留——
 *  供「弹层含真子控件、不能吞掉子控件事件、又要点窗外收层」的弹层
 *  （HsfMultiSelect 勾选浮层）使用；两登记同时在位时控件级抓取优先。 */
static XWidget* g_mouseGrabWindowScopeWidget = NULL;
/** @brief 抓取期光标持有者（对标 QWidget 带光标 grabMouse 重载的抓取期
 *  光标套用；releaseMouse 时据此复位为控件自身光标）。 */
static XWidget* g_mouseGrabCursor = NULL;
/** @brief 带光标抓取前控件自有光标保存槽（拥有；批2 new-code#5）。
 *  Qt 走应用级 override 光标栈、控件自身光标不动
 *  （qwidget.cpp:12752-12769 grabMouseForWidget 套用
 *  QGuiApplication::setOverrideCursor，release 时 restoreOverrideCursor）；
 *  X 无 override 栈，以「保存-覆写-还原」等价实现——抓取前把控件自有
 *  光标深拷入本槽（含 SetCursor 属性位），releaseMouse 按保存值完整
 *  还原，控件抓取前自有光标不丢失。 */
static XCursor* g_mouseGrabSavedCursor = NULL;
/** @brief 抓取前控件是否自有光标（SetCursor 属性位快照）。 */
static bool g_mouseGrabHadCursor = false;
/** @brief Qt buttonDown 等价物（[隐式抓取 2026-10-07] 对标 qwidgetwindow
 *  .cpp:645 初按置 qt_button_down + qapplication.cpp pickMouseReceiver 把
 *  带按键的 MOVE/RELEASE 路由回按压控件）：按住期间拖出控件后 MOVE/
 *  RELEASE 仍投按压靶（重映射局部坐标），松开全部按键清除。 */
static XWidget* g_buttonDownWidget = NULL;
/** @brief 模块静态触摸隐式抓取表（对标 Qt 6.8 per-point 隐式抓取契约：
 *         qapplication.cpp:3791 activateImplicitTouchGrab 把 target 记于
 *         触点、:3824 非 Pressed 逐点取各自 target——同一序列各触点可各
 *         自抓取不同控件；取代旧单指针 g_touchGrabWidget「id=1 接受后
 *         id=2 全序列误投」的模型）。 */
#define XWIDGET_TOUCH_GRAB_CAPACITY 8 /**< per-id 抓取表容量（上限 8，超出
                                           防御性弃新不动旧表项）。 */
/** @brief 无触点列表的旧单点负载（XTouchEvent_init 形态）的主点哨兵 id：
 *         该形态全序列共用一个键位，行为等价旧单指针模型（保留 touch→
 *         mouse 仿真与既有清理语义）。 */
#define XWIDGET_TOUCH_PRIMARY_ID ((int32_t)0)

/** @brief 触点隐式抓取条目（对标 QMutableEventPoint::target 的 per-point
 *         记录；生命周期同触点序列，控件销毁/隐藏时全表摘除）。 */
typedef struct XTouchGrabEntry
{
    int32_t  m_id;      /**< 触点 id（平台 XI2 detail 透传）。 */
    XWidget* m_widget;  /**< 被隐式抓取的控件（借用指针）。 */
} XTouchGrabEntry;

/** @brief per-id 抓取表（槽位数组 + 计数；紧凑存储，删除尾部补位）。 */
static XTouchGrabEntry g_touchGrabTable[XWIDGET_TOUCH_GRAB_CAPACITY];
/** @brief 抓取表当前条目数（0=非抓取期）。 */
static int g_touchGrabCount = 0;
/** @brief touch→mouse 仿真开关（对标 Qt AA_SynthesizeMouseForUnhandledTouch-
 *         Events；Qt 6 对未处理触摸序列的鼠标仿真默认开启，应用可显式关闭）。 */
static bool g_touchMouseSynthEnabled = true;
/** @brief setWindowState 重入防回环闸（对标 Qt QWidgetPrivate::
 *         in_set_window_state，qwidget.cpp:7283）：窗口态设置/平台回写
 *         期间的几何变化不得反向清掉 Maximized/FullScreen 位。 */
static bool g_xwidgetInSetWindowState = false;

/** @brief 主点触摸手势状态机（单击/双击/长按/拖动；对标 Qt 触摸
 *         序列的 synthesized-mouse 生命周期并按触屏交互需求扩展）：
 *         单击=左键 press/release（既有 touch→mouse 仿真）、双击=
 *         MOUSE_BUTTON_DBL_CLICK+RELEASE、长按=右键 press（框架自动弹
 *         CONTEXT_MENU）、拖动=合成滚轮（ScrollBegin/Update/End 相位）。
 *         XGui 扩展（统一手势通道）：各手势判定后先经 TouchDragEvent
 *         虚槽向控件链下发手势标记的 XTouchEvent（type=TOUCH_DRAG、
 *         m_gesture 标种类；单击/双击/长按=通知或免合成接管；按住拖动
 *         DragBegin=判定询问）——控件接受 DragBegin
 *         则按事件上标记的拖动模式（XGestureDragMode）分流：SimulateMouse
 *         （默认）=左键按住拖动仿真（press 续持+MOVE 随行+RELEASE
 *         收口，等效真实鼠标拖拽，标题栏移窗/悬浮窗/紧凑键盘拖移即由
 *         各自既有鼠标拖动逻辑驱动）；Track=滚动拖动（挂着的合成 press
 *         远偏移释放关闭，本序列后续 UPDATE/END/异常收口改发
 *         DragUpdate/DragEnd/DragCancel 原始位移流——XAbstractScrollArea
 *         跟手滚动+惯性即由此驱动）；两种模式都无人接受回落上表默认语义。
 *         模块级静态、一次只跟一个主点序列（多点时非主点只做触摸派发）；
 *         仿真开关联动：同一 BEGIN 只走 touch 或合成一条路。 */
typedef struct XWidgetTouchGesture
{
    bool     m_active;         /**< 主点序列进行中（BEGIN 起、END/CANCEL 止）。 */
    int32_t  m_primaryId;      /**< 当前主点触点 id（手势只跟主点）。 */
    int      m_beginX;         /**< BEGIN 主点位置（顶层局部坐标）。 */
    int      m_beginY;
    int      m_lastX;          /**< 最近一次主点位置（拖动累积增量基准）。 */
    int      m_lastY;
    int64_t  m_beginMs;        /**< 序列开始时刻（手势时钟域，0=无效）。 */
    bool     m_synthPressSent; /**< 本序列已合成左键 press（收口须配对释放）。 */
    bool     m_dragging;       /**< 已转入拖动（此后 UPDATE 按模式推进）。 */
    bool     m_leftDrag;       /**< 拖动=左键按住拖动仿真（DragBegin 被控件
                                    认领且模式 SimulateMouse；press 续持、
                                    MOVE 随行）。 */
    bool     m_scrollDrag;     /**< 拖动=滚动拖动（DragBegin 被控件认领且
                                    模式 Track；UPDATE/END/异常收口改发
                                    DragUpdate/DragEnd/DragCancel 原始
                                    位移流，消费方按帧差分自滚）。 */
    bool     m_longFired;      /**< 长按已触发（本序列不再合成任何鼠标事件）。 */
    bool     m_armedDouble;    /**< 双击已布防（tap 收口改发 DBL_CLICK）。 */
    bool     m_wheelSent;      /**< 本序列已发过滚轮（首个 phase=ScrollBegin）。 */
    int      m_accX;           /**< 拖动位移累积（px；转拖时清零，余数保留）。 */
    int      m_accY;
    XObject* m_longPressHost;  /**< 长按定时器宿主（模块内部专用 XObject 派
                                    生类实例，非序列顶层——叶子类 timerEvent
                                    覆写会吞掉顶层到期事件，见宿主注释）。 */
    XTimerId m_longPressTimerId; /**< 长按定时器 id（XTIMER_INVALID_ID=未布防）。 */
    XWidget* m_top;            /**< 序列真实顶层控件（合成事件/长按目标；
                                    析构自清判据，非定时器宿主）。 */
} XWidgetTouchGesture;

/** @brief 手势状态机单序列状态（零初始化=无序列/无定时器）。 */
static XWidgetTouchGesture g_touchGesture;
/** @brief 跨序列：上次 tap 收口时刻（双击窗口判定基准；手势时钟域）。 */
static int64_t g_touchLastTapEndMs = 0;
/** @brief 跨序列：上次 tap 收口位置（顶层局部坐标；邻域判定基准）。 */
static int g_touchLastTapEndX = 0;
static int g_touchLastTapEndY = 0;
/* 应用模态控件（对标 QApplication 模态登记；经 XWidget_Protected.h
 * 供 XDialog/XApplication 读写，VXWidgetWindow_event 做输入拦截）。 */
static XWidget* g_applicationModalWidget = NULL;
/* 【WindowModal 在册表 2026-11-24 偏差收口批】窗形态控件生效可见且
 * windowModality==WindowModal 时在册（对标 Qt
 * QGuiApplicationPrivate::modalWindowList）。消费方只有
 * XWidget_modalityBlockingTopFor 单源谓词——应用模态缺位时按 Qt
 * isWindowBlocked 的 WindowModal 口径给输入门（VXWidgetWindow_event /
 * XWindowSystemInterface 悬停门）供阻断窗口。 */
#define XWIDGET_WINDOW_MODAL_MAX 16
static XWidget* g_windowModalWidgets[XWIDGET_WINDOW_MODAL_MAX];
static int g_windowModalCount = 0;

/** @brief WindowModal 窗入册（幂等；满员静默拒——16 个并发窗口模态
 *         对话框远超真实场景，满员时新对话框退化为不阻断的旧口径）。 */
static void xwidget_windowModalRegister(XWidget* w)
{
    int i;
    if (!w) return;
    for (i = 0; i < g_windowModalCount; ++i)
        if (g_windowModalWidgets[i] == w) return;
    if (g_windowModalCount >= XWIDGET_WINDOW_MODAL_MAX) return;
    g_windowModalWidgets[g_windowModalCount++] = w;
}

/** @brief WindowModal 突出册（幂等；析构/隐藏/模态改档共用）。 */
static void xwidget_windowModalUnregister(XWidget* w)
{
    int i;
    int j;
    if (!w) return;
    for (i = 0; i < g_windowModalCount; ++i) {
        if (g_windowModalWidgets[i] == w) {
            for (j = i; j < g_windowModalCount - 1; ++j)
                g_windowModalWidgets[j] = g_windowModalWidgets[j + 1];
            g_windowModalWidgets[--g_windowModalCount] = NULL;
            return;
        }
    }
}

/** @brief 模态阻断单源谓词（对标 QGuiApplicationPrivate::isWindowBlocked
 *         的 blockingWindow 返回形态）。
 *  @details 返回阻断 top 的模态窗口，不阻断返回 NULL。应用模态优先
 *           （Qt 同序：modalWindowList 首个 ApplicationModal 压一切）；
 *           缺位时按 WindowModal 口径——阻断窗口 = m 的父窗子树内但
 *           非 m 子树（Qt 文档：「blocks its parent window, all its
 *           ancestors, and all their children」；m 自身与 m 的后代
 *           不阻断，异根孤窗不阻断）。Popup 豁免与既有门序留在各门
 *           调用点（历史口径不动）。2026-11-24 GAP 收口：此前
 *           WindowModal 只是存储位，open()/setModal 全靠应用模态门
 *           兜底 ⇒ 无关顶层窗一并被堵（表 A「XDialog::open」偏差）。 */
XWidget* XWidget_modalityBlockingTopFor(XWidget* top)
{
    XWidget* am;
    XWidget* amt;
    int i;
    if (!top) return NULL;
    /* 应用模态优先：阻断除模态顶层自身外的一切（既有口径不变）。 */
    am = g_applicationModalWidget;
    if (am) {
        amt = am->m_isWindow ? am : XWidget_topLevelWidget(am);
        return (amt && amt != top) ? amt : NULL;
    }
    for (i = g_windowModalCount - 1; i >= 0; --i) {
        XWidget* m = g_windowModalWidgets[i];
        XWidget* pw;
        XWidget* mp;
        bool inParent;
        bool inModal;
        if (!m || m == top) continue;
        pw = XWidget_parentWidget(m);
        mp = pw ? XWidget_topLevelWidget(pw) : NULL;
        if (!mp) continue; /* 无父窗可断 ⇒ 不阻断任何窗（Qt 同：根窗的
                              WindowModal 只挡自身子树外——空集）。 */
        inParent = (mp == top) || XWidget_isAncestorOf(mp, top);
        inModal = XWidget_isAncestorOf(m, top);
        if (inParent && !inModal) return m;
    }
    return NULL;
}

/** @brief 模块静态键盘抓取控件（对标 QApplication::keyboardGrabber）。 */
static XWidget* g_keyboardGrabWidget = NULL;

/** @brief 焦点代理注册条目：owner 的 m_focusProxy 指向 proxy（借用）。
 * @details 用于代理销毁时自动摘除所有持有该代理的控件，避免悬空指针；
 *          生命周期与 XWidget 实例一致，不随模块注册表驱动线程变化。 */
typedef struct XFocusProxyEntry
{
    XWidget*                owner;   /**< 持有代理的控件。 */
    XWidget*                proxy;   /**< 被持有为代理的控件。 */
    struct XFocusProxyEntry* next;   /**< 下一项。 */
    struct XFocusProxyEntry* prev;   /**< 上一项。 */
} XFocusProxyEntry;

/** @brief 焦点代理注册表头（单链表；条目随 owner/proxy 生命周期登记清理）。 */
static XFocusProxyEntry* g_focusProxyEntries = NULL;




/* ==================== 静态函数前向声明 ==================== */

/** @brief 属性位置位/清位（对标 QWidget::setAttribute 内部实现）。 */
static void XWidget_attrSet(XWidgetAttributes* bits, XWidgetAttribute attr, bool on);
/** @brief 查询属性位（对标 QWidget::testAttribute 内部实现）。 */
static bool XWidget_attrTest(const XWidgetAttributes* bits, XWidgetAttribute attr);

#if XPAINTDEVICE_ON
/** @brief 控件绘制设备度量回调（定义见文件后部）。 */
static int xwidget_paintDeviceMetric(void* userData, int metric);
#endif /* XPAINTDEVICE_ON */

static void VXWidget_deinit(XWidget* self);
/** @brief 只归还控件级资源（不拆 XObject 基类身份），析构与 move 共用。 */
static void VXWidget_releaseResources(XWidget* self);
/** @brief 归还脏区/静态内容/蒙版等区域缓冲（析构尾部与 move 覆盖前共用）。 */
static void xwidget_releaseRegions(XWidget* self);
static void VXWidget_copy(XWidget* self, const XWidget* other);
static void VXWidget_move(XWidget* self, XWidget* other);
static bool VXWidget_event(XWidget* self, XEvent* event);
static bool VXWidgetWindow_event(XWidgetWindow* self, XEvent* event);
/** @brief XWidgetWindow 类虚函数表初始化（内部类，堆窗口对象使用）。 */
XVtable* XWidgetWindow_class_init(void);
static void XWidget_recomputeGeometry(XWidget* self, const XRect* old);
static void XWidget_updateContentsRect(XWidget* self);
static void XWidget_propagateVisibility(XWidget* self, bool parentVisible);
static XWidget* XWidget_topLevel(const XWidget* self);
static XWidgetWindow* XWidget_createWindow(XWidget* top);
static void XWidget_syncWindowGeometry(XWidget* self);
static void XWidget_destroyWindow(XWidget* top, bool defer);
static void XWidget_sendEvent(XWidget* self, XEvent* event);
static void XWidget_sendShowHide(XWidget* self, bool visible);
void XWidget_postLayoutRequest(XWidget* receiver);
static void xwidget_updateGeometry_helper(XWidget* self, bool forceUpdate);
/** @brief 设置最小尺寸约束的内核（notifyParent=是否通知父布局重排）。
 *  @details [2026-11-11 布局自激活锁根修·约束回写] 见实现处注记。 */
static void xwidget_setMinimumSize_impl(XWidget* self, int w, int h,
                                        bool notifyParent);
/** @brief 设置最大尺寸约束的内核（notifyParent=是否通知父布局重排）。
 *  @details [2026-11-11 布局自激活锁根修·约束回写] 同上。 */
static void xwidget_setMaximumSize_impl(XWidget* self, int w, int h,
                                        bool notifyParent);
static void XWidget_clearFocusBase(XWidget* self, XFocusReason reason);
static XWidget* XWidget_deepestFocusProxy(const XWidget* self);
/** @brief 触摸事件槽入口（对标 QWidget::touchEvent 虚函数调用形态）。 */
void XWidget_touchEvent_base(XWidget* self, XEvent* event);
/** @brief 触摸手势槽入口（XGui 扩展；XEVENT_TYPE_TOUCH_DRAG 分派形态）。 */
void XWidget_touchDragEvent_base(XWidget* self, XEvent* event);
/** @brief 手势事件槽入口（XEVENT_TYPE_GESTURE 分派形态）。 */
void XWidget_gestureEvent_base(XWidget* self, XEvent* event);
/** @brief 数位板事件槽入口（对标 QWidget::tabletEvent 虚函数调用形态）。 */
void XWidget_tabletEvent_base(XWidget* self, XEvent* event);
static void XFocusProxy_register(XWidget* owner);
static void XFocusProxy_cleanupFor(XWidget* self);
static void XWidget_propagateEnabled(XWidget* self, bool enabled);
static XEvent* XWidget_createPaintEvent(const XWidget* source);
static void XWidget_propagateLayoutDirection(XWidget* self,
                                             XWidgetLayoutDirection direction);
static void XWidget_clearUnderMouseRepaintHover(XWidget* self);
static void XWidget_addDirty(XWidget* self, const XRect* rect);
static void XWidget_addDirtyRegion(XWidget* self, const XRegion* region);
/* 子树静态层画布释放/祖先失效（定义在「子树静态层缓存」段；析构、
   脏区入队先于定义调用）。 */
static void xwidget_staticLayerFree(XWidget* self);
static void xwidget_staticLayerInvalidateAncestors(XWidget* self);
/* _ref 接管布局登记表（定义紧邻 XWidget_setLayout；VXWidget_deinit 先用）。 */
static void xwidget_ownedLayoutRemove(XWidget* widget, XLayout* layout);
static void xwidget_ownedLayoutRegister(XWidget* widget, XLayout* layout);
static XLayout* xwidget_ownedLayoutTakeFor(XWidget* widget);
/* 待激活焦点靶登记表（定义紧邻 XWidget_setFocus_2；VXWidget_deinit 先用）。 */
static void xwidget_pendingFocusRemove(XWidget* widget);
static void xwidget_addDirtyRegionEx(XWidget* self, const XRegion* region,
                                     bool bypassVisible);
static void xwidget_invalidateOwnArea(XWidget* self);
static void XWidget_paintTree(XWidget* top, const XRegion* topRegion);
static void xwidget_paintTreeRec(XWidget* widget, const XRegion* region);
/* 子树离屏绘制核（定义见「控件快照与离屏渲染」段）：静态层重建复用其
   重定向语义（paintEvent 经 XWidget_paintImage/paintOffset 自动落到目标
   画布），声明提前供 paintTreeRec 的静态层路径使用。flags 为 Qt
   RenderFlags 位组合，登记到重定向根控件的 m_offscreenFlags；
   windowBackgroundFill 区分「公开 render 入口」（true，DrawWindowBackground
   可回填 Window 底）与「内部取图」（false：静态层画布/效果源快照不得
   把窗口背景烘进中间画布）。 */
static bool xwidget_renderSubtree(XWidget* self, XImage* target,
                                  int originX, int originY,
                                  XWidgetRenderFlags flags,
                                  bool windowBackgroundFill);
/* 带目标设备裁剪的变体（静态层增量重建：只重画失效矩形，矩形外像素不得
   被触碰；定义见「控件快照与离屏渲染」段）。 */
static bool xwidget_renderSubtreeRegion(XWidget* self, XImage* target,
                                        int originX, int originY,
                                        const XRect* deviceClip,
                                        XWidgetRenderFlags flags,
                                        bool windowBackgroundFill);
static bool xwidget_drawWithGraphicsEffect(XWidget* widget,
                                           const XRegion* paintRegion);
static bool xwidget_focusNextPrevChild(XWidget* self, bool next);
/** @brief FocusNextPrevChild 虚槽默认实现（基类：上交顶层窗口遍历）。 */
static bool xwidget_focusNextPrevChild_default(XWidget* self, bool next);
/** @brief SetVisible 虚槽默认实现（基类：走既有显隐逻辑）。 */
static void xwidget_setVisible_default(XWidget* self, bool visible);
/** @brief SetWindowModality 虚槽默认实现（基类：存档+属性位+在册表维护）。 */
static void xwidget_setWindowModality_default(XWidget* self,
                                              XWindowModality modality);
/** @brief 显隐逻辑实现核（SetVisible 虚槽默认实现调用；不做虚表分派）。 */
static void XWidget_setVisibleImpl(XWidget* self, bool visible);
/** @brief visibleRegion 计算核（锚点=控件全幅矩形；可见性闸可控）。 */
static void xwidget_visibleRegionInto(const XWidget* self, XRegion* out,
                                       bool requireVisible);
static void XRegion_translateInline(XRegion* region, int dx, int dy);
/* ---- per-id 触点隐式抓取表（触摸派发域；定义紧随本节之后） ---- */
static XWidget* xwidget_touchGrabFind(int32_t id);
static void xwidget_touchGrabSet(int32_t id, XWidget* widget);
static void xwidget_touchGrabRemoveId(int32_t id);
static void xwidget_touchGrabClear(void);
static void xwidget_touchGrabRemoveWidget(XWidget* widget);
static int32_t xwidget_touchPrimaryId(const XTouchEvent* event);
static XPoint XWidget_accumulateOffset(const XWidget* self);
static void XWidget_eventSetPosition(XEvent* event, const XPoint* pos);
static XWidget* XWidget_dispatchInputAt(XWidget* top, XEvent* event);
static bool XWidget_dispatchTouchGroup(XWidget* top, const XEvent* source,
                                       XEventType type,
                                       const XTouchPoint* group, int count,
                                       XWidget* target, bool direct);
/* ---- 主点触摸手势状态机（实现体紧随 synthesizeMouseFromTouch 之后） ---- */
static int xwidget_gestureDoubleClickInterval(void);
static int xwidget_gesturePressAndHoldInterval(void);
static int xwidget_gestureStartDragDistance(void);
static int64_t xwidget_gestureNowMs(void);
static void xwidget_touchGestureKillTimer(void);
static void xwidget_touchGestureReset(void);
static XObject* xwidget_touchTimerHostInstance(void);
static XPoint xwidget_gestureFarPoint(int beginX, int beginY);
static void xwidget_touchGestureFireLongPress(XWidget* top);
static void xwidget_touchGestureTimerExpired(void);
static void xwidget_touchGestureLazyLongPress(XWidget* top);
static bool xwidget_touchGestureNotify(XWidget* top, int gestureType,
                                        int gestureState,
                                        const XPoint* topLocal,
                                        const XPoint* globalPos,
                                        int* dragModeOut);
static void xwidget_touchGestureEmitWheel(XWidget* top, bool finalEnd,
                                          const XPoint* topLocal,
                                          const XPoint* globalPos);
static void xwidget_touchGestureBegin(XWidget* top, const XTouchEvent* te,
                                      const XPoint* topLocal,
                                      bool primaryAccepted);
static void xwidget_touchGestureUpdate(XWidget* top, const XTouchEvent* te,
                                       const XPoint* topLocal,
                                       const XPoint* globalPos);
static void xwidget_touchGestureEnd(XWidget* top, const XTouchEvent* te,
                                    const XPoint* topLocal);
static void xwidget_touchGestureAbort(XWidget* top);
static void xwidget_touchGestureStep(XWidget* top, const XTouchEvent* te,
                                     XEventType type, const XPoint* topLocal,
                                     const XPoint* globalPos,
                                     bool primaryAccepted);

/** ==================== per-id 触点隐式抓取表（触摸派发域） ==================== */

/** @brief 按触点 id 查隐式抓取控件（对标 Qt 非 Pressed 点逐点取 target）。
 * @return 抓取控件；该 id 无表项返回 NULL。 */
static XWidget* xwidget_touchGrabFind(int32_t id)
{
    int i;
    for (i = 0; i < g_touchGrabCount; ++i) {
        if (g_touchGrabTable[i].m_id == id)
            return g_touchGrabTable[i].m_widget;
    }
    return NULL;
}

/** @brief 登记触点 id 的隐式抓取控件（对标 activateImplicitTouchGrab 记于
 *         触点；已有同 id 表项则改写，表满时防御性弃新）。 */
static void xwidget_touchGrabSet(int32_t id, XWidget* widget)
{
    int i;
    if (!widget) return;
    for (i = 0; i < g_touchGrabCount; ++i) {
        if (g_touchGrabTable[i].m_id == id) {
            g_touchGrabTable[i].m_widget = widget;
            return;
        }
    }
    if (g_touchGrabCount >= XWIDGET_TOUCH_GRAB_CAPACITY) return;
    g_touchGrabTable[g_touchGrabCount].m_id = id;
    g_touchGrabTable[g_touchGrabCount].m_widget = widget;
    ++g_touchGrabCount;
}

/** @brief 摘除指定触点 id 的抓取表项（TOUCH_END 按事件携带 id 逐 id 摘表）。 */
static void xwidget_touchGrabRemoveId(int32_t id)
{
    int i;
    for (i = 0; i < g_touchGrabCount; ++i) {
        if (g_touchGrabTable[i].m_id == id) {
            g_touchGrabTable[i] = g_touchGrabTable[g_touchGrabCount - 1];
            --g_touchGrabCount;
            return;
        }
    }
}

/** @brief 清空抓取表（TOUCH_CANCEL 全清；对标触点序列异常终止回收）。 */
static void xwidget_touchGrabClear(void)
{
    g_touchGrabCount = 0;
}

/** @brief 摘除某控件的全部抓取表项（控件销毁/隐藏路径；对标 Qt 隐式
 *         grab 随 target 失效。旧单指针模型只比较单槽，会漏多触点抓取
 *         同一控件的其余表项）。 */
static void xwidget_touchGrabRemoveWidget(XWidget* widget)
{
    int i;
    if (!widget) return;
    for (i = 0; i < g_touchGrabCount;) {
        if (g_touchGrabTable[i].m_widget == widget) {
            g_touchGrabTable[i] = g_touchGrabTable[g_touchGrabCount - 1];
            --g_touchGrabCount;
        } else {
            ++i;
        }
    }
}

/** @brief 触摸事件主点归一 id：有触点列表取 points[0].m_id；单点遗留
 *         形态（m_pointCount==0，主点字段承载）取主点哨兵。 */
static int32_t xwidget_touchPrimaryId(const XTouchEvent* event)
{
    if (event && event->m_pointCount > 0)
        return event->m_points[0].m_id;
    return XWIDGET_TOUCH_PRIMARY_ID;
}

/** @brief 派发一个按靶分组的触点子事件（对标 qapplication.cpp:3840-3842
 *         widgetsNeedingEvents 按靶发送）。
 * @details direct=false 走命中路径（childAt + 父链传播；TouchBegin 被接受
 *          后逐点登记隐式抓取，对标 activateImplicitTouchGrab）；direct=
 *          true 抓取直达，跨顶层按该靶各自 topLevel 经全局坐标换算转投
 *          （对标鼠标抓取的同型兜底路由）。子事件只携带该靶触点，
 *          spontaneous 镜像源事件。
 * @return 子事件被接受返回 true；构造失败/无人接受返回 false。 */
/** @brief 手势识别器帧投递（Qt 风格 gestureContext 沿祖先链收集）：
 *         命中靶自身与其祖先链上订阅了识别器的控件各收到一份本帧，
 *         坐标换算为各自控件局部坐标（对标 Qt 的 widget-local 语义）。
 * @details 识别器识别成功后经事件循环投递 XGestureEvent（异步），故
 *          本钩子在控件 touchEvent 槽之后执行不影响手势事件的到达
 *          顺序；坐标取派发后已局部化的位置（最贴近消费方视角）。
 * @param recv 命中靶（事件接收控件）；NULL 时零操作。
 * @param sub  本帧触摸事件（借用；坐标为 recv 局部坐标）。
 */
#if XGESTURE_ON
static void xwidget_feedGestureRecognizers(XWidget* chainStart,
                                           XWidget* coordBase,
                                           const XTouchEvent* sub)
{
    XWidget* w = chainStart;
    int64_t nowMs;
    const XTouchPoint* pts;
    int count;
    if (!chainStart || !coordBase || !sub) return;
    nowMs = XGestureRecognizer_nowMs();
    pts = XTouchEvent_points(sub);
    count = XTouchEvent_pointCount(sub);
    /* 触点数硬上限（与识别器前帧快照容量同口径）：超出部分不参与
       判定——此前仅拷贝时截断而计数未截断，识别器按原计数读栈上数组
       越界。 */
    if (count > XGESTURE_MAX_POINTS) count = XGESTURE_MAX_POINTS;
    while (w) {
        if (w->m_gestureRecognizers) {
            size_t i;
            size_t n = XVector_size(w->m_gestureRecognizers);
            for (i = 0; i < n; ++i) {
                /* XVector_at_base 返回**槽位地址**（元素存储处），必须经
                   XVector_At_Base 解引用才是存进去的识别器指针——直接把
                   槽位地址当对象用会写穿列表缓冲区（ASan：heap-buffer-
                   overflow WRITE，触摸战役根修，勿回退）。 */
                XGestureRecognizer* rec =
                    XVector_At_Base(w->m_gestureRecognizers, (int64_t)i,
                                    XGestureRecognizer*);
                XTouchPoint localPts[XGESTURE_MAX_POINTS];
                int k;
                int dx;
                int dy;
                if (!rec) continue;
                /* 坐标换算为该订阅控件的局部坐标：坐标基准控件局部 +
                 *（基准相对 w 的偏移差）。点列表拷入栈上数组——不可就地
                 * 改写源事件的柔性数组区（结构体拷贝不复制柔性数组内容，
                 * 就地改写会污染原事件）。 */
                {
                    XPoint offBase = XWidget_accumulateOffset(coordBase);
                    XPoint offW = XWidget_accumulateOffset(w);
                    dx = offBase.x - offW.x;
                    dy = offBase.y - offW.y;
                }
                for (k = 0; k < count; ++k) {
                    localPts[k] = pts[k];
                    localPts[k].m_position.x = (short)(pts[k].m_position.x + dx);
                    localPts[k].m_position.y = (short)(pts[k].m_position.y + dy);
                }
                XGestureRecognizer_processTouch(rec, sub, localPts, count,
                                                nowMs);
            }
        }
        w = XWidget_parentWidget(w);
    }
}
#endif /* XGESTURE_ON */

static bool XWidget_dispatchTouchGroup(XWidget* top, const XEvent* source,
                                       XEventType type,
                                       const XTouchPoint* group, int count,
                                       XWidget* target, bool direct)
{
    XTouchEvent* sub;
    bool accepted = false;
    XWidget* recv = NULL;
    XWidget* hitTarget = NULL;
    if (!top || !source || !group || count <= 0 || !target) return false;
    sub = XTouchEvent_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, type, NULL, NULL,
                                count);
    if (!sub) return false;
    XTouchEvent_setPoints(sub, group, count);
    if (sub->m_pointCount != count) {
        /* 触点列表填充失败（容量不符，防御）：该组本批不派发（等价丢
           点）。柔性数组单块分配下仅创建失败或容量不符会走到这里。 */
        XClassDelete((XEvent*)sub);
        return false;
    }
    XEvent_setAccepted_base((XEvent*)sub, false);
    sub->m_class.m_spontaneous = source->m_spontaneous;
    if (!direct) {
        /* 命中路径：按组首点位置 childAt + 父链传播；TouchBegin 被接受
           → 逐点 setGrab(id, receiver)（对标 qapplication.cpp:3791；
           activateImplicitTouchGrab 对非 Begin 早退——UPDATE/END 即使
           被接受也不新设抓取）。 */
        /* 命中靶（childAt 命中的最深控件）：手势识别器订阅通常挂在它
           身上——派发的最终接收者可能是无人接受时的顶层，只喂最终接收
           者会漏掉命中靶（识别器收不到帧）。命中靶在派发**前**算出
           （此时 sub 坐标仍是顶层坐标），供识别器帧投递沿命中链使用。 */
        {
            XPoint topPos = XTouchEvent_position(sub);
            hitTarget = XWidget_childAt(top, &topPos);
            if (!hitTarget) hitTarget = top;
        }
        recv = XWidget_dispatchInputAt(top, (XEvent*)sub);
        /* 逐点坐标的平移在 XWidget_dispatchInputAt 内随主点一并完成（那里
           才是逐接收者换算主点的地方）——见该函数内「触摸逐点坐标随接收者
           增量平移」段：Qt 口径=整份事件随接收控件平移，主点与逐点列表同
           一坐标空间。 */
        if (type == XEVENT_TYPE_TOUCH_BEGIN &&
            recv && XEvent_isAccepted((XEvent*)sub)) {
            const XTouchPoint* pts = XTouchEvent_points(sub);
            int k;
            for (k = 0; pts && k < count; ++k)
                xwidget_touchGrabSet(pts[k].m_id, recv);
        }
    } else {
        /* 抓取直达：组内各点按其 grab 靶的顶层换算坐标后直投，不再按
           命中测试分派（对标旧直达分支）；主点与逐点列表同口径换算为
           靶局部坐标（Qt 同款：整份事件随靶平移）。 */
        XWidget* grabTop = XWidget_topLevel(target);
        XPoint off = XWidget_accumulateOffset(target);
        XPoint pos = XTouchEvent_position(sub);
        XPoint local;
        int k;
        if (grabTop && grabTop != top) {
            /* 跨顶层改道走单点 helper（2026-10-18）：mapToGlobal→
               mapFromGlobal 复合往返在两窗旋转角不同时会把旋转信息抵消
               两次（见 XWidget_mapAcrossTopLevel 注）。 */
            pos = XWidget_mapAcrossTopLevel(top, grabTop, &pos);
        }
        local.x = pos.x - off.x;
        local.y = pos.y - off.y;
        XWidget_eventSetPosition((XEvent*)sub, &local);
        /* 逐点同口径换算为靶局部（跨顶层改道时逐点同样先过跨顶层 helper）。 */
        for (k = 0; k < count; ++k) {
            XPoint p = sub->m_points[k].m_position;
            if (grabTop && grabTop != top)
                p = XWidget_mapAcrossTopLevel(top, grabTop, &p);
            sub->m_points[k].m_position.x = p.x - off.x;
            sub->m_points[k].m_position.y = p.y - off.y;
        }
        XWidget_sendEvent(target, (XEvent*)sub);
    }
    accepted = XEvent_isAccepted((XEvent*)sub);
#if XGESTURE_ON
    /* 手势识别器帧投递：命中链（命中靶 + 祖先）上的订阅者（Qt
       gestureContext 沿祖先链收集的同款语义）；坐标基准=最终接收者
       （sub 的坐标已局部化到它）。 */
    xwidget_feedGestureRecognizers(direct ? target
                                         : (hitTarget ? hitTarget : recv),
                                  recv ? recv : top, sub);
#endif /* XGESTURE_ON */
    XClassDelete((XEvent*)sub);
    return accepted;
}

/* ==================== 通用辅助函数 ==================== */

/** @brief 深拷贝字符串；源为 NULL 时返回 NULL。 */
static XString* XWidget_copyString(const XString* source)
{
    return source ? XString_create_copy(source) : NULL;
}

/** @brief 惰性调色板写入前置声明（定义见 XWidget_palette 前；copy/assign
 *         路径先行调用）。 */
static void xwidget_paletteStore(XWidget* self, const XPalette* palette);
/** @brief 调色板变更向下传播（定义见 setBackgroundRole 前；setPalette
 *         先行调用，对标 Qt propagatePaletteChange）。 */
static void xwidget_propagatePaletteChange(XWidget* self);

/** @brief 释放拥有字符串并置空。 */
static void XWidget_freeString(XString** slot)
{
    if (slot && *slot) {
        XClassDelete((XClass*)*slot);
        *slot = NULL;
    }
}

/** @brief 标题/图标文本的 "[*]" 占位符展开（定义见 setWindowTitle 前；
 *         建窗期图标文本补推（XWidget_createWindow）先行使用）。 */
static XString* xwidget_applyModifiedMarker(XWidget* self,
                                            const XString* title);

/** @brief 判断控件是否真正可见（对标 QWidget::isVisible 的生效语义）。 */
static bool XWidget_effectiveVisible(const XWidget* self)
{
    if (!self) return false;
    if (!self->m_explicitShow) return false;
    if (self->m_isWindow) return self->m_visible;
    {
        const XWidget* parent = (const XWidget*)XObject_parent((XObject*)self);
        if (parent && !parent->m_visible) return false;
    }
    return self->m_explicitShow;
}

/** @brief 沿父链向上查找顶层控件（m_isWindow 或无父控件的控件）。 */
static XWidget* XWidget_topLevel(const XWidget* self)
{
    const XWidget* w = self;
    if (!w) return NULL;
    /* 经 XWidget_parentWidget 取父：非控件父（绕过控件 API 挂链）视同
       无父控件，终止上溯，避免按 XWidget* 解引用非控件结构体。 */
    while (w && !w->m_isWindow) {
        w = XWidget_parentWidget(w);
    }
    return (XWidget*)w;
}

/** @brief 创建与 XWindowEvent 解析约定一致的绘制事件。 */
static XEvent* XWidget_createPaintEvent(const XWidget* source)
{
    XRect rect;
    XWidget* top;
    XEvent* event;
    if (!source) return NULL;
    top = XWidget_topLevel(source);
#if XWINDOWEVENT_ON
    if (top && top->m_dirty.count > 0) {
        /* 构造函数会复制区域；直接传入脏区，避免先复制到临时区域再
           由事件对象复制一次。复用单槽把事件本体与区域数组的每帧
           malloc/free 归零。 */
        return (XEvent*)XPaintEvent_createRecycled(
            XCLASS_DEFAULT_MEMORY_TYPE, XEVENT_TYPE_PAINT, &top->m_dirty);
    }
    {
        rect = source->m_contentsRect;
        {
            XRegion region = { &rect, XRect_isEmpty(&rect) ? 0 : 1, 1 };
            event = (XEvent*)XPaintEvent_createRecycled(
                XCLASS_DEFAULT_MEMORY_TYPE, XEVENT_TYPE_PAINT, &region);
        }
    }
#else
    (void)top;
    event = XEvent_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, XEVENT_TYPE_PAINT);
#endif /* XWINDOWEVENT_ON */
    return event;
}

/** @brief 向控件投递 LayoutRequest（队列事件，对标 Qt postEvent(
 *         parent, QEvent::LayoutRequest)）。
 * @details [2026-10-31 定稿] 走 **XCoreApplication_postEvent**（互斥表 +
 *          投递侧 compressEvent），不走无锁 tryPostEvent：
 *          - tryPostEvent 的 MPSC 环容量 1024、生产者无法回扫，压缩只能
 *            在出队时做——长同步阶段（autotest/动画批处理）先把环灌满再
 *            丢事件，实测窗口设置页单页丢 348 条、全量 autotest 报
 *            「队列满 480」且网络设置页布局断言失败；
 *          - postEvent 在**入队时**按 Qt 6.8 QCoreApplication::compressEvent
 *            合并同接收者的纯通知事件（一接收者至多 1 个在飞），表是
 *            动态向量、不会满、不会丢；本事件无负载，被合并即语义已覆盖。
 *          曾试过的两条路线及撤回原因（留档防重蹈）：
 *          ① 接收者原子占位位（单飞闸）——「在飞」状态落在接收者上，
 *             事件被 removePostedEvents/析构清走而不经派发时占位位永久
 *             悬挂为 1，该控件此后收不到任何布局请求（用户实测：执行
 *             全部测试后标题栏/状态栏/悬浮层布局停摆）；
 *          ② 首次改走 postEvent 时曾报 xsss_widgetCache 处 AV——事后
 *             全量清理重建证明该 AV 是 stash 实验遗留的混合目标文件
 *             假象（结构体偏移错位读 0xCD），与 postEvent 无关，路线②
 *             本身成立，本函数即其复活版。
 *         无应用实例或入队失败即丢弃事件，失效路径的 m_isDirty 兜底保证
 *          后续 activate 不早退。
 *         保护头公开：XLayout_activate 尾部（qlayout.cpp:1063
 *         mw->updateGeometry() 同效段）向无布局宿主父级投递用。 */
void XWidget_postLayoutRequest(XWidget* receiver)
{
    XEvent* event;
    if (!receiver || !XCoreApplication_instance()) return;
    /* [析构闸 2026-10-31] 接收者已进入析构（VXObject_deinit 首行置位）
     * 即不再受理布局请求：析构级联中子件的 updateGeometry→invalidate
     * 仍会走到本入口，此时宿主布局链注定随宿主一起消亡，入队只会制造
     * 「派发时接收者已释放」的悬空事件（实测：退出段错误，崩在分发循环
     * 解引用已释放的 m_receiver）。未析构即销毁的正常路径由
     * VXObject_deinit 里的 removePostedEvents 兜底清队。 */
    if (((const XObject*)receiver)->m_was_deleted) return;
    event = XEvent_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                             XEVENT_TYPE_LAYOUT_REQUEST);
    if (!event) return;
    /* postEvent 接管所有权：失败路径（含压缩合并）由其内部释放。 */
    XCoreApplication_postEvent((XObject*)receiver, event, 0);
}

/** @brief 在已占用 m_paintEventPosted 占位位的前提下构造并投递 PAINT。
 * @details 失败时归还占位位并保留 dirty/PendingUpdate，使后续 update/show
 *          能再次尝试投递（与旧实现同口径）。 */
static bool xwidget_postPaintEventLocked(XWidget* top)
{
    XEvent* event;
    if (!top) return false;
    event = XWidget_createPaintEvent(top);
    if (!event) {
        XAtomic_store_int32(&top->m_paintEventPosted, 0,
                            XAtomic_MemoryOrder_Release);
        return false;
    }
    if (!XCoreApplication_tryPostEvent((XObject*)top->m_windowHandle,
                                       event, 0)) {
        /* tryPostEvent 失败时不接管 event；由本调用方释放，并保留 dirty
           与 PendingUpdate，使后续 update/show 能再次尝试投递。 */
        XClassDelete((XClass*)event);
        XAtomic_store_int32(&top->m_paintEventPosted, 0,
                            XAtomic_MemoryOrder_Release);
        return false;
    }
    return true;
}

/** @brief 绘制闸专用的「最小化」判据：**只认窗口系统的事实**。
 * @details 四处绘制闸（raw 派发/限频派发/到期补投/flush）要回答的问题是
 *          「窗口系统此刻会不会把我们的像素显示出来」——只有桥接窗口的
 *          状态机（平台上报 XWindow_reportWindowStateChanged + 本端请求
 *          XWidget_setWindowStates 都落账于此）能回答；首帧建窗前无桥接
 *          窗时才退回控件镜像。
 *          【为何与 XWidget_isMinimized 分开（2026-11-08 三轮收口）】
 *          XWidget_isMinimized() 是 Qt 语义的**逻辑**查询（读控件镜像，
 *          这样 XWidget_overrideWindowState 只写镜像才有意义，见 XWidget.h
 *          契约）；但闸若读镜像，纯逻辑最小化（override 只改状态、平台窗
 *          仍可见）会把仍可见的窗口冻结且无平台事件自愈。两者分家后：
 *            · 系统标题栏/任务栏最小化 → 窗口侧 Minimized → 闸生效；
 *            · 系统还原 → 窗口侧清位 → 闸立即解除（不依赖镜像是否同步）；
 *            · overrideWindowState(Minimized) → 窗口侧未变 → 闸不生效。 */
static bool xwidget_paintSuppressedByMinimize(const XWidget* top)
{
    if (!top || !top->m_isWindow) return false;
#if XWINDOW_ON
    if (top->m_windowHandle)
        return (XWindow_windowStates((const XWindow*)top->m_windowHandle) &
                (XWindowStates)XWindowState_Minimized) != 0;
#endif
    return (top->m_windowState & XWindowState_Minimized) != 0;
}

/** @brief 投递顶层控件绘制事件（唯一出口；无时间节流）。
 * @details 语义=Qt 的 update() 合并脏区后立即投递：本函数只做三件事——
 *          可见性/最小化抑制、析构期丢弃、PAINT 事件占位去重；不含任何
 *          帧率闸（闸已整体移除，见下方「重绘请求收口」注）。 */
static bool XWidget_postPaintEvent(XWidget* top)
{
    int32_t expected;
    /* [最小化不 paint 2026-11-07] 对标 Qt 6.8：最小化窗口 isVisible()
     * 仍为真，但合成器不派发 paint 事件。此前只查 m_visible，最小化
     * 期间自激环照常投递 PAINT、空耗 CPU/GPU。
     * [2026-11-08] 判据走 xwidget_paintSuppressedByMinimize（只认窗口侧，
     * 见其注），不读控件镜像。 */
    if (!top || !top->m_windowHandle || !top->m_visible ||
        xwidget_paintSuppressedByMinimize(top))
        return false;
    /* 【析构期禁止派发 2026-11-06】析构链内的重绘请求一律丢弃：控件已在
     * 拆除（桥接窗随 destroyWindow 消失、脏区账本随成员销毁），此刻派发
     * PAINT 无意义。见 VXWidget_deinit 入口注。 */
    if (top->m_deiniting) return false;
    /* PendingUpdate 是脏区状态，不足以防止并发 update() 重复入队；这个
       独立占位位只代表一个 PAINT 事件。已有事件时请求已经被覆盖，
       直接视为成功，避免调用方错误清掉仍有效的 PendingUpdate。 */
    expected = 0;
    if (!XAtomic_compare_exchange_strong_int32(
            &top->m_paintEventPosted, &expected, 1,
            XAtomic_MemoryOrder_AcqRel, XAtomic_MemoryOrder_Acquire))
        return true;
    return xwidget_postPaintEventLocked(top);
}

/* ---- 重绘请求收口（Qt 语义：无全局帧率闸） ----
 * [移除全局重绘节流 2026-11-08] 此前这里有一道进程级时间闸
 * （XGUI_REPAINT_MAX_FPS + XWidget_setMaxRepaintFps），按「距上次派发不足
 * 1000/fps 毫秒就吞掉本帧、另挂一次性定时器补投」实现。实测两处硬伤：
 *   ① 帧耗时口径被污染——VHsfWin_paintEvent 曾把「上次绘制时刻」当帧起点
 *      喂 XPerformanceOverlay_updateFrame，读数变成两帧间隔（2fps 档下
 *      507ms/632ms），而非本帧真实绘制耗时；
 *   ② 临时顶层窗口（XComboBox 弹层 / XMenu / 工具提示，XWindowType_Popup，
 *      见 XComboBox.c 的 XWidget_setWindowFlags(view, XWindowType_Popup)）
 *      同样是顶层控件、同样被闸拦，首帧被反复推后 ⇒ 弹层只见灰框不见选项。
 * Qt 本身没有全局帧率闸：update() 只做脏区合并，有脏区就画，节奏由平台
 * 合成器/显示刷新天然限制。本框架没有合成器，但「自己声明节拍」换来的是
 * 交互延迟（最坏 1000/fps 毫秒才上屏）与上述两处回归，收益不成立。
 * 因此恢复 Qt 语义：paintEvent 直接派发，除「最小化不绘制」这一既有抑制
 * 外不做任何时间节流；补投表/定时器/宿主对象随闸一并移除。 */

/** @brief 判断 self 是否 child 的祖先控件。 */
static bool XWidget_isAncestor(const XWidget* self, const XWidget* child)
{
    const XWidget* widget;
    if (!self || !child) return false;
    widget = child;
    while (widget) {
        if (widget == self) return true;
        /* QWidget::isAncestorOf() 不跨越另一个顶层窗口的边界。 */
        if (widget != child && widget->m_isWindow) return false;
        widget = (const XWidget*)XObject_parent((XObject*)widget);
    }
    return false;
}

/* [deactivateWidgetCleanup 2026-10-25] 对标 Qt 6.8.3 QWidgetPrivate::
 * deactivateWidgetCleanup()（qwidget.cpp:2326，注释原文"This function is
 * called when a widget is hidden or destroyed. It resets some application
 * global pointers that should only refer active, visible widgets."）：
 * 隐藏与析构两条路径此前各维护一份手工清理清单，清单漂移即漏清——
 * g_buttonDownWidget 只在隐藏清单里、析构清单漏掉，控件在按住状态下
 * 被同步析构后，下一记 MOVE/RELEASE 经 dispatchPointerEvent 的
 * buttonDown 改道打到野指针（XWidget_accumulateOffset 读 self+0x90
 * 访问违例，GPU 变体回归 cdb 实抓）。收敛为单一共享函数后，两路径
 * 清单恒等，Qt 同款纪律：登记非空即活对象。
 * Qt 原版只清 qt_button_down 与 activeWindow；本框架的全局登记面更
 * 宽（焦点/显式抓取/隐式按压靶/触点抓取表/键盘抓取），全部在此集中
 * 摘除，语义为 Qt 的超集且两路径一致。 */
void XWidget_deactivateInputRegistrations(XWidget* self)
{
    if (!self) return;
    if (g_focusWidget == self)
        XWidget_clearFocusBase(self, XFocusReason_Other);
    if (g_mouseGrabWidget == self)
        g_mouseGrabWidget = NULL;
    if (g_mouseGrabWindowScopeWidget == self)
        g_mouseGrabWindowScopeWidget = NULL; /* 窗口域抓取随控件消亡。 */
    /* 【批2 new-code#5 2026-11-06】带光标抓取随控件消亡：清持有标记并
       释放保存槽（控件即亡，还原无意义，防槽泄漏/悬垂）。 */
    if (g_mouseGrabCursor == self) {
        g_mouseGrabCursor = NULL;
        if (g_mouseGrabSavedCursor) {
            XClassDelete((XClass*)g_mouseGrabSavedCursor);
            g_mouseGrabSavedCursor = NULL;
        }
        g_mouseGrabHadCursor = false;
    }
    if (g_buttonDownWidget == self)
        g_buttonDownWidget = NULL; /* 隐式抓取（qt_button_down 同款）。 */
    /* 全表遍历摘除该控件全部触点抓取表项（per-id 表；多触点抓取同一
       控件时单指针比较会漏摘其余表项）。 */
    xwidget_touchGrabRemoveWidget(self);
    if (g_keyboardGrabWidget == self)
        g_keyboardGrabWidget = NULL;
}

/** @brief 递归设置显式可见状态并沿树传播 SHOW/HIDE 事件。 */
static void XWidget_setExplicitVisibleRecursive(XWidget* self, bool visible,
                                                bool topLevel){
    bool oldVisible;
    const XWidget* parent;
    bool newVisible;
    if (!self) return;
    oldVisible = (self->m_visible != 0);
    self->m_explicitShow = visible ? 1 : 0;
    /* 显式 show/hide 同步 Qt::WA_WState_Hidden 位（对标 QWidget::setVisible）。 */
    XWidget_attrSet(&self->m_attributes, XWidgetAttribute_WState_Hidden,
                    !visible);
    if (topLevel) {
        newVisible = visible;
    } else {
        parent = (const XWidget*)XObject_parent((XObject*)self);
        newVisible = visible && (!parent || (parent->m_visible != 0));
    }
    self->m_visible = newVisible ? 1 : 0;
    if (newVisible != oldVisible) {
        if (newVisible) {
            XWidget_sendShowHide(self, true);
#if XLAYOUT_ON
            /* [布局联动 2026-10-29] 对标 Qt QWidgetPrivate::show_helper：
             * show 后父布局须重排——控件从「隐藏（布局条目 empty、不占
             * 主轴空间）」转为可见，若不失效父布局，几何仍按空条目
             * 分配（症状：控件可见但叠在原点、彼此重叠）。 */
            {
                const XWidget* p = (const XWidget*)XObject_parent((XObject*)self);
                if (p && p->m_layout) {
                    XLayout_invalidate(p->m_layout);
                    XLayout_activate(p->m_layout);
                }
            }
#endif /* XLAYOUT_ON */
        } else {
            XWidget_deactivateInputRegistrations(self);
            XWidget_sendShowHide(self, false);
        }
    }
    XWidget_propagateVisibility(self, oldVisible);
}

/** @brief 可见变化时向子树传播 SHOW/HIDE 事件并修正焦点/脏区。 */
static void XWidget_propagateVisibility(XWidget* self, bool changedFromVisible)
{
    const XVector* children;
    size_t n;
    size_t i;
    if (!self) return;
    if (self->m_visible) {
        /* 显示：若窗口句柄存在且 PendingUpdate 则投递 PAINT。 */
        if (self->m_windowHandle &&
            (XWidget_attrTest(&self->m_attributes, XWidgetAttribute_PendingUpdate))) {
            if (!XWidget_postPaintEvent(self))
                XWidget_attrSet(&self->m_attributes,
                                XWidgetAttribute_PendingUpdate, false);
        }
    } else {
        /* 隐藏：清空焦点并派发 HIDE 事件。 */
        if (g_focusWidget == self)
            XWidget_clearFocusBase(self, XFocusReason_Other);
    }
    children = XObject_children((XObject*)self);
    n = children ? XVector_size_base((const XContainer*)children) : 0;
    for (i = 0; i < n; ++i) {
        XObject* child = *(XObject**)XVector_at_base(children, (int64_t)i);
        XWidget* widget;
        bool oldVisible;
        bool newVisible;
        if (!child || !child->m_is_widget) continue;
        widget = (XWidget*)child;
        /* 顶层窗口子控件不随父控件可见性传播（对标 showChildren 跳过 isWindow）。 */
        if (widget->m_isWindow) continue;
        oldVisible = (widget->m_visible != 0);
        if (self->m_visible) {
            /* 父显示：自动显示“从未显式隐藏”的子控件（对标 QWidgetPrivate::showChildren）。 */
            if (XWidget_attrTest(&widget->m_attributes,
                                 XWidgetAttribute_WState_Hidden))
                continue;
            widget->m_explicitShow = 1;
            newVisible = true;
        } else {
            /* 父隐藏：仅取消生效可见，保留显式状态（isHidden 仍为 false）。 */
            newVisible = false;
        }
        if (newVisible == oldVisible) continue;
        widget->m_visible = newVisible ? 1 : 0;
        if (newVisible) {
            if (widget->m_windowHandle) {
                if (!XWidget_postPaintEvent(widget))
                    XWidget_attrSet(&widget->m_attributes,
                                    XWidgetAttribute_PendingUpdate, false);
            }
            XWidget_sendShowHide(widget, true);
        } else {
            if (g_focusWidget == widget)
                XWidget_clearFocusBase(widget, XFocusReason_Other);
            XWidget_sendShowHide(widget, false);
        }
        XWidget_propagateVisibility(widget, oldVisible);
    }
    (void)changedFromVisible;
}

/** @brief 投递 SHOW/HIDE 事件到控件事件入口。
 *  @note  必须经 XWidget_sendEvent（先跑事件过滤器）而非直投
 *         XWidget_event_base：Qt 6.8 `QWidget::setVisible` 的显隐事件走
 *         `QCoreApplication::sendEvent`（qwidget.cpp:8071-8072 / 8205），
 *         即 notify 的「接收者事件过滤器优先」段。XFocusFrame 正是靠
 *         `eventFilter(目标)` 收 Hide→hide()（qfocusframe.cpp:254-256），
 *         2026-11-11 对齐测试 XFocusFrame.followsTargetEvents 实测：绕过
 *         过滤器时目标隐藏后框体仍留在屏上。 */
static void XWidget_sendShowHide(XWidget* self, bool visible)
{
#if XWINDOWEVENT_ON
    if (!self) return;
    if (visible) {
        XShowEvent event;
        XShowEvent_init(&event, XEVENT_TYPE_SHOW);
        XWidget_sendEvent(self, (XEvent*)&event);
        XClassDeinit(&event);
    } else {
        XHideEvent event;
        XHideEvent_init(&event, XEVENT_TYPE_HIDE);
        XWidget_sendEvent(self, (XEvent*)&event);
        XClassDeinit(&event);
    }
#else /* !XWINDOWEVENT_ON */
    (void)self;
    (void)visible;
#endif /* XWINDOWEVENT_ON */
}

/** @brief 发送事件到控件事件入口（事件由调用方持有并在派发后原地复用）。
 *  @note  [Qt 对齐 2026-10-30] 补上 QCoreApplication::sendEvent →
 *         notifyInternal2/notify 的「接收者事件过滤器」段
 *         （qcoreapplication.cpp）：装在控件上的事件过滤器必须先于控件
 *         自身的 event() 观到事件，返回 true 即吞掉、不再投递给接收者。
 *         此前本函数越过 notify 直投 XWidget_event_base，于是框架内部
 *         自动派发的加工事件（Resize/Move/Show/Hide、鼠标与触摸传播链、
 *         合成的 Enter/Leave…）一律逃过过滤器——Qt 里靠「子件加工事件
 *         过滤器」维系的构件关系在本框架全部扑空，典型者 QScrollArea：
 *         它对内容件装 Resize 过滤器来维护滚动条范围与显隐
 *         （qscrollarea.cpp:250 installEventFilter、284-286 eventFilter
 *         → updateScrollBars），本框架内容件被 resize 后滚动区收不到任何
 *         通知，range/显隐停在旧值——左侧导航由高分类切到矮分类时滚条不
 *         消失、矮切高时不出现（2026-10-30 截图实测），唯有改动窗口大小
 *         触发滚动区自身 resize 才顺带刷新。仅当该控件确实装了过滤器时
 *         才多走这一段；未装过滤器的控件与改前逐分支等价（零行为差、
 *         零开销）。
 *  @warning XVector_at_base 返回的是**槽位地址**（XVector_At_Base 宏才
 *           解引用），取过滤器指针须再取一层；直接把槽位地址当对象指针
 *           会在首次回调时跳到野地址。 */
static void XWidget_sendEvent(XWidget* self, XEvent* event)
{
    XVector* filters;
    if (!self || !event) return;
    filters = self->m_class.m_filters;
    if (filters) {
        size_t i;
        for (i = 0; i < XVector_size_base(filters); ++i) {
            XObject** slot = (XObject**)XVector_at_base(filters, (int64_t)i);
            XObject* filter = slot ? *slot : NULL;
            if (!filter) continue;
            /* 同 Qt notify：过滤器吃掉事件即提前止步（返回 true）。 */
            if (XObject_eventFilter_base(filter, (XObject*)self, event))
                return;
            /* 过滤器可能就地反注册自身甚至销毁接收者：每轮重取列表。 */
            filters = self->m_class.m_filters;
            if (!filters) break;
        }
    }
    XWidget_event_base(self, event);
}

/** @brief 沿父链累加控件原点，得出 self 在顶层后备存储中的偏移量。 */
static XPoint XWidget_accumulateOffset(const XWidget* self)
{
    XPoint out;
    XPoint_init(&out, 0, 0);
    if (!self) return out;
    {
        const XWidget* w = self;
        while (w && !w->m_isWindow) {
            out.x += w->m_windowRect.x;
            out.y += w->m_windowRect.y;
            /* 【二轮对齐 2026-11-06】经 XWidget_parentWidget 取父（与
             * XWidget_topLevel 同口径）：绕过控件 API 挂非控件父时，裸
             * XObject_parent 上溯会按 XWidget* 解引用非控件结构体
             * （越界读 m_isWindow/m_windowRect）。Qt 父链遍历一律经
             * parentWidget()（仅控件可挂父；qwidget.cpp:4219-4234
             * QWidget::mapTo 同口径）。 */
            w = XWidget_parentWidget(w);
        }
    }
    return out;
}

/**
 * @brief 沿父链查找生效的离屏重定向控件（XWidget_render/XWidget_grab 期间）。
 * @details XWidget_render/XWidget_grab 在绘制子树前把临时目标图像登记到
 *          重定向控件的 m_offscreenTarget，调用结束即复位；绘制过程中子树
 *          内任意控件经 XWidget_paintImage/XWidget_paintOffset 取绘制目标
 *          与偏移时，沿父链找到最近的登记控件即可完成重定向。取最近者
 *          保证快照流程内的嵌套 render/grab（对更深的子控件）语义正确。
 * @param      self 起始控件；可为 NULL。
 * @return     最近的离屏重定向控件；无重定向返回 NULL。
 */
static const XWidget* xwidget_redirectRoot(const XWidget* self)
{
    const XWidget* node = self;
    while (node) {
        if (node->m_offscreenTarget) return node;
        node = (const XWidget*)XObject_parent((XObject*)node);
    }
    return NULL;
}

/**
 * @brief 取重定向根的 RenderFlags（XWidget_render_3/device 的显式 flags；
 *        其余入口按 Qt 缺省）。
 * @details 由 xwidget_paintTreeRec 在已取到 xwidget_redirectRoot 后读取，
 *          供其区分「本控件是重定向根（自身遮罩按 IgnoreMask、子控件按
 *          DrawChildren）」与「本控件是重定向根的后代（遮罩恒生效）」。
 *          嵌套 render/grab 时内层 flags 生效——与 m_offscreenTarget 的
 *          嵌套保存/恢复语义一致。
 * @param      redirectRoot xwidget_redirectRoot 的返回值；可为 NULL。
 * @return     重定向根的 flags；无重定向返回 0（无绘制影响：无重定向时
 *             paintTreeRec 不走这些分支）。
 */
static XWidgetRenderFlags xwidget_redirectFlags(const XWidget* redirectRoot)
{
    return redirectRoot ? redirectRoot->m_offscreenFlags : 0u;
}

/** @brief Qt QWidget::render/grab 的缺省 RenderFlags（DrawWindowBackground
 *         | DrawChildren；qwidget.cpp:5724-5727 只在这些位置位时分别映射
 *         DrawAsRoot / DrawRecursive）。 */
#define XWIDGET_RENDER_FLAGS_DEFAULT \
    ((XWidgetRenderFlags)(XWidgetRenderFlag_DrawWindowBackground | \
                          XWidgetRenderFlag_DrawChildren))
/** @brief Qt QWidget::grab 的 RenderFlags（qwidget.cpp:5246：缺省三件套 +
 *         IgnoreMask）。 */
#define XWIDGET_RENDER_FLAGS_GRAB \
    ((XWidgetRenderFlags)(XWIDGET_RENDER_FLAGS_DEFAULT | \
                          XWidgetRenderFlag_IgnoreMask))
/** @brief 内部位：本次离屏重定向**允许**按 DrawWindowBackground 回填
 *         Window 底（只写进 m_offscreenFlags，无公开 getter）。
 * @details 对标 Qt QWidgetPrivate::drawWidget 的 paintBackground 调用点
 *          （qwidget.cpp:2288-2303）：只有 render/grab 这类**公开入口**才把
 *          DrawWindowBackground 映射为 DrawAsRoot（qwidget.cpp:5724-5725），
 *          且只对传入的根控件生效（递归子控件时 `flags & ~DrawAsRoot`，
 *          qwidget.cpp:5655）。X 侧由此位区分「公开 render 入口的重定向根」
 *          与内部取图（静态层画布=子树输出 over 透明、效果源快照=Qt
 *          pixmap() 口径）——后者不置位，语义同 Qt 的 DrawChildren-only
 *          取源，不受 DrawWindowBackground 影响。
 *          0x80000000 不在公开 XWidgetRenderFlag 值域（0x01/0x02/0x04）内。 */
#define XWIDGET_RENDER_FLAG_INTERNAL_FILL_WINDOW 0x80000000u

/**
 * @brief 经典后备存储绘制偏移（accumulateOffset 减去后备存储绘制原点）。
 * @details XWidget_paintOffset 的历史语义。XWidget_render/XWidget_grab
 *          引入离屏重定向后，绘制期取偏移须走重定向分支；而 update() 折算
 *          顶层脏区（XWidget_addDirtyRegion）在重定向期间也必须继续按
 *          顶层后备存储坐标累计，因此脏区路径改用本函数固定旧行为。
 * @param      self 目标控件；可为 NULL。
 * @return     self 局部坐标到顶层后备存储坐标的平移量。
 */
static XPoint xwidget_backingPaintOffset(const XWidget* self)
{
    XPoint offset = XWidget_accumulateOffset(self);
#if XBACKINGSTORE_ON && XPLATFORMBACKINGSTORE_ON && XPLATFORMINTEGRATION_ON
    XBackingStore* store = XWidget_backingStore(self);
    if (store) {
        XPoint origin = XBackingStore_paintOrigin(store);
        offset.x -= origin.x;
        offset.y -= origin.y;
    }
#endif /* XBACKINGSTORE_ON && XPLATFORMBACKINGSTORE_ON && XPLATFORMINTEGRATION_ON */
    return offset;
}

/** @brief XRegion 内全部矩形平移（原地）。 */
static void XRegion_translateInline(XRegion* region, int dx, int dy)
{
    int i;
    if (!region || (dx == 0 && dy == 0)) return;
    for (i = 0; i < region->count; ++i) {
        region->rects[i].x += dx;
        region->rects[i].y += dy;
    }
}

/** @brief 区域与矩形求交并写入已有输出区域。 */
static void XRegion_intersectRectInto(const XRegion* region, const XRect* rect,
                                      XRegion* out)
{
    int i;
    if (!out) return;
    XRegion_clear(out);
    if (!region || !rect || XRect_isEmpty(rect)) return;
    for (i = 0; i < region->count; ++i) {
        XRect r = XRect_intersected(&region->rects[i], rect);
        if (!XRect_isEmpty(&r)) XRegion_addRect(out, &r);
    }
}

/** @brief 两个区域求交并写入已有输出区域；调用方保证 out 不与输入别名。 */
static void XRegion_intersectInto(const XRegion* lhs, const XRegion* rhs,
                                  XRegion* out)
{
    int i;
    int j;
    if (!out) return;
    XRegion_clear(out);
    if (!lhs || !rhs) return;
    for (i = 0; i < lhs->count; ++i)
        for (j = 0; j < rhs->count; ++j) {
            XRect r = XRect_intersected(&lhs->rects[i], &rhs->rects[j]);
            if (!XRect_isEmpty(&r)) XRegion_addRect(out, &r);
        }
}

/** @brief      首显未定位的顶层窗口定位（对标 QWidgetPrivate::adjustPosition）。
 *  @details    Qt 规则：显式 move()/setGeometry() 过的顶层窗口采用调用方
 *              给定的位置；否则首显时按序取——①有父控件：以父窗口客户
 *              区中心为落点（上下左右居中，QDialog 系语义）；②无父控件：
 *              主屏 availableGeometry 居中。XWidget_init 为顶层预置几何
 *              (0,0,640,480)，而平台窗口几何语义是"客户区矩形"（win32
 *              后端经 AdjustWindowRectEx 让原生框架顶到客户区上方）——
 *              默认落点 (0,0) 使 WS_OVERLAPPEDWINDOW 标题栏整条越过屏
 *              幕上沿：高级控件页"打开主窗口"弹出的 XMainWindow 实测
 *              菜单栏贴屏幕顶边、标题/最小化/关闭不可见不可拖。
 *              仅修正从未定位过的窗口（XWidgetAttribute_Moved 未置位），
 *              显式 move/setGeometry 过的窗口（含菜单/弹层，弹出前均已
 *              定位）零变化。 */
static void xwidget_adjustPositionOnFirstShow(XWidget* top)
{
    XWidget* parentTop;
    XScreen* screen;
    XRect avail;
    if (!top || !top->m_isWindow) return;
    if (XWidget_testAttribute(top, XWidgetAttribute_Moved)) return;
    /* ① 有父控件：父窗口客户区中心为落点。窗口几何即全局坐标，
     *    无需折算父系偏移；父窗口尚未显示时其几何为预置值，落点
     *    无意义但不致命（对标 Qt 同路径行为）。 */
    parentTop = XWidget_topLevel(XWidget_parentWidget(top));
    if (parentTop && parentTop != top) {
        XWidget_move(top,
                     parentTop->m_windowRect.width > top->m_windowRect.width
                         ? parentTop->m_windowRect.x +
                               (parentTop->m_windowRect.width -
                                top->m_windowRect.width) / 2
                         : parentTop->m_windowRect.x,
                     parentTop->m_windowRect.height > top->m_windowRect.height
                         ? parentTop->m_windowRect.y +
                               (parentTop->m_windowRect.height -
                                top->m_windowRect.height) / 2
                         : parentTop->m_windowRect.y);
        /* 自动放置不是显式定位（对标 QDialog::showEvent 在 adjust 后
         * setAttribute(WA_Moved,false)）：复位 Moved，后续 show（如对
         * 话框 updateSize 定尺寸后的 showEvent 重居中）仍可再修位；
         * 用户显式 move/setGeometry 的窗口不经本函数（入口已挡）。 */
        XWidget_setAttribute(top, XWidgetAttribute_Moved, false);
        return;
    }
#if XGUIAPPLICATION_ON && XSCREEN_ON
    /* ② 无父控件：主屏可用区居中。 */
    screen = XGuiApplication_primaryScreen();
    if (!screen) return;
    avail = XScreen_availableGeometry(screen);
    if (avail.width <= 0 || avail.height <= 0) return;
    XWidget_move(top,
                 avail.width > top->m_windowRect.width
                     ? avail.x + (avail.width - top->m_windowRect.width) / 2
                     : avail.x,
                 avail.height > top->m_windowRect.height
                     ? avail.y + (avail.height - top->m_windowRect.height) / 2
                     : avail.y);
    XWidget_setAttribute(top, XWidgetAttribute_Moved, false);
#endif
}

/* ==================== _q_platform_ 动态属性转发 ==================== */

/** @brief 平台属性前缀（对标 Qt 6.8 qwidget.cpp:1297 / :9405 的
 *         "`_q_platform_`"，qstrncmp 比较前 12 字节）。 */
#define XWIDGET_PLATFORM_PROPERTY_PREFIX "_q_platform_"
/** @brief 平台属性前缀比较长度（Qt 两处硬编码 12）。 */
#define XWIDGET_PLATFORM_PROPERTY_PREFIX_LEN 12

/** @brief 是否为平台属性名（对标 Qt `!qstrncmp(name, "_q_platform_", 12)`）。
 *  @param nameUtf8 UTF-8 属性名；NULL（含 XString 空串经 toUtf8 归一成
 *         NULL 的情形）返回 false。 */
static bool xwidget_isPlatformPropertyName(const char* nameUtf8)
{
    return nameUtf8 != NULL &&
           strncmp(nameUtf8, XWIDGET_PLATFORM_PROPERTY_PREFIX,
                   XWIDGET_PLATFORM_PROPERTY_PREFIX_LEN) == 0;
}

/** @brief 把控件上的一条 `_q_platform_*` 动态属性同步到原生窗口对象。
 *  @param self     源控件（动态属性的持有者）。
 *  @param window   目标窗口对象（XWidgetWindow，XWindow→XObject 派生，
 *                  动态属性表即 Qt 的 QWindow::setProperty 落点）。
 *  @param nameUtf8 属性名（UTF-8）；非平台前缀直接返回。
 *
 *  @details 对标 Qt 6.8 qwidget.cpp:9406 `windowHandle()->setProperty(
 *           propName, property(propName))`：
 *           - 控件侧**有值**⇒ 造一份值副本写到窗口对象（`XObject_setProperty`
 *             无条件接管 value 所有权，直接交出控件借用的 XVariant* 会双释放
 *             ——XObject.h「所有权与返回值解耦」契约）；
 *           - 控件侧**无值**（`setProperty(name, NULL)` 删除后的事件）⇒
 *             传 NULL 删除窗口对象上的同名属性（Qt 侧 `property()` 返回
 *             无效 QVariant，QObject::setProperty 语义即删除）。
 *          调用点只在本文件的建窗/事件两处，属内部工具，故 static。 */
static void xwidget_forwardPlatformProperty(XWidget* self, XWindow* window,
                                            const char* nameUtf8)
{
    XString key;
    XVariant* borrowed = NULL;
    XVariant* value = NULL;
    if (!self || !window || !xwidget_isPlatformPropertyName(nameUtf8))
        return;
    XString_init(&key);
    if (!XString_assign_utf8(&key, nameUtf8)) {
        XClassDeinit((XClass*)&key);
        return;
    }
    borrowed = XObject_property_const((const XObject*)self, &key);
    if (borrowed) {
        value = XVariant_create_copy(borrowed);
        /* 值副本分配失败（OOM）⇒ 跳过本条，**不得**把「拷贝失败」退化
         * 成「删除窗口对象上的属性」（value==NULL 是删除语义）。 */
        if (!value) {
            XClassDeinit((XClass*)&key);
            return;
        }
    }
    /* value 为 NULL 时即「删除窗口对象上的同名属性」；所有权总由
     * XObject_setProperty 接管，本函数不再释放。 */
    (void)XObject_setProperty((XObject*)window, &key, value);
    XClassDeinit((XClass*)&key);
}

/** @brief 建窗时批量转发 `_q_platform_*` 动态属性（Qt create() 的同款循环）。
 *  @param top   顶层控件。
 *  @param window 新建的桥接窗口对象。
 *  @note 取借用名表（`_const`）而非 Qt 的按值 `dynamicPropertyNames()`：
 *        循环体只写**窗口对象**的属性表，源控件的名表不会被改动，
 *        借用遍历无迭代器失效风险。 */
static void xwidget_forwardPlatformPropertiesOnCreate(XWidget* top,
                                                      XWindow* window)
{
    const XVector* names;
    size_t i;
    size_t n;
    if (!top || !window)
        return;
    names = XObject_dynamicPropertyNames_const((const XObject*)top);
    if (!names)
        return;
    n = XContainer_size_base((const XContainer*)names);
    for (i = 0; i < n; ++i) {
        XString** namePtr = (XString**)XContainerDataAddr(names);
        const char* nameUtf8;
        if (!namePtr[i])
            continue;
        nameUtf8 = XString_toUtf8(namePtr[i]);
        if (xwidget_isPlatformPropertyName(nameUtf8))
            xwidget_forwardPlatformProperty(top, window, nameUtf8);
    }
}

/** @brief 创建并登记顶层桥接窗口（惰性；窗口对象由本控件拥有）。 */
static XWidgetWindow* XWidget_createWindow(XWidget* top)
{
    XWidgetWindow* win;
    XWindow* window;
    if (!top || top->m_windowHandle) return top ? top->m_windowHandle : NULL;
    win = (XWidgetWindow*)XMemory_malloc(sizeof(XWidgetWindow),
                                         XCLASS_DEFAULT_MEMORY_TYPE);
    if (!win) return NULL;
    XMemset(win, 0, sizeof(XWidgetWindow));
    XWindow_init(&win->m_base);
    XClassSetVtable(win, XWidgetWindow);
    Set_Class_Memory(win, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(win, true);
    win->m_widget = top;
    top->m_windowHandle = win;

    /* 对标 Qt 6.8 QWidgetPrivate::create()（qwidget.cpp:1296-1299）：原生
     * 窗口对象就绪后，把控件上所有 `_q_platform_` 前缀的动态属性逐个拷到
     * 窗口对象（`win->setProperty(name, q->property(name))`）。Qt 在建平台
     * 窗（win->create()）之前做；本框架对标同序——建窗函数内尚未调用
     * XWindow_winId，平台后端首次创建原生窗时属性已就位。值由窗口对象
     * 另行接管（副本），控件侧属性保持原样。 */
    xwidget_forwardPlatformPropertiesOnCreate(top, (XWindow*)win);

    window = (XWindow*)win;
    XWindow_setFlags(window, (XWindowFlags)top->m_windowFlags);
#if XWIDGET_ON && XWINDOW_ON && XSTYLE_ON && XWINDOWEVENT_ON
    /* CSD 抑制位预置：原生平台窗在本函数内创建，早于本函数尾部的
     * XWindowDecoration_syncWindow 兜底刷新；必须先落抑制位，平台后端
     * 首次组装 _MOTIF_WM_HINTS 才能抑制原生 WM 装饰（与框架自绘条
     * 不出现双栏）。 */
    XWindow_setCsdFrameSuppressed(window, XWindowDecoration_activeFor(top));
#endif
    if (top->m_windowTitle)
        XWindow_setTitle(window, top->m_windowTitle);
    /* 图标文本补推（对标 Qt 6.8 qwidget.cpp:1233-1234：create 时把已存的
       iconText 经 setWindowIconText_helper 展开 [*] 后落平台）。展开与
       标题同源（xwidget_applyModifiedMarker 对标 qt_setWindowTitle_
       helperHelper，qwidget.cpp:6072-6077）。空文本跳过——清空语义由
       显式 setWindowIconText 触发。 */
    if (top->m_windowIconText) {
        XString* marked = xwidget_applyModifiedMarker(top,
                                                      top->m_windowIconText);
        XWindow_setIconText(window, marked ? marked : top->m_windowIconText);
        XWidget_freeString(&marked);
    }
    XWindow_setIcon(window, &top->m_icon);
    if (top->m_windowFilePath)
        XWindow_setFilePath(window, top->m_windowFilePath);
    XWindow_setOpacity(window, top->m_windowOpacity);
    if (top->m_mask.count > 0)
        XWindow_setMask(window, &top->m_mask);
    XWindow_setModality(window, top->m_windowModality);
    XWindow_setMinimumSize(window, &top->m_minimumSize);
    XWindow_setMaximumSize(window, &top->m_maximumSize);
    /* 【先几何后状态 2026-10-28·昆仑通态复位冻结根修】挂起窗口态的补
     * 应用必须在 setGeometry **之后**：进入最大化/全屏的软件路径会把
     * 「当前几何」存为 normalGeometry（对标 QWidget::normalGeometry 的
     * 正常态记账）——先状态后几何时存到的是 XWindow_init 的 0×0 且被
     * 标记有效；此后复位默认/用户退出全屏走 showNormal 恢复 0×0：
     * 窗口零尺寸 ⇒ 输入泵命中全失（事件静默丢弃）+ 零尺寸窗零重绘
     * ⇒「界面冻结但轮询/光标照常」（--fullscreen 启动后点复位 100%
     * 复现，窗化启动不复现）。Qt 建平台窗同为先 crect 后 state
     * （QWidgetWindow 构造序）。 */
    XWindow_setGeometry(window, top->m_windowRect.x, top->m_windowRect.y,
                        top->m_windowRect.width, top->m_windowRect.height);
    XWindow_setWindowStates(window, top->m_windowState);
#if XWINDOW_ON
    /* 对标 Qt 顶层窗口 owner 链路（qwindowswindow.cpp:784-786 顶层以
       transient parent 为 owner）：取父控件链顶层已存在的桥接窗口登记
       为 transient parent（QDialog 文档 qdialog.cpp:365「share the
       parent's taskbar entry」；win32 后端建 HWND 时经
       XPlatformNativeWindow_create 以其作 hWndParent，任务栏合并与
       「对话框在父之上」Z 序由原生兜底）。父窗未建时留空，与 Qt 行为
       一致（惰性建窗次序下后建者才登记）。
       【弹层族 owner 缺口收口】弹层控件按设计无父控件（XDateTimeEdit
       xdtPopup_create / XComboBox 下拉视图均 NULL 父），父链走空即无
       owner——win32 下 WS_POPUP 无 owner 没有任何 Z 序保护：主窗一次
       激活/raise 就把弹层压到主窗之后（弹层被埋后点击落主窗，弹层会
       话抓取按 believed 几何换算必错位）。回退口径：父链找不到 owner
       且窗口类型为 Popup/Tool 时取应用当前焦点窗口——弹层总是「开它的
       人持焦点」时创建，focusWindow 即 opener（submenu 链取父弹层，
       与 Qt 同构）；焦点窗口为空（无窗口系统/极端时序）时保持无
       owner，行为与改前一致。 */
    {
        XWidget* owner = XWidget_parentWidget(top);
        while (owner && !owner->m_windowHandle)
            owner = XWidget_parentWidget(owner);
        if (owner && owner->m_windowHandle) {
            XWindow_setTransientParent(window,
                                       (XWindow*)owner->m_windowHandle);
        } else {
            XWindowFlags typeMask = (XWindowFlags)XWindowType_TypeMask;
#if XGUIAPPLICATION_ON
            if ((XWindow_flags(window) & typeMask) == XWindowType_Popup ||
                (XWindow_flags(window) & typeMask) == XWindowType_Tool) {
                XWindow* fw = XGuiApplication_focusWindow();
                /* [弹窗随转·owner 兜底 2026-10-18] focusWindow（XWindow
                   层）为空时再取控件层焦点（appFocusWidget）的顶层：
                   X11 平台窗口焦点依赖 WM FocusIn（Xvfb/无 WM/首帧前
                   恒缺），而鼠标 press 的集中移焦（dispatchPointerEvent
                   按 ClickFocus 位 setFocusReason）早于弹层建柄把
                   g_focusWidget 置为 opener——「开弹层的人刚被点击」
                   时控件层焦点必然就位（对标 Qt：QComboBoxPrivate-
                   Container 的窗口 transientParent 由 widget 父子关系
                   保证，与平台焦点无关；本框架弹层无父控件，以控件层
                   焦点作 opener 源是同义替身）。owner 缺失的连锁后果=
                   弹层不继承 opener 内容旋转角（重开恒持首开角，10-18
                   目验①实锚：demo 弹窗 170x82+376+449 恒不随转）+Z 序
                   失保护。两路皆空才维持无 owner（改前口径）。 */
                if (!fw) {
                    XWidget* focusW = XWidget_appFocusWidget();
                    XWidget* focusTop =
                        focusW ? XWidget_topLevelWidget(focusW) : NULL;
                    if (focusTop && focusTop->m_windowHandle &&
                        (XWidget*)window != focusTop->m_windowHandle)
                        fw = (XWindow*)focusTop->m_windowHandle;
                }
                if (fw && fw != window)
                    XWindow_setTransientParent(window, fw);
            }
#endif /* XGUIAPPLICATION_ON */
        }
    }
#endif /* XWINDOW_ON */
#if XCURSOR_ON
    if (top->m_cursor && XWindow_setCursor)
        XWindow_setCursor(window, top->m_cursor);
    /* 惰性建窗补生效：setCursor 先于窗口创建时（平台后端尚未注册或
       winId 未就绪而静默），窗口建立后补做一次原生应用。
       [2026-10-28] 经生效口下发（覆盖光标优先）；无覆盖且无控件光标
       时走清除通道（新建窗口本就无光标，等价无副作用）。 */
    (void)XCursor_applyEffectiveToWindow((uintptr_t)XWindow_winId(window),
                                         top->m_cursor);
#endif /* XCURSOR_ON */
#if XAPPLICATION_ON && XGUIAPPLICATION_ON
    XApplication_registerTopLevelWidget(top);
#endif /* XAPPLICATION_ON */
#if XWIDGET_ON && XWINDOW_ON && XSTYLE_ON && XWINDOWEVENT_ON
    /* 桥接窗口就绪后落盘窗口装饰保留边距（frameMargins 从占位零变为
       真实标题栏高度；桌面 WM 路径保持零）。 */
    XWindowDecoration_syncWindow(top);
#endif
    return win;
}

/** @brief 销毁顶层桥接窗口并归还注册表项。
 *  @param defer true=事件循环归还后回收窗口结构体（运行期路径：控件
 *         处理器内 setParent/setWindowFlags 即在自身事件/信号发射帧上
 *         删窗口，同步删 UAF，延迟回收，对标 Qt deleteLater 语义）；
 *         false=立即回收（仅限析构路径）。 */
static void XWidget_destroyWindow(XWidget* top, bool defer)
{
    XWindow* window;
    if (!top || !top->m_windowHandle) return;
#if XAPPLICATION_ON && XGUIAPPLICATION_ON
    XApplication_unregisterTopLevelWidget(top);
#endif /* XAPPLICATION_ON */
    window = (XWindow*)top->m_windowHandle;
    XWindow_destroy(window);
    /* [逐窗会话 P2 2026-11-25] 窗口销毁主挂钩：显式释放该窗 GPU 会话
       （XGpuRenderBackend_releaseForWindow 内部栈/帧表双查：无引用即
       立即销毁，仍被借用则置 zombie 推迟；XWindow_destroy 已清 winId，
       其余销毁路径由 acquire 命中时的 winId 校验惰性兜底）。defer 与
       同步两路都经本函数，一处挂钩覆盖（P2 修订）。 */
    XGpuRenderBackend_releaseForWindow(window);
    /* 句柄先置空再释放：delete_base→deinit→removeWindow 的退出策略链
       （XDialog_done 兜底→close→setVisible）会重入 widget 路径，stale
       句柄会把 setVisible/无障碍通知摸回半析构桥接窗（StateChanged→
       winId→惰性建柄→复活登记，悬垂根因一环）。先断 widget→window
       通道，析构重入只能看到 NULL。 */
    top->m_windowHandle = NULL;
    /* [双向摘链 2026-10-25] widget→window 已断，window→widget（借用
     * 指针 m_widget）必须同拍断开：defer 路径桥接窗经 deleteLater 晚
     * 一圈消亡，期间收到任何迟到事件（如新窗 WM_SETFOCUS 触发
     * handleFocusWindowChanged 向本窗补发的 FOCUS_OUT——焦点登记已由
     * XWindow_destroy 对齐 Qt destroy() 先行摘除，此处为第二道防线）
     * 时，VXWidgetWindow_event 取 m_widget 转发即对已释放控件解引用
     * （GPU 回归 test_toolbar_ext_contract 实测 AV，WER dump 抓栈：
     * XObject_event_base←VXWidgetWindow_event←…←
     * XWindowSystemInterface_handleFocusWindowChanged←xpwn_wndProc）。
     * 置 NULL 后 !top 分支回落 XWindow 父类事件槽，语义与
     * Qt「窗口不孤存活于控件」不变量一致。 */
    ((XWidgetWindow*)window)->m_widget = NULL;
    /* 桥接窗口由 create_ex 堆分配，销毁后必须同时归还结构体；删除可能
       处于对象自身事件/信号发射帧（控件处理器内 setParent/setWindowFlags
       即在自身派发栈上删窗口），同步删 UAF，延迟回收（对标 Qt
       deleteLater 语义）；析构路径无重入风险，保持同步归还。 */
    if (defer) {
        /* 延迟回收前先摘除事件队列中已投递给本桥接窗口的存量事件
           （PAINT/RESIZE/SHOW/HIDE 等，接收者即本窗口对象，见
           XWidget_postPaintEvent 以 m_windowHandle 为 receiver）：这些
           事件可能排在低优先级的 DeferredDelete 之后派发——对象已按
           deleteLater 兑现回收，随后派发即对已释放内存写占位位
           （实测 XGuiRegression test_dock_float_cycle_leak 停靠/浮动
           循环崩溃：回停靠 destroyWindow(defer) 后，同拍排队的旧
           PAINT 在桥接窗回收后才派发，VXWidgetWindow_event 清
           m_paintEventPosted 即 AV）。对标 Qt 销毁口径：对象消亡前
           QCoreApplication::removePostedEvents 先清队，入队事件不得
           迟于对象消亡派发。次序必须先清队后补投 DeferredDelete：
           removePostedEvents(NONE) 会把刚投递的 DeferredDelete 一并
           摘除，反序则删除永不兑现。清队后再入队的来源（widget 句柄
           已先置 NULL、平台 wndProc 已随 XWindow_destroy 摘除）均已
           切断，无悬垂入队通道。 */
        XCoreApplication_removePostedEvents((XObject*)window,
                                            XEVENT_TYPE_NONE);
        XObject_deleteLater((XObject*)window);
    } else {
        XClassDelete((XClass*)window);
    }
}

/** @brief 焦点清空基础实现（发 FOCUS_OUT 并联动应用登记）。 */
static void XWidget_clearFocusBase(XWidget* self, XFocusReason reason)
{
#if XWINDOWEVENT_ON
    XFocusEvent event;
    if (!self || g_focusWidget != self) return;
    /* 对标 Qt 6.8（qwidget.cpp:6728-6729）：清焦**前**向旧焦点控件派发
     * FocusAboutToChange 事件（应用层可在焦点真正离开前做拦截/收尾）。
     * 本实现此前零派发点（XEVENT_TYPE_FOCUS_ABOUT_TO_CHANGE 已定义却
     * 全库无发送点）。 */
    {
        XEvent aboutToChange;
        XEvent_init(&aboutToChange, XEVENT_TYPE_FOCUS_ABOUT_TO_CHANGE);
        XWidget_sendEvent(self, &aboutToChange);
    }
    XFocusEvent_init(&event, XEVENT_TYPE_FOCUS_OUT, reason);
    /* 〔2026-11-21 对齐 Qt〕焦点事件也走 `XWidget_sendEvent`（**过滤器链先生效**），
     * 不再直投 `XWidget_event_base`。Qt 里所有事件都经
     * `QCoreApplication::notify` ⇒ 事件过滤器**先于**控件自身处理看到 FocusIn/
     * FocusOut（qcoreapplication.cpp 的 notify 派发次序）；本框架此前焦点事件
     * 绕过过滤器，导致两个真实后果：
     *   ① 焦点代理的**宿主**看不见代理的失焦 ⇒ 无法在失焦时结算
     *      （`XAbstractSpinBox` 的「未编辑失焦也要发 editingFinished」正是靠
     *      过滤器实现——直投实现时该分支全不可达，实测 0 次）；
     *   ② `XDateTimeEdit` 事件过滤器里的 `FOCUS_IN` 分支（程序性/Tab 获焦时
     *      全选 + 弹数字键盘）**是死代码**，从未执行。
     * 安全性：现有过滤器对焦点事件一律返回 false（XDateTimeEdit 与
     * XAbstractSpinBox 均在处理完后放行），故控件自身的 focusOutEvent 仍照常执行。
     * 同批把上面的 FOCUS_IN 派发点也一并改（见 XWidget_setFocus 路径）。 */
    XWidget_sendEvent(self, (XEvent*)&event);
    XClassDeinit(&event);
#else
    if (!self || g_focusWidget != self) return;
#endif /* XWINDOWEVENT_ON */
    g_focusWidget = NULL;
#if XAPPLICATION_ON && XGUIAPPLICATION_ON
    XApplication_setFocusWidget(NULL);
#endif /* XAPPLICATION_ON */
}

/** @brief 向子控件传播 Qt WA_Disabled 语义，保留子控件的显式禁用状态。 */
static void XWidget_propagateEnabled(XWidget* self, bool enabled)
{
    const XVector* children;
    size_t n;
    size_t i;
    if (!self) return;
    children = XObject_children((XObject*)self);
    n = children ? XVector_size_base((const XContainer*)children) : 0;
    for (i = 0; i < n; ++i) {
        XObject* child = *(XObject**)XVector_at_base(children, (int64_t)i);
        XWidget* widget;
        bool oldEnabled;
        bool newEnabled;
        XEvent event;
        if (!child || !child->m_is_widget) continue;
        widget = (XWidget*)child;
        /* 启用父控件时，显式禁用的子控件及其子树保持禁用；父控件
         * 禁用时仍需给所有子控件置 WA_Disabled，保持属性可观察性。 */
        if (enabled && XWidget_attrTest(&widget->m_attributes,
                                        XWidgetAttribute_ForceDisabled))
            continue;
        oldEnabled = XWidget_isEnabled(widget);
        widget->m_enabled = enabled ? 1 : 0;
        XWidget_attrSet(&widget->m_attributes, XWidgetAttribute_Disabled,
                        !enabled);
        newEnabled = XWidget_isEnabled(widget);
        if (oldEnabled != newEnabled) {
            XEvent_init(&event, XEVENT_TYPE_ENABLED_CHANGE);
            XWidget_event_base(widget, &event);
            XWidget_update(widget);
        }
        /* 【禁用时清焦 2026-11-05】对标 Qt 6.8（qwidget.cpp:3400-3411）：
         * 禁用祖先时逐子控件走 setEnabled_helper，并对命中焦点者先尝试
         * 把焦点顺延到下一个可聚焦子控件、失败才 clearFocus。此前 X 的
         * 传播只改属性位 → 焦点仍留在已禁用的后代控件上并继续收键。 */
        if (!enabled && g_focusWidget) {
            if (g_focusWidget == widget ||
                XWidget_isAncestor(widget, g_focusWidget)) {
                if (!XWidget_focusNextChild(widget))
                    XWidget_clearFocusBase(g_focusWidget, XFocusReason_Other);
            }
        }
        XWidget_propagateEnabled(widget, enabled);
    }
}

/** @brief 清除控件及其子树的 WA_UnderMouse 状态，并对悬停外观真翻转
 *         的控件差量补重绘。
 *  @details 原生窗边界 LEAVE 的清理口（桥接 VXWidgetWindow_event）。
 *           此前清位后无条件向顶层发 LEAVE、由其 update 整个
 *           contentsRect——win32 桌面指针在客户区与原生标题栏/边框间
 *           往返（WM_MOUSELEAVE↔窗口级 ENTER）即反复整窗标脏，独立
 *           原生窗消息框表现为持续闪烁。现沿子树比对 UnderMouse 翻
 *           转：仅声明悬停外观（XWidgetAttribute_Hover）且指针曾落于
 *           其上的控件各自 update（悬停高亮即时消除），其余控件静默
 *           清位、不产生脏区。 */
static void XWidget_clearUnderMouseRepaintHover(XWidget* self)
{
    const XVector* children;
    size_t n;
    size_t i;
    if (!self) return;
    if (XWidget_attrTest(&self->m_attributes, XWidgetAttribute_UnderMouse)) {
        XWidget_attrSet(&self->m_attributes, XWidgetAttribute_UnderMouse,
                        false);
        if (XWidget_attrTest(&self->m_attributes, XWidgetAttribute_Hover))
            XWidget_update(self);
    }
    children = XObject_children((XObject*)self);
    n = children ? XVector_size_base((const XContainer*)children) : 0;
    for (i = 0; i < n; ++i) {
        XObject* child = *(XObject**)XVector_at_base(children, (int64_t)i);
        if (child && child->m_is_widget)
            XWidget_clearUnderMouseRepaintHover((XWidget*)child);
    }
}

/** @brief 把局部区域折算到顶层坐标后并入顶层脏区。 */
/* ==================== 遮挡裁剪（对标 Qt 的不透明覆盖语义） ====================
 *
 * 问题（2026-10-31 用户口径）：性能悬浮层被停靠的屏幕键盘整块挡住后，
 * 它的 4Hz 自刷新仍按**自身矩形**入队脏区 ⇒ 每个刷新周期都产生一帧
 * 「只重画那块」的局部帧。该矩形落在键盘覆盖带内，局部帧在 GPU 呈现链上
 * 漏内容（实测：右下角整块回退成面板底色，键帽与悬浮层同时消失，空闲闸门
 * 下长期驻留）。语义上正确且更省的做法：**被不透明控件挡住的像素不参与
 * 刷新**。
 *
 * 三段实现与 Qt 6.8.3 逐项对应（qtbase/src/widgets/kernel/qwidget.cpp）：
 *   ① 不透明度派生 xwidget_isOpaque ↔ QWidgetPrivate::updateIsOpaque:2164
 *      （WA_OpaquePaintEvent / WA_PaintOnScreen / autoFillBackground+不透明
 *      刷 / isWindow+不透明 Window 刷；有图形特效一律判非不透明）。
 *   ② 不透明覆盖区 xwidget_appendOpaqueCoverage ↔ getOpaqueChildren:1997
 *      （不透明者取客户区矩形 ∩ 遮罩；非不透明者递归取其子件的不透明覆盖）。
 *   ③ 两处扣减：
 *      - 脏区入队 subtractChildren + subtractSiblings
 *        ↔ QWidget::visibleRegion:8716 = clipRect − opaqueChildren −
 *          opaqueSiblings（subtractOpaqueChildren:2027 / :2038，后者带
 *          「是窗口就不做」与 QT_NO_SUBTRACTOPAQUESIBLINGS 回退开关）；
 *      - 绘制期 paintTree 子件循环里扣「Z 序在上的不透明兄弟」
 *        ↔ QWidgetPrivate::paintSiblingsRecursive:5742 的 `wr -= crect`。
 *
 * 诊断回退：XGUI_DIRTY_NO_OCCLUSION=1（两处扣减同时停用，逐位回退旧口径）。
 */
/** @brief 遮挡裁剪诊断回退开关（=1 回退旧口径：不扣遮挡）。 */
/* 【遮挡裁剪挂起 2026-11-04】浮层子控件（落点指示器等）移位/显隐时，
 * 旧位的擦除失效走 parent 的 update——若 parent 的不透明子控件（面板/
 * 中央区）把旧位整块扣掉，则 PAINT 区域为空、无人重画 ⇒ 旧位浮层像素
 * 永留（真机：落点指示器换位残影）。挂起期内 addDirtyRegionEx 跳过
 * 「扣 opaqueChildren/opaqueSiblings」，让擦除失效畅通；仅包指示器
 * 更新链（面积=差带、频率=跨区换位），不影响 2026-10-31 卡顿战役的
 * 常规收益。 */
static int g_xwidgetOcclusionSuspend = 0;

void XWidget_suspendDirtyOcclusion(void)
{
    ++g_xwidgetOcclusionSuspend;
}

void XWidget_resumeDirtyOcclusion(void)
{
    if (g_xwidgetOcclusionSuspend > 0) --g_xwidgetOcclusionSuspend;
}

static bool xwidget_dirtyOcclusionDisabled(void)
{
    static int disabled = -1;
    if (disabled < 0) {
        const char* v = XSystem_environment("XGUI_DIRTY_NO_OCCLUSION");
        disabled = (v && *v && !(v[0] == '0' && v[1] == 0)) ? 1 : 0;
    }
    return disabled != 0;
}

/** @brief 入队直方图记账（按控件类名累计；表满后不再登记新类）。 */
static void xwidget_rprofClassAdd(const XWidget* self, int w, int h,
                                  unsigned long long pix)
{
    XVtable* vt;
    XVtable* pvt;
    XObject* parent;
    const char* name;
    const char* parentName;
    int i;
    if (!self) return;
    vt = XClassGetVtable(self);
    name = (vt && vt->m_name) ? vt->m_name : "?";
    /* [按「父类/自身类」成对聚合] 同是 XLabel，挂在 HsfHomeCardWidget 下
     * （主页数值块）与挂在 XTableView 下含义完全不同。成对聚合才能指出
     * 「哪一块的标签在刷」。 */
    parent = XObject_parent((XObject*)self);
    pvt = parent ? XClassGetVtable((const XClass*)parent) : NULL;
    parentName = (pvt && pvt->m_name) ? pvt->m_name : "?";
    for (i = 0; i < xwidget_rprof.clsCount; ++i) {
        /* 虚表名是静态字面量，指针相等即同类（更快且不受重名类影响：
         * 不同类若同名，合并统计也更符合"这一类在刷"的诊断目的）。 */
        if (xwidget_rprof.cls[i].name == name &&
            xwidget_rprof.cls[i].parentName == parentName) {
            xwidget_rprof.cls[i].hits += 1;
            xwidget_rprof.cls[i].pix += pix;
            if ((long)w * (long)h > (long)xwidget_rprof.cls[i].maxW *
                                    (long)xwidget_rprof.cls[i].maxH) {
                xwidget_rprof.cls[i].maxW = w;
                xwidget_rprof.cls[i].maxH = h;
            }
            return;
        }
    }
    if (xwidget_rprof.clsCount >= XWIDGET_RPROF_CLASS_MAX) return;
    xwidget_rprof.cls[xwidget_rprof.clsCount].name = name;
    xwidget_rprof.cls[xwidget_rprof.clsCount].parentName = parentName;
    xwidget_rprof.cls[xwidget_rprof.clsCount].hits = 1;
    xwidget_rprof.cls[xwidget_rprof.clsCount].pix = pix;
    xwidget_rprof.cls[xwidget_rprof.clsCount].maxW = w;
    xwidget_rprof.cls[xwidget_rprof.clsCount].maxH = h;
    ++xwidget_rprof.clsCount;
}

/** @brief 标记不透明度缓存失效（对标 Qt updateIsOpaque 的调用点分布）。 */
static void xwidget_updateIsOpaque(XWidget* self)
{
    if (self) self->m_dirtyOpaque = 1;
}

/** @brief 取某角色在活动组下的颜色，判定其是否完全不透明（alpha==0xFF）。
 * @details 本框架调色板存**纯色**（无 QBrush），故 Qt 的 brush.isOpaque()
 *          等价于颜色 alpha 判定。 */
static bool xwidget_roleColorOpaque(const XWidget* self, XPaletteColorRole role)
{
    XPalette palette;
    XColor color;
    if (!self) return false;
    if (role == XPaletteColorRole_NoRole) return false;
    palette = XWidget_palette(self);
    color = XPalette_color(&palette, XPaletteColorGroup_Active, role);
    return ((XColor_rgba(&color) >> 24) == 0xFFu);
}

/** @brief 控件是否「绘制后不留缝」（对标 QWidgetPrivate::updateIsOpaque）。
 * @details 判据与 Qt 一致，顺序亦一致：
 *          ① 启用图形特效 ⇒ 非不透明（特效输出尺寸/透明度不可预判）；
 *          ② WA_OpaquePaintEvent / WA_PaintOnScreen ⇒ 不透明；
 *          ③ autoFillBackground 且背景角色色不透明 ⇒ 不透明；
 *          ④ 是窗口且未置 WA_NoSystemBackground 且 Window 角色色不透明
 *             ⇒ 不透明。
 *          结果缓存在 m_isOpaque，m_dirtyOpaque 置脏（setAttribute/
 *          setAutoFillBackground/setPalette/setBackgroundRole/
 *          setWindowFlags/setGraphicsEffect 六处失效）。
 * @note    XGui 与 Qt 的一处差异：Qt 的 autoFillBackground 填充由绘制引擎
 *          在 paintEvent **之前**保证（qwidget.cpp:2288 paintBackground），
 *          本框架在默认绘制槽 XWidget_paintEvent_default:4185 内做。现存
 *          5 处 setAutoFillBackground(true) 使用点（XDialog/XDockWidget/
 *          XMainWindow/XToolTip）的绘制槽都自行铺底，故该派生成立；将来
 *          新增「声明 autoFill 却不铺底」的控件需自行关掉 autoFill，或
 *          按 Qt 把填充上提到 paintTree 派发前。 */
static bool xwidget_isOpaque(XWidget* self)
{
    bool opaque = false;
    if (!self) return false;
    if (!self->m_dirtyOpaque) return self->m_isOpaque != 0;
    if (self->m_graphicsEffect) {
        /* Qt: `if (graphicsEffect) { setOpaque(false); return; }`——挂着效果
           就判非不透明（不看 enabled，效果链改输出像素）。 */
        opaque = false;
    } else if (XWidget_attrTest(&self->m_attributes,
                                XWidgetAttribute_OpaquePaintEvent) ||
               XWidget_attrTest(&self->m_attributes,
                                XWidgetAttribute_PaintOnScreen)) {
        opaque = true;
    } else if (self->m_autoFillBackground) {
        opaque = xwidget_roleColorOpaque(self,
                                         XWidget_backgroundRole(self));
    } else if (self->m_isWindow &&
               !XWidget_attrTest(&self->m_attributes,
                                 XWidgetAttribute_NoSystemBackground)) {
        opaque = xwidget_roleColorOpaque(self, XPaletteColorRole_Window);
    }
    self->m_isOpaque = opaque ? 1u : 0u;
    self->m_dirtyOpaque = 0;
    return opaque;
}

/** @brief 追加控件 w 的「不透明覆盖区」到 out（out 用 **w 的父坐标系**）。
 * @details 对标 QWidgetPrivate::getOpaqueChildren：
 *          - 自身不透明 ⇒ 取自身矩形；
 *          - 自身不透明不足 ⇒ 递归取其可见子件的不透明覆盖（逐层累加）；
 *          - 与客户区（Qt 的 clipRect）及遮罩求交（Qt 同款 r &= mask）；
 *          - 最后平移到父坐标系（Qt: r.translate(offset)）。
 *          depth 仅作防御：正常树深不会触发上限。 */
static void xwidget_appendOpaqueCoverage(const XWidget* w, XRegion* out,
                                        int depth)
{
    XRegion local;
    XRegion clipped;
    XRect rect;
    if (!w || !out || depth > 64) return;
    if (!w->m_visible || w->m_isWindow) return;
    XRegion_init(&local);
    XRegion_init(&clipped);
    if (xwidget_isOpaque((XWidget*)w)) {
        XRect_init(&rect, 0, 0, w->m_windowRect.width, w->m_windowRect.height);
        if (rect.width > 0 && rect.height > 0) XRegion_addRect(&local, &rect);
    } else {
        const XVector* kids = XObject_children((XObject*)w);
        size_t n = kids ? XVector_size_base((const XContainer*)kids) : 0;
        size_t i;
        for (i = 0; i < n; ++i) {
            XObject* c = *(XObject**)XVector_at_base(kids, (int64_t)i);
            if (!c || !c->m_is_widget) continue;
            xwidget_appendOpaqueCoverage((const XWidget*)c, &local, depth + 1);
        }
    }
    if (local.count > 0) {
        XRegion_intersectRectInto(&local, &w->m_contentsRect, &clipped);
        if (clipped.count > 0 && w->m_mask.count > 0) {
            XRegion masked;
            XRegion_init(&masked);
            XRegion_intersectInto(&clipped, &w->m_mask, &masked);
            XRegion_deinit(&clipped);
            clipped = masked;
        }
        if (clipped.count > 0) {
            XRegion_translateInline(&clipped, w->m_windowRect.x,
                                    w->m_windowRect.y);
            {
                int i;
                for (i = 0; i < clipped.count; ++i)
                    XRegion_addRect(out, &clipped.rects[i]);
            }
        }
    }
    XRegion_deinit(&clipped);
    XRegion_deinit(&local);
}

/** @brief 收集**本控件自己**不透明子件的覆盖区（self 局部坐标）到 out。
 * @details 对标 QWidgetPrivate::getOpaqueChildren 的父侧用法
 *          （subtractOpaqueChildren, qwidget.cpp:2027）：子件恒在父之后绘制
 *          ⇒ 其覆盖区内父自身的像素不可见。out 由调用方初始化。 */
static void xwidget_collectOpaqueChildren(const XWidget* self, XRegion* out)
{
    const XVector* kids;
    size_t n;
    size_t i;
    if (!self || !out) return;
    kids = XObject_children((XObject*)self);
    n = kids ? XVector_size_base((const XContainer*)kids) : 0;
    for (i = 0; i < n; ++i) {
        XObject* c = *(XObject**)XVector_at_base(kids, (int64_t)i);
        if (!c || !c->m_is_widget) continue;
        xwidget_appendOpaqueCoverage((const XWidget*)c, out, 0);
    }
}

/** @brief 从 region 扣掉**祖先链上 Z 序在本控件之上**的不透明兄弟覆盖区。
 * @details 对标 QWidgetPrivate::subtractOpaqueSiblings（qwidget.cpp:2038）：
 *          逐级上溯，每级把「位于当前节点之后」的兄弟的不透明覆盖区按累加
 *          偏移 acc 折算回 self 局部。Qt 的两条纪律照搬：窗口层不做（顶层
 *          兄弟是别的窗口，各走各的表面）、扣空即提前返回。 */
static void xwidget_collectOpaqueSiblings(const XWidget* self, XRegion* out)
{
    const XWidget* node;
    XPoint acc;
    if (!self || !out) return;
    /* Qt: `if (q->isWindow()) return;`——顶层兄弟是别的窗口，各走各的表面。 */
    if (self->m_isWindow) return;
    XPoint_init(&acc, 0, 0);
    node = self;
    while (node) {
        XObject* parent;
        const XVector* kids;
        size_t n;
        size_t i;
        size_t idx;
        XRegion occl;
        if (node->m_isWindow) break;
        parent = XObject_parent((XObject*)node);
        if (!parent) break;
        acc.x -= node->m_windowRect.x;
        acc.y -= node->m_windowRect.y;
        kids = XObject_children(parent);
        n = kids ? XVector_size_base((const XContainer*)kids) : 0;
        if (n <= 1) {
            node = (const XWidget*)parent;
            continue;
        }
        idx = n;
        for (i = 0; i < n; ++i) {
            if (*(XObject**)XVector_at_base(kids, (int64_t)i) == (XObject*)node) {
                idx = i;
                break;
            }
        }
        {
            XRegion occl;
            int oi;
            XRegion_init(&occl);
            for (i = idx + 1; i < n; ++i) {
                XObject* c = *(XObject**)XVector_at_base(kids, (int64_t)i);
                if (!c || !c->m_is_widget) continue;
                xwidget_appendOpaqueCoverage((const XWidget*)c, &occl, 0);
            }
            if (occl.count > 0) {
                XRegion_translateInline(&occl, acc.x, acc.y);
                for (oi = 0; oi < occl.count; ++oi)
                    XRegion_addRect(out, &occl.rects[oi]);
            }
            XRegion_deinit(&occl);
        }
        node = (const XWidget*)parent;
    }
}

/** @brief 脏区入队（生效可见性闸可绕过的内部变体）。
 * @param bypassVisible 1=跳过生效可见性闸（对标 Qt 6.8
 *        QWidgetPrivate::show_sys 的 invalidateBackingStore(rect) 补画
 *        路径——该路径由框架在显隐切换时显式驱动，与控件此刻的生效
 *        可见性无关；其余一切 update/repaint 请求都过闸）。
 */
static void xwidget_addDirtyRegionEx(XWidget* self, const XRegion* region,
                                     bool bypassVisible)
{
    XWidget* top;
    int i;
    XPoint offset;
    XRect contents;
    const XRegion* source;
    XRegion sourceCopy;
    bool copiedSource;
    /* [rprof] 门提前到入队循环前解析：首笔失效也计入归因（函数尾部
       的帧链戳沿用同一门状态，不多付一次解析）。 */
    int rprofOn = xwidget_wprof_gate();
    /* [可见区域裁剪 2026-10-30] 脏区入队按**祖先裁剪后的可见区域**收敛，
       而非控件自身的完整客户区。二者对「顶层自身或无裁剪祖先」等价，
       但对「滚动容器内的内容件」差一个数量级：
       Modbus 从站页内容根 MbSlaveRoot 的客户区是 1007×2284（整页内容
       高度），而视口只有 ~774 高 ⇒ 按自身客户区入队会把 2,299,988
       像素（视口外的内容）整块算进脏区。
       XWidget_visibleRegion 逐级与父控件客户区/遮罩求交，正是
       「该控件此刻真正可见的部分」；对标 Qt QWidgetPrivate::markDirty
       的可见区域裁剪（Qt 的 update() 同样不把视口外的部分算进脏区）。
       坐标口径：visibleRegion 与本函数入参 region **同为 self 局部坐标**
       （visibleRegion 末段把祖先链累加的 offset 平移回自身局部），故可
       直接求交，无需再做坐标折算。 */
    XRegion visibleRegion;
    bool visibleClipped;
    if (!self || !region || !self->m_updatesEnabled) return;
    self->m_contentCacheDirty = true;
    top = XWidget_topLevel(self);
    if (!top) return;
    /* ★ 生效可见性闸（对标 Qt 6.8 QWidgetPrivate::update，
     *   qwidget.cpp:11303：`if (!q->isVisible() || !q->updatesEnabled())
     *   return;` —— 隐藏控件的 update()/repaint() 是**完全空操作**：
     *   不记顶层脏区、不派发顶层 PAINT 事件、不置 PendingUpdate。
     *   Qt 判 isVisible()（生效可见性：任一祖先隐藏即 false），本框架
     *   对应 XWidget_effectiveVisible（= XWidget_isVisible 同判定）。
     *   与本文件既有的「生效可见门控 2026-10-11」（几何变更路径
     *   setGeometry 的 `if (self->m_visible)`）同口径：隐藏控件的一切
     *   失效不入顶层脏区。
     *   【为何必须有此闸】隐藏页内的定时器回调（如 Modbus 主站页的
     *   轮询统计行 XLabel_setText）持续触发 update()，而 update() 走
     *   本入口把矩形并入**可见顶层**的脏区并派发顶层 PAINT ⇒ 隐藏页
     *   的后台刷新被整笔记到前台窗口头上，HUD「绘制活动率」FPS 读数
     *   从 2~3 跳到 20+，且前台那块区域被重复重绘+重复上屏（真开销）。
     *   隐藏期内的改动**不丢**：show 路径按 Qt show_sys 语义补画
     *   （xwidget_invalidateOwnArea），hide 路径按 Qt hide_sys 语义
     *   作废父级该区域（XWidget_setVisible 的 hide 分支）。 */
    if (!bypassVisible && !XWidget_effectiveVisible(self))
        return;
    /* 子树静态层失效单点：任何控件（含启用层控件自身）的可见绘制失效
       都必须让「包含它的最近一层族」重建。放在可见性闸之后——隐藏控件
       的 update 是空操作（Qt 同款），重新 show 时 show 路径的父级 update
       会再次走到这里，不漏失效。 */
    xwidget_staticLayerInvalidateAncestors(self);
    /* 脏区恒按顶层后备存储坐标折算：render/grab 重定向期间 paintEvent
       内触发的 update() 也必须落到顶层真实脏区，而非临时快照坐标系。 */
    offset = xwidget_backingPaintOffset(self);
    /* 裁剪锚点：控件**全幅**矩形 rect()（对标 Qt：update 的失效区域被
     * 限制在控件自身矩形内，qwidget.cpp:11257-11260 用的是 rect() 而非
     * contentsRect）。此前本变量取 m_contentsRect（含 contentsMargins
     * 的控件被裁到边距带内、边距带永不失效）。 */
    XRect_init(&contents, 0, 0, self->m_windowRect.width,
               self->m_windowRect.height);
    source = region;
    copiedSource = false;
    XRegion_init(&sourceCopy);
    /* 正常 update 路径直接逐矩形裁剪，避免每次刷新先创建临时区域。
       只有调用方把顶层脏区本身作为输入时才需要快照，避免边遍历边合并
       修改输入数组。 */
    if (region == &top->m_dirty) {
        XRegion_copy(region, &sourceCopy);
        source = &sourceCopy;
        copiedSource = true;
    }
    /* 可见区域：仅当存在裁剪祖先时才需要（顶层自身/无遮罩链的控件，
       visibleRegion == 自身全幅矩形，求交是恒等变换——省掉逐祖先遍历与
       区域分配，热路径零额外开销）。判据：自身有遮罩，或父链上任一级
       的全幅矩形不完整包含本控件窗口矩形（锚点已改为全幅矩形，探针
       口径须同步，否则 fast-path 与通用路径不等价）。 */
    visibleClipped = false;
    if (xwidget_dirtyVisibleClipDisabled()) {
        /* 诊断回退：XGUI_DIRTY_NO_VISIBLE_CLIP=1 ⇒ 按旧口径（自身客户区）。 */
    } else if (self->m_mask.count > 0) {
        visibleClipped = true;
    } else {
        const XWidget* anc;
        XRect probe = self->m_windowRect;
        for (anc = (const XWidget*)XObject_parent((XObject*)self);
             anc && !anc->m_isWindow; anc =
                 (const XWidget*)XObject_parent((XObject*)anc)) {
            XRect ancFull;
            XRect_init(&ancFull, 0, 0, anc->m_windowRect.width,
                       anc->m_windowRect.height);
            /* 探针折算到祖先坐标：逐级减去祖先原点。 */
            XRect translated = probe;
            const XWidget* up;
            for (up = (const XWidget*)XObject_parent((XObject*)self);
                 up && up != anc;
                 up = (const XWidget*)XObject_parent((XObject*)up)) {
                translated.x -= up->m_windowRect.x;
                translated.y -= up->m_windowRect.y;
            }
            if (anc->m_mask.count > 0 ||
                translated.x < ancFull.x ||
                translated.y < ancFull.y ||
                translated.x + translated.width > ancFull.x + ancFull.width ||
                translated.y + translated.height > ancFull.y + ancFull.height) {
                visibleClipped = true;
                break;
            }
        }
    }
    if (visibleClipped) {
        /* visibleRegion 栈变量须先 init（xwidget_visibleRegionInto 在内部
         * 交换区域结构体，传入未初始化对象会读到野指针 rects）。 */
        XRegion_init(&visibleRegion);
        xwidget_visibleRegionInto(self, &visibleRegion, !bypassVisible);
    } else {
        XRegion_init(&visibleRegion);
    }
    /* [遮挡裁剪 2026-10-31] 对标 QWidget::visibleRegion（qwidget.cpp:8716）：
       clipRect − opaqueChildren − opaqueSiblings。两段都在本控件局部坐标上
       做（visibleRegion 与 region 同坐标系）。扣空 ⇒ 本次 update 不入队
       （不派发 PAINT、不产生只重画那块的局部帧）。fast-path 判定
       （visibleClipped=false）只看祖先，故遮挡命中时必须切到通用路径——
       visibleRegion 在无裁剪祖先时与 contentsRect 等价，切换是纯等价变换。 */
    if (!xwidget_dirtyOcclusionDisabled() &&
        g_xwidgetOcclusionSuspend <= 0) {
        XRegion occl;
        XRegion_init(&occl);
        xwidget_collectOpaqueChildren(self, &occl);
        xwidget_collectOpaqueSiblings(self, &occl);
        if (occl.count > 0) {
            XRegion remain;
            if (!visibleClipped) {
                XRegion_deinit(&visibleRegion);
                xwidget_visibleRegionInto(self, &visibleRegion, !bypassVisible);
                visibleClipped = true;
            }
            XRegion_init(&remain);
            XRegion_subtracted(&visibleRegion, &occl, &remain);
            XRegion_deinit(&visibleRegion);
            visibleRegion = remain;
        }
        XRegion_deinit(&occl);
    }
    for (i = 0; i < source->count; ++i) {
        XRect clipped = XRect_intersected(&source->rects[i], &contents);
        if (XRect_isEmpty(&clipped)) continue;
        if (!visibleClipped) {
            /* 无裁剪祖先：可见区域恒等于自身客户区，直接按原口径入队
               （热路径零额外开销，也避免 visibleRegion 的区域分配）。 */
            XRect translated = XRect_translated(&clipped, offset.x, offset.y);
            XRegion_addRect(&top->m_dirty, &translated);
            /* [rprof] 入队归因：只在画像门开启时付类名/最大值维护成本。
             * [2026-11-08 计数移出 backtrace 门] 原实现把 enqPix/enqHits/
             * maxEnqSrc 整段放在 `#ifdef XWIDGET_HAVE_BACKTRACE` 里，而该宏
             * 只在 glibc 定义（见文件头 execinfo 注释）⇒ Windows/MSVC 上
             * 「谁在标脏」永远是 enq=0，画像只能看帧侧、看不到源头。计数
             * 与类名归因不需要 backtrace，移出门外；仅真正打印调用栈的
             * 那段仍受宏约束。 */
            if (rprofOn) {
                unsigned long long pix =
                    (unsigned long long)clipped.width *
                    (unsigned long long)clipped.height;
                xwidget_rprof.enqPix += pix;
                xwidget_rprof.enqHits += 1;
                xwidget_rprofClassAdd(self, clipped.width, clipped.height, pix);
                if (pix > xwidget_rprof.maxEnqPix) {
                    XVtable* vt = XClassGetVtable(self);
                    xwidget_rprof.maxEnqPix = pix;
                    xwidget_rprof.maxEnqSrc =
                        (vt && vt->m_name) ? vt->m_name : "?";
                    xwidget_rprof.maxEnqW = clipped.width;
                    xwidget_rprof.maxEnqH = clipped.height;
                }
#ifdef XWIDGET_HAVE_BACKTRACE
                int rprofBtHit = 0;
                {
                    static int btMinPix = -1;
                    if (btMinPix < 0)
                    {
                        const char* bm =
                            XSystem_environment("XGUI_RPROF_BT_MIN_PIX");
                        btMinPix = bm && *bm ? (int)atoi(bm) : 0;
                    }
                    if (btMinPix > 0)
                        rprofBtHit = pix >= (unsigned long long)btMinPix;
                }
                if (rprofBtHit && !xwidget_rprof.btPrinted) {
                    void* bt[12];
                    int bn = backtrace(bt, 12);
                    const XWidget* anc;
                    xwidget_rprof.btPrinted = 1;
                    fprintf(stderr, "[rprof] full-enqueue %s %dx%d from:\n",
                            xwidget_rprof.maxEnqSrc ? xwidget_rprof.maxEnqSrc
                                                    : "?",
                            clipped.width, clipped.height);
                    for (anc = self; anc;
                         anc = (const XWidget*)XObject_parent((XObject*)anc)) {
                        XVtable* avt = XClassGetVtable(anc);
                        fprintf(stderr, "[rprof]   self %p %dx%d%+d%+d %s q=%d vis=%d\n",
                                (const void*)anc, anc->m_windowRect.width,
                                anc->m_windowRect.height, anc->m_windowRect.x,
                                anc->m_windowRect.y,
                                (avt && avt->m_name) ? avt->m_name : "?",
                                XWidget_attrTest(&anc->m_attributes,
                                                 XWidgetAttribute_FocusOwnerQuiet),
                                anc->m_visible);
                    }
                    /* 直接写 fd：backtrace_symbols_fd 不分配内存（旧
                     * backtrace_symbols 内部 malloc + 只能 libc free，属
                     * 框架内唯一的直接 libc 释放例外；改用 _fd 后消除）。 */
                    backtrace_symbols_fd(bt, bn, 2);
                }
#endif /* XWIDGET_HAVE_BACKTRACE */
            }
            continue;
        }
        {
            /* 与可见区域求交：视口外的部分不入队（该部分此刻不可见，
               滚回视口时由滚动路径的视口重绘兜底——见
               VXScrollArea_scrollContentsBy 的 XWidget_update(viewport)）。 */
            XRegion visRect;
            int vi;
            XRegion_init(&visRect);
            XRegion_intersectRectInto(&visibleRegion, &clipped, &visRect);
            for (vi = 0; vi < visRect.count; ++vi) {
                XRect vis = visRect.rects[vi];
                if (XRect_isEmpty(&vis)) continue;
                {
            XRect translated = XRect_translated(&vis, offset.x, offset.y);
            XRegion_addRect(&top->m_dirty, &translated);
            /* [rprof] 入队归因：只在画像门开启时付类名/最大值维护成本。
             * [2026-11-08 计数移出 backtrace 门] 同上方无裁剪分支的注：
             * 该宏只在 glibc 定义，Windows 上原会把「谁在标脏」恒报 0。 */
            if (rprofOn) {
                unsigned long long pix =
                    (unsigned long long)vis.width *
                    (unsigned long long)vis.height;
                xwidget_rprof.enqPix += pix;
                xwidget_rprof.enqHits += 1;
                xwidget_rprofClassAdd(self, vis.width, vis.height, pix);
                if (pix > xwidget_rprof.maxEnqPix) {
                    XVtable* vt = XClassGetVtable(self);
                    xwidget_rprof.maxEnqPix = pix;
                    xwidget_rprof.maxEnqSrc =
                        (vt && vt->m_name) ? vt->m_name : "?";
                    xwidget_rprof.maxEnqW = vis.width;
                    xwidget_rprof.maxEnqH = vis.height;
                }
#ifdef XWIDGET_HAVE_BACKTRACE
                int rprofBtHit = 0;
                /* 大失效调用点归因（诊断态）：单笔≥窗面积一半时打一次
                   backtrace（走当前栈，非 ptrace；每 3s 窗最多一笔）。
                   backtrace_symbols 需 malloc——诊断路径可接受。 */
                /* 阈值可调（XGUI_RPROF_BT_MIN_PIX）：缺省=半窗。 */
                {
                    static int btMinPix = -1;
                    if (btMinPix < 0)
                    {
                        const char* bm =
                            XSystem_environment("XGUI_RPROF_BT_MIN_PIX");
                        btMinPix = bm && *bm ? (int)atoi(bm) : 0;
                    }
                    if (btMinPix > 0)
                        rprofBtHit = pix >= (unsigned long long)btMinPix;
                }
                if (rprofBtHit && !xwidget_rprof.btPrinted) {
                    void* bt[12];
                    int bn = backtrace(bt, 12);
                    const XWidget* anc;
                    xwidget_rprof.btPrinted = 1;
                    fprintf(stderr, "[rprof] full-enqueue %s %dx%d from:\n",
                            xwidget_rprof.maxEnqSrc ? xwidget_rprof.maxEnqSrc
                                                    : "?",
                            vis.width, vis.height);
                    /* 控件身份链：地址+几何+类名，沿父四层——基类虚表
                       名相同（都叫 XWidget）时靠地址/几何区分本体。 */
                    for (anc = self; anc; anc = (const XWidget*)XObject_parent((XObject*)anc)) {
                        XVtable* avt = XClassGetVtable(anc);
                        fprintf(stderr, "[rprof]   self %p %dx%d%+d%+d %s q=%d vis=%d\n",
                                (const void*)anc, anc->m_windowRect.width,
                                anc->m_windowRect.height, anc->m_windowRect.x,
                                anc->m_windowRect.y,
                                (avt && avt->m_name) ? avt->m_name : "?",
                                XWidget_attrTest(&anc->m_attributes,
                                                 XWidgetAttribute_FocusOwnerQuiet),
                                anc->m_visible);
                    }
                    /* 直接写 fd：backtrace_symbols_fd 不分配内存（旧
                     * backtrace_symbols 内部 malloc + 只能 libc free，属
                     * 框架内唯一的直接 libc 释放例外；改用 _fd 后消除）。 */
                    backtrace_symbols_fd(bt, bn, 2);
                }
#endif /* XWIDGET_HAVE_BACKTRACE */
            }
                }  /* 内层 vis 分支 */
            }
            XRegion_deinit(&visRect);
        }
    }
    if (visibleClipped)
        XRegion_deinit(&visibleRegion);
    if (copiedSource)
        XRegion_deinit(&sourceCopy);
    XWidget_attrSet(&top->m_attributes, XWidgetAttribute_PendingUpdate, true);
/* [绘制期标脏抑制 2026-10-25] paintTree 派发期间不重投 PAINT：
     * 否则 paintEvent 内的 update()（性能悬浮层每帧 setText）会组成
     * 「绘制→标脏→再投递→再绘制」自激环，安卓真机在大面积重绘时
     * 卡死在定时器红黑树旋转。脏区已入队且 PendingUpdate 已置位，flush
     * 尾部统一收口。
     * [2026-10-26 回归根修] 抑制期间计数：flush 尾部据该计数强制补投
     * （旧路径按 !alreadyPending 判断，而本行刚把 PendingUpdate 置真，
     *  条件恒假 → 绘制期脏区永久滞留 = 画面冻结）。
     * [自激环收窄 2026-11-08] 按「谁的 paintEvent 造成的」分账：
     *   ① 自己在自己的 paintEvent 里改自己（m_inPaintEvent 置位）⇒ 这一帧
     *      已按旧状态画完，像素陈旧，计入 g_paintSuppressedDirty（必补投）；
     *   ② 标脏方是**当前正在派发 paintEvent 的控件的严格后代**（典型=父/
     *      祖先 paintEvent 里喂子控件文本，如 HUD）⇒ paintTree 先父后子，
     *      该子件本帧稍后仍会以新状态重画；其脏区若落在本帧绘制区内即为
     *      伪脏，只计入 g_paintCoveredDirty，由 flush 尾部用本帧绘制区扣减
     *      后再决定是否补投——这是「绘制→标脏→补投→再绘制」反馈链唯一的
     *      闭合点（此前一律必补投，每帧都多画一帧，只能靠
     *      XGUI_REPAINT_MAX_FPS 限速——该全局节流已于 2026-11-08 移除，
     *      本处扣减就是这条反馈链唯一的收敛手段，不得放宽为「一律补投」）。
     *   ③ 其余情形（兄弟改兄弟、祖先链之外、无派发上下文）**不能**证明
     *      本帧稍后会重画 ⇒ 保守计入 ①，照旧补投（不丢更新的底线）。 */
    if (g_paintDispatching > 0)
    {
        if (!self->m_inPaintEvent && g_paintDispatchWidget &&
            g_paintDispatchWidget != self &&
            XWidget_isAncestor(g_paintDispatchWidget, self))
            ++g_paintCoveredDirty;
        else
            ++g_paintSuppressedDirty;
        return;
    }
    if (top->m_windowHandle && top->m_visible)
    {
        extern volatile unsigned long g_postPaintCount;
        ++g_postPaintCount;
        (void)XWidget_postPaintEvent(top);
    }
    /* [wprof] frame chain H1: first dirty enqueue opens the frame; the
       span since the previous flush exit settles as gap (event-loop idle
       and other events between frames). Later enqueues of the same frame
       keep the earliest stamp. */
    if (rprofOn)
    {
        int64_t nowNs = XDateTime_currentNSecsSinceEpoch();
        if (xwidget_wprofFlushEndNs != 0)
        {
            xwidget_wprof_add(XW_WPROF_SEG_GAP, xwidget_wprofFlushEndNs);
            xwidget_wprofFlushEndNs = 0;
        }
        if (xwidget_wprofFrameStartNs == 0)
            xwidget_wprofFrameStartNs = nowNs;
    }
}

/** @brief 脏区入队公开入口（过生效可见性闸）。
 * @details 对标 Qt QWidgetPrivate::update / repaint 的
 *          `!isVisible()` 早退——隐藏控件的 update/repaint 不产生
 *          任何顶层脏区与 PAINT 事件。 */
static void XWidget_addDirtyRegion(XWidget* self, const XRegion* region)
{
    xwidget_addDirtyRegionEx(self, region, false);
}

/** @brief 把控件自身内容矩形直写进顶层脏区（绕过生效可见性闸）。
 * @details 对标 Qt 6.8 QWidgetPrivate::show_sys（qwidget.cpp:8123-8145）：
 *          show 时 `postEvent(QUpdateLaterEvent(q->rect()))` +
 *          `invalidateBackingStore(q->rect())` —— 补画是**整块**，
 *          且与控件此刻的生效可见性解耦（顶层首帧补画时 m_visible
 *          尚未置位，可见性闸会把它整条吃掉）。 */
static void xwidget_invalidateOwnArea(XWidget* self)
{
    XRect rect;
    XRegion region;
    if (!self) return;
    rect = self->m_contentsRect;
    /* 与 XWidget_addDirty 同款单矩形栈上视图（避免临时 XRegion 分配）。 */
    region.rects = &rect;
    region.count = 1;
    region.capacity = 1;
    xwidget_addDirtyRegionEx(self, &region, true);
}

/** @brief 把局部矩形折算到顶层坐标后并入顶层脏区。 */
static void XWidget_addDirty(XWidget* self, const XRect* rect)
{
    XRegion region;
    XRect r;
    if (!self || !rect) return;
    r = *rect;
    /* XWidget_addDirtyRegion 只读输入区域；用栈上单矩形视图避免每次
       updateRect() 都申请并释放一个临时 XRegion。 */
    region.rects = &r;
    region.count = 1;
    region.capacity = 1;
    XWidget_addDirtyRegion(self, &region);
}

/* ==================== 尺寸策略（对标 QSizePolicy） ==================== */

/** @brief 计算 32 位值的尾随零个数（控制类型位索引）。 */
static int XWidgetSizePolicy_ctz(uint32_t value)
{
    int count = 0;
    if (!value) return 0;
    while (!(value & 1u)) {
        value >>= 1;
        ++count;
    }
    return count;
}

XWidgetSizePolicy XWidgetSizePolicy_create(void)
{
    XWidgetSizePolicy policy;
    XMemset(&policy, 0, sizeof(policy));
    policy.m_horizontalPolicy = XWidgetSizePolicy_Preferred;
    policy.m_verticalPolicy = XWidgetSizePolicy_Preferred;
    policy.m_controlType = XWidgetSizePolicy_ctz(
        (uint32_t)XWidgetSizePolicyControl_DefaultType);
    return policy;
}

XWidgetSizePolicy XWidgetSizePolicy_create_ex(
    XWidgetSizePolicyPolicy horizontal, XWidgetSizePolicyPolicy vertical,
    XWidgetSizePolicyControlType controlType)
{
    XWidgetSizePolicy policy = XWidgetSizePolicy_create();
    policy.m_horizontalPolicy = (uint8_t)horizontal;
    policy.m_verticalPolicy = (uint8_t)vertical;
    if (controlType)
        policy.m_controlType = (uint8_t)XWidgetSizePolicy_ctz(
            (uint32_t)controlType);
    return policy;
}

XWidgetSizePolicyPolicy XWidgetSizePolicy_horizontalPolicy(
    const XWidgetSizePolicy* self)
{
    return self ? (XWidgetSizePolicyPolicy)self->m_horizontalPolicy
                : XWidgetSizePolicy_Preferred;
}

XWidgetSizePolicyPolicy XWidgetSizePolicy_verticalPolicy(
    const XWidgetSizePolicy* self)
{
    return self ? (XWidgetSizePolicyPolicy)self->m_verticalPolicy
                : XWidgetSizePolicy_Preferred;
}

void XWidgetSizePolicy_setHorizontalPolicy(XWidgetSizePolicy* self,
                                           XWidgetSizePolicyPolicy policy)
{
    if (self) self->m_horizontalPolicy = (uint8_t)policy;
}

void XWidgetSizePolicy_setVerticalPolicy(XWidgetSizePolicy* self,
                                         XWidgetSizePolicyPolicy policy)
{
    if (self) self->m_verticalPolicy = (uint8_t)policy;
}

XWidgetSizePolicyControlType XWidgetSizePolicy_controlType(
    const XWidgetSizePolicy* self)
{
    if (!self) return XWidgetSizePolicyControl_DefaultType;
    return (XWidgetSizePolicyControlType)(1u << self->m_controlType);
}

void XWidgetSizePolicy_setControlType(XWidgetSizePolicy* self,
                                      XWidgetSizePolicyControlType type)
{
    if (self)
        self->m_controlType = (uint8_t)XWidgetSizePolicy_ctz((uint32_t)type);
}

/** @brief 策略是否可扩展（对标 Qt 6.8 QSizePolicy 的 ExpandFlag=0x02 位）。
 *  @details 与 qsizepolicy.h 一致：只有带 ExpandFlag 位的策略
 *  （MinimumExpanding=3 / Expanding=7）会向布局声明可扩展；Minimum、
 *  Preferred、Maximum、Fixed、Ignored 均不向布局要求多余空间。 */
static bool XWidgetSizePolicy_expands(XWidgetSizePolicyPolicy policy)
{
    return (policy & 0x02u) != 0;
}

int XWidgetSizePolicy_expandingDirections(const XWidgetSizePolicy* self)
{
    int directions = 0;
    if (!self) return 0;
    if (XWidgetSizePolicy_expands(
            (XWidgetSizePolicyPolicy)self->m_horizontalPolicy))
        directions |= 1;
    if (XWidgetSizePolicy_expands(
            (XWidgetSizePolicyPolicy)self->m_verticalPolicy))
        directions |= 2;
    return directions;
}

bool XWidgetSizePolicy_hasHeightForWidth(const XWidgetSizePolicy* self)
{
    return self ? self->m_hasHeightForWidth : false;
}

void XWidgetSizePolicy_setHeightForWidth(XWidgetSizePolicy* self, bool enabled)
{
    if (self) self->m_hasHeightForWidth = enabled;
}

bool XWidgetSizePolicy_hasWidthForHeight(const XWidgetSizePolicy* self)
{
    return self ? self->m_hasWidthForHeight : false;
}

void XWidgetSizePolicy_setWidthForHeight(XWidgetSizePolicy* self, bool enabled)
{
    if (self) self->m_hasWidthForHeight = enabled;
}

int XWidgetSizePolicy_horizontalStretch(const XWidgetSizePolicy* self)
{
    return self ? self->m_horizontalStretch : 0;
}

int XWidgetSizePolicy_verticalStretch(const XWidgetSizePolicy* self)
{
    return self ? self->m_verticalStretch : 0;
}

void XWidgetSizePolicy_setHorizontalStretch(XWidgetSizePolicy* self, int stretch)
{
    if (self) {
        if (stretch < 0) stretch = 0;
        if (stretch > 255) stretch = 255;
        self->m_horizontalStretch = (uint8_t)stretch;
    }
}

void XWidgetSizePolicy_setVerticalStretch(XWidgetSizePolicy* self, int stretch)
{
    if (self) {
        if (stretch < 0) stretch = 0;
        if (stretch > 255) stretch = 255;
        self->m_verticalStretch = (uint8_t)stretch;
    }
}

bool XWidgetSizePolicy_retainSizeWhenHidden(const XWidgetSizePolicy* self)
{
    return self ? self->m_retainSizeWhenHidden : false;
}

void XWidgetSizePolicy_setRetainSizeWhenHidden(XWidgetSizePolicy* self,
                                               bool retain)
{
    if (self) self->m_retainSizeWhenHidden = retain;
}

XWidgetSizePolicy XWidgetSizePolicy_transposed(const XWidgetSizePolicy* self)
{
    XWidgetSizePolicy out;
    uint8_t tmp;
    if (!self) return XWidgetSizePolicy_create();
    out = *self;
    tmp = out.m_horizontalPolicy;
    out.m_horizontalPolicy = out.m_verticalPolicy;
    out.m_verticalPolicy = tmp;
    tmp = out.m_horizontalStretch;
    out.m_horizontalStretch = out.m_verticalStretch;
    out.m_verticalStretch = tmp;
    return out;
}

bool XWidgetSizePolicy_isEqual(const XWidgetSizePolicy* a,
                               const XWidgetSizePolicy* b)
{
    if (a == b) return true;
    if (!a || !b) return false;
    return a->m_horizontalPolicy == b->m_horizontalPolicy &&
           a->m_verticalPolicy == b->m_verticalPolicy &&
           a->m_controlType == b->m_controlType &&
           a->m_horizontalStretch == b->m_horizontalStretch &&
           a->m_verticalStretch == b->m_verticalStretch &&
           a->m_hasHeightForWidth == b->m_hasHeightForWidth &&
           a->m_hasWidthForHeight == b->m_hasWidthForHeight &&
           a->m_retainSizeWhenHidden == b->m_retainSizeWhenHidden;
}

/* ==================== 属性位集（对标 QWidget::setAttribute 内部实现） ==================== */


/** @brief 属性位置位/清位：按 192 位位段（3×uint64_t）寻址。 */
static void XWidget_attrSet(XWidgetAttributes* bits, XWidgetAttribute attr, bool on)
{
    unsigned int word;
    uint64_t mask;
    if (!bits || attr < 0 || attr >= XWidgetAttribute_AttributeCount) return;
    word = XWIDGET_ATTR_WORD(attr);
    if (word >= 3) return;
    mask = XWIDGET_ATTR_MASK(attr);
    if (on)
        bits->m_bits[word] |= mask;
    else
        bits->m_bits[word] &= ~mask;
}

/** @brief 查询属性位：越界属性一律视为未置位。 */
static bool XWidget_attrTest(const XWidgetAttributes* bits, XWidgetAttribute attr)
{
    unsigned int word;
    if (!bits || attr < 0 || attr >= XWidgetAttribute_AttributeCount) return false;
    word = XWIDGET_ATTR_WORD(attr);
    if (word >= 3) return false;
    return (bits->m_bits[word] & XWIDGET_ATTR_MASK(attr)) != 0;
}

/* ==================== 通用几何辅助 ==================== */

/** @brief 把尺寸值钳位到 [lo, hi]；hi<lo 时按 hi 优先（Qt 语义）。 */
static int XWidget_clampSize(int value, int lo, int hi)
{
    if (value < lo) value = lo;
    if (hi >= lo && value > hi) value = hi;
    return value;
}

/** @brief 事件中携带的指针位置（鼠标/滚轮/进入事件；其余返回零点）。 */
static XPoint XWidget_eventPosition(const XEvent* event)
{
    XPoint out;
    XPoint_init(&out, 0, 0);
    if (!event) return out;
    switch (XEvent_type(event)) {
    case XEVENT_TYPE_MOUSE_BUTTON_PRESS:
    case XEVENT_TYPE_MOUSE_BUTTON_RELEASE:
    case XEVENT_TYPE_MOUSE_BUTTON_DBL_CLICK:
    case XEVENT_TYPE_MOUSE_MOVE:
        out = ((const XMouseEvent*)event)->m_position;
        break;
#if XWINDOWEVENT_ON
    case XEVENT_TYPE_WHEEL:
        out = ((const XWheelEvent*)event)->m_position;
        break;
    case XEVENT_TYPE_ENTER:
        out = ((const XEnterEvent*)event)->m_position;
        break;
    case XEVENT_TYPE_CONTEXT_MENU:
        out = ((const XContextMenuEvent*)event)->m_position;
        break;
    /* 触摸/数位板按主点坐标参与命中测试（对标 QWidgetWindow::handleTouchEvent
       的按触点位置 childAt 形态）。 */
    /* [根修 2026-10-30] 触摸族与手势事件的 m_position **偏移不同**，
       不得共用一条取值：此前 TOUCH_DRAG 顺连进触摸组后，全部触摸事件
       透过 XGestureEvent 布局读位置 = 字段错位（x/y 互换实证：注入
       (100,155) 读出 (155,100)，滚动探针 1/2a/5b/5c 与回归 TP 6.x 全
       灭）。触摸族读 XTouchEvent::m_position，仅 TOUCH_DRAG 读
       XGestureEvent::m_position。 */
    case XEVENT_TYPE_TOUCH_BEGIN:
    case XEVENT_TYPE_TOUCH_UPDATE:
    case XEVENT_TYPE_TOUCH_END:
    case XEVENT_TYPE_TOUCH_CANCEL:
        out = ((const XTouchEvent*)event)->m_position;
        break;
    /* [触摸滚动 2026-10-29 补口] TOUCH_DRAG 手势事件同按主点位置命中：
       此前缺席=手势事件恒以 (0,0) 命中——历史平移消费方（键盘/标题栏/
       悬浮窗）不用坐标靠冒泡兜底侥幸可用，跟手滚动的帧差分消费方依赖
       逐帧位置，在此显式补口。[减负对齐 QTouchEvent 2026-10-29] 载荷
       改由 XGestureEvent 承载（位置字段随之迁位）。 */
    case XEVENT_TYPE_TOUCH_DRAG:
        out = ((const XGestureEvent*)event)->m_position;
        break;
    case XEVENT_TYPE_TABLET_PRESS:
    case XEVENT_TYPE_TABLET_RELEASE:
    case XEVENT_TYPE_TABLET_MOVE:
        out = ((const XTabletEvent*)event)->m_position;
        break;
#endif /* XWINDOWEVENT_ON */
    default:
        break;
    }
    return out;
}

/** @brief 改写事件中携带的指针位置（命中测试后换算为接收控件局部坐标）。 */
static void XWidget_eventSetPosition(XEvent* event, const XPoint* pos)
{
    if (!event || !pos) return;
    switch (XEvent_type(event)) {
    case XEVENT_TYPE_MOUSE_BUTTON_PRESS:
    case XEVENT_TYPE_MOUSE_BUTTON_RELEASE:
    case XEVENT_TYPE_MOUSE_BUTTON_DBL_CLICK:
    case XEVENT_TYPE_MOUSE_MOVE:
        ((XMouseEvent*)event)->m_position = *pos;
        break;
#if XWINDOWEVENT_ON
    case XEVENT_TYPE_WHEEL:
        ((XWheelEvent*)event)->m_position = *pos;
        break;
    case XEVENT_TYPE_ENTER:
        ((XEnterEvent*)event)->m_position = *pos;
        break;
    case XEVENT_TYPE_CONTEXT_MENU:
        ((XContextMenuEvent*)event)->m_position = *pos;
        break;
    /* 命中后换算为接收控件局部坐标（与鼠标事件同一坐标契约）。 */
    case XEVENT_TYPE_TOUCH_BEGIN:
    case XEVENT_TYPE_TOUCH_UPDATE:
    case XEVENT_TYPE_TOUCH_END:
    case XEVENT_TYPE_TOUCH_CANCEL:
        ((XTouchEvent*)event)->m_position = *pos;
        break;
    case XEVENT_TYPE_TOUCH_DRAG: /* [触摸滚动 2026-10-29 补口]，同上；
                                  载荷改由 XGestureEvent 承载。 */
        ((XGestureEvent*)event)->m_position = *pos;
        break;
    case XEVENT_TYPE_TABLET_PRESS:
    case XEVENT_TYPE_TABLET_RELEASE:
    case XEVENT_TYPE_TABLET_MOVE:
        ((XTabletEvent*)event)->m_position = *pos;
        break;
#endif /* XWINDOWEVENT_ON */
    default:
        break;
    }
}

/** @brief 从目标控件开始沿父链向顶层投递指针事件（位置逐级换算）。 */
/* ==================== 拖放定靶（[拖放定靶 2026-10-07]） ====================
   对标 Qt QWidgetWindow::findDnDTarget（qwidgetwindow.cpp:921）：childAt
   后沿父链找 acceptDrops 控件，找不到无人接收；handleDragMoveEvent 靶
   变化时先向旧靶发 DRAG_LEAVE、再向新靶发 DRAG_ENTER；handleDropEvent
   只投已登记靶。局部坐标按靶逐接收者换算（accumulateOffset 同口径）。
   此前四类事件恒投顶层：子控件 setAcceptDrops(true) 永远收不到拖放。 */
static XWidget* g_dndTargetWidget = NULL; /**< 当前拖放靶（跨事件序列）。 */

/** @brief 拖放事件位置定靶：childAt → 沿父链找 m_acceptDrops。 */
static XWidget* xwidget_findDndTarget(XWidget* top, const XPoint* pos)
{
    XWidget* hit = XWidget_childAt(top, pos);
    if (!hit) hit = top;
    while (hit && !hit->m_acceptDrops)
        hit = XWidget_parentWidget(hit);
    return hit; /* NULL=无人接受（Qt findDnDTarget 同语义）。 */
}

/** @brief 以给定类型克隆拖放事件（mime/data 借用源事件只读）。 */
static XDropEvent* xwidget_cloneDndEvent(const XDropEvent* src, int type,
                                         const XPoint* localPos)
{
    return XDropEvent_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, type, localPos,
                                &src->m_globalPosition, src->m_mimeType,
                                src->m_data);
}

static bool XWidget_dispatchDragDropEvent(XWidget* top, XEvent* event)
{
    XDropEvent* de = (XDropEvent*)event;
    XEventType type = XEvent_type(event);
    XWidget* target = NULL;
    if (!top || !event) return false;
    if (type != XEVENT_TYPE_DRAG_LEAVE) {
        XPoint pos = de->m_position;
        target = xwidget_findDndTarget(top, &pos);
    }
    if (type == XEVENT_TYPE_DROP) {
        /* DROP 只投已登记靶（未登记=序列外散落 DROP，不投递）。 */
        bool accepted = false;
        if (g_dndTargetWidget) {
            XPoint off = XWidget_accumulateOffset(g_dndTargetWidget);
            XPoint local;
            local.x = de->m_position.x - off.x;
            local.y = de->m_position.y - off.y;
            de->m_position = local;
            XWidget_sendEvent(g_dndTargetWidget, event);
            accepted = XEvent_isAccepted(event);
        }
        g_dndTargetWidget = NULL; /* 序列终止。 */
        return accepted;
    }
    if (type == XEVENT_TYPE_DRAG_LEAVE) {
        if (g_dndTargetWidget) {
            XPoint off = XWidget_accumulateOffset(g_dndTargetWidget);
            XPoint local;
            XDropEvent* leave;
            local.x = de->m_position.x - off.x;
            local.y = de->m_position.y - off.y;
            leave = xwidget_cloneDndEvent(de, XEVENT_TYPE_DRAG_LEAVE, &local);
            if (leave) {
                XEvent_accept((XEvent*)leave);
                XWidget_sendEvent(g_dndTargetWidget, (XEvent*)leave);
                XClassDelete((XEvent*)leave);
            }
        }
        g_dndTargetWidget = NULL;
        return true;
    }
    /* ENTER/MOVE：靶变化先旧靶 LEAVE，再新靶 ENTER（MOVE 原事件转投）。 */
    if (target != g_dndTargetWidget) {
        if (g_dndTargetWidget) {
            XPoint off = XWidget_accumulateOffset(g_dndTargetWidget);
            XPoint local;
            XDropEvent* leave;
            local.x = de->m_position.x - off.x;
            local.y = de->m_position.y - off.y;
            leave = xwidget_cloneDndEvent(de, XEVENT_TYPE_DRAG_LEAVE, &local);
            if (leave) {
                XEvent_accept((XEvent*)leave);
                XWidget_sendEvent(g_dndTargetWidget, (XEvent*)leave);
                XClassDelete((XEvent*)leave);
            }
        }
        g_dndTargetWidget = target;
        if (target) {
            XPoint off = XWidget_accumulateOffset(target);
            XPoint local;
            XDropEvent* enter;
            local.x = de->m_position.x - off.x;
            local.y = de->m_position.y - off.y;
            enter = xwidget_cloneDndEvent(de, XEVENT_TYPE_DRAG_ENTER, &local);
            if (enter) {
                XEvent_ignore((XEvent*)enter); /* 由接受者显式接受。 */
                XWidget_sendEvent(target, (XEvent*)enter);
                XClassDelete((XEvent*)enter);
            }
        }
    }
    if (target) {
        XPoint off = XWidget_accumulateOffset(target);
        de->m_position.x -= off.x;
        de->m_position.y -= off.y;
        XWidget_sendEvent(target, event);
        return XEvent_isAccepted(event);
    }
    return false;
}

/* ==================== 悬停上溯（指针移动的 WA_Hover 父链扇出） ==================== */

/**
 * @brief 悬停事件族的弹层门（对标 Qt 6.8.3 `qapplication.cpp:2091-2093` /
 *        `:2112-2113` / `:2796-2797` 的
 *        `!QApplication::activePopupWidget() ||
 *         QApplication::activePopupWidget() == w->window()`）。
 * @details 存在激活弹层时，悬停事件只投给弹层自身窗口内的控件——弹层
 *          之下窗口的控件不得因指针扫过而点亮（Qt 同款门；ENTER/LEAVE
 *          本身不受此门约束，门只加在 Hover* 伴生事件上）。
 * @param  self 目标控件；NULL 返回 true（无门可加）。
 * @return 允许投递悬停事件返回 true。
 */
static bool xwidget_hoverPopupAllows(const XWidget* self)
{
#if XAPPLICATION_ON && XGUIAPPLICATION_ON
    XWidget* popup;
    if (!self) return true;
    popup = XApplication_activePopupWidget();
    if (!popup) return true;
    return XWidget_topLevelWidget((const XWidget*)self) ==
           XWidget_topLevelWidget(popup);
#else
    (void)self;
    return true;
#endif /* XAPPLICATION_ON && XGUIAPPLICATION_ON */
}

/**
 * @brief 指针移动后沿接收者父链向声明 WA_Hover 的控件扇出 HoverMove。
 * @details 对齐 Qt 6.8 的悬停上溯唯一生成点——`QApplicationPrivate::
 *          processMouseEvent` 在 MouseMove 投递之后、以**同一接收者链**
 *          为范围再走一趟（`qapplication.cpp:2788-2806`）：
 *          `w = receiver; while (w) { if (w->testAttribute(Qt::WA_Hover) &&
 *          popupOk) notify_helper(w, QHoverEvent(HoverMove, ..., local));
 *          if (w->isWindow() || w->testAttribute(Qt::WA_NoMousePropagation))
 *          break; relpos += w->pos(); w = w->parentWidget(); }`。
 *          本框架此前只在控件的 ENTER/MOUSE_MOVE 槽里各自取坐标（组合框/
 *          微调框/滚动条的兜底口径），指针进入内嵌行编辑后父控件收不到
 *          任何带坐标通知 ⇒ 祖先的悬停子控件高亮滞留（B3 批登记的框架级
 *          缺口）。此处按 Qt 原文补齐：**单趟**父链走查（O(深度)，每链
 *          元素只做一次属性判定与一次事件投递，不做任何子树扫描，与 Qt
 *          同构；不存在按控件重复扫描的 O(深树) 路径）。
 *          局部坐标按父链**增量**换算（`local += child->m_windowRect`，
 *          与 Qt 的 `relpos += w->pos()` 同构），不在每级重算累计偏移。
 * @param target  本次移动的命中靶（childAt 结果；可为透明靶，需先上溯）。
 * @param top     派发顶层（局部坐标原点）。
 * @param topLocal 指针的顶层局部坐标（与 MOUSE_MOVE 派发同一份）。
 * @param source  源 MOUSE_MOVE 事件（取全局坐标与修饰键）。
 * @note 与 Qt 的接收者口径差异：Qt 的 receiver 已由命中测试跳过
 *       WA_TransparentForMouseEvents（`qwidgetwindow.cpp` 接收者循环），
 *       X 的 childAt 返回透明靶后由派发循环跳过投递，故这里同样先上溯到
 *       首个非透明控件再开始扇出。
 */
static void xwidget_dispatchHoverMove(XWidget* target, XWidget* top,
                                      const XPoint* topLocal,
                                      const XEvent* source)
{
    XWidget* w = target;
    XPoint local;
    XPoint receiverLocal;
    XPoint global;
    XPoint oldOffset;
    XKeyboardModifiers modifiers;
    if (!top || !topLocal || !source) return;
    /* 与派发循环同口径：透明靶不接收指针事件，首个非透明接收者才是
     * Qt 意义上的 receiver。 */
    while (w && XWidget_attrTest(&w->m_attributes,
                                 XWidgetAttribute_TransparentForMouseEvents)) {
        if (w == top) return;
        w = XWidget_parentWidget(w);
    }
    if (!w) return;
    modifiers = XMouseEvent_modifiers((const XMouseEvent*)source);
    global = XMouseEvent_globalPosition((const XMouseEvent*)source);
    oldOffset = XWidget_accumulateOffset(w);
    local.x = topLocal->x - oldOffset.x;
    local.y = topLocal->y - oldOffset.y;
    /* Qt 的 oldPos 槽传 `relpos - diff`（= receiver 局部坐标）且对链上
     * 每个控件都相同（qapplication.cpp:2794/2799），此处同口径。 */
    receiverLocal = local;
    while (w) {
        if (XWidget_attrTest(&w->m_attributes, XWidgetAttribute_Hover) &&
            xwidget_hoverPopupAllows(w)) {
            XHoverEvent* hover = XHoverEvent_create_ex(
                XCLASS_DEFAULT_MEMORY_TYPE, XEVENT_TYPE_HOVER_MOVE, &local,
                &global, &receiverLocal, modifiers);
            if (hover) {
                XWidget_sendEvent(w, (XEvent*)hover);
                XClassDelete((XEvent*)hover);
            }
        }
        /* Qt：处理完当前控件后遇到窗口或不向父传播位即停（窗口自身已
         * 收到 HoverMove）。 */
        if (w->m_isWindow ||
            XWidget_attrTest(&w->m_attributes,
                             XWidgetAttribute_NoMousePropagation))
            break;
        {
            XWidget* child = w;
            w = XWidget_parentWidget(w);
            if (!w) break;
            /* 父链增量换算（子矩形原点即子在父系中的位置，与
             * XWidget_accumulateOffset 的逐级求和同源）。 */
            local.x += child->m_windowRect.x;
            local.y += child->m_windowRect.y;
        }
    }
}

static bool XWidget_dispatchPointerEvent(XWidget* top, XEvent* event)
{
    XWidget* target;
    XPoint pos;
#if XPAINTER_VIEW_TRANSFORM_ON
    XPoint logical;
#endif
    XWidget* w;
    bool accepted = false;
    if (!top || !event) return false;
    if (XWidget_attrTest(&top->m_attributes, XWidgetAttribute_TransparentForMouseEvents))
        return false;
    pos = XWidget_eventPosition(event);
#if XPAINTER_VIEW_TRANSFORM_ON
    /* 统一坐标变换（输入侧逆映射，全部指针事件的单一汇聚点）：平台
     * 事件位置处于设备视口（客户区）坐标，应用级视图变换激活时先逆
     * 映射回逻辑窗口坐标再进入命中，与渲染正变换 painterViewTransform
     * 共用 XPainter 的同一比例存储与公式（mapViewportToWindow_static，
     * XPainter_setViewTransform_static 喂入）。鼠标/滚轮/ENTER 及悬停
     * 合成均经本入口，一处改动覆盖全通道；未激活时本调用返回**恒等点**
     * （返回值 == 输入）——[按值返回 2026-11-25] 原 bool 已随出参入口删除，
     * 这里无条件置回，取到的仍是同一逻辑坐标（恒等即原值，逐位一致）。
     * 逆映射只在顶层入口做一次：子控件局部坐标仍由下方父链纯减法得到，
     * 沿父链不再重复除法。置回事件位置供装饰拦截
     * （XWindowDecoration_handlePointer）与抓取改道读取同一逻辑坐标。 */
    logical = XPainter_mapViewportToWindow_static(&pos);
    pos = logical;
    XWidget_eventSetPosition(event, &pos);
#endif
    {
        /* 跨顶层改道的生效抓取者：控件级抓取优先（Qt grabMouse 语义），
           窗口域抓取次之（Qt grabForPopup 弹层窗口抓取语义——只改道跨窗
           事件，窗内照常命中分派，两登记互不抢占窗内行为）。 */
        XWidget* redirectGrab = g_mouseGrabWidget
                                    ? g_mouseGrabWidget
                                    : g_mouseGrabWindowScopeWidget;
        if (redirectGrab) {
            XWidget* grabTop = XWidget_topLevel(redirectGrab);
            if (grabTop && grabTop != top) {
                /* 跨顶层窗口的全局鼠标抓取（如弹出菜单的模态关闭）：把事件
                 * 坐标换算到抓取窗口的坐标系后转投，使点击其它窗口也能送达
                 * 抓取控件（对标 QWidget::grabMouse 的全局语义；平台
                 * XGrabPointer 可能因映射时序未生效，此路由作可靠兜底）。
                 * 窗口域抓取（2026-11-13）同走本改道：改道进抓取顶层后的
                 * 递归分派里，窗口域登记**不**进下方「直投抓取控件」分支
                 * ⇒ 弹层窗内照常 childAt 命中子控件、窗外点击照常收层。 */
                /* 跨顶层改道走单点 helper（2026-10-18，见上注）。 */
                XPoint local = XWidget_mapAcrossTopLevel(top, grabTop, &pos);
                XWidget_eventSetPosition(event, &local);
                return XWidget_dispatchPointerEvent(grabTop, event);
            }
        }
    }
#if XWIDGET_ON && XWINDOW_ON && XSTYLE_ON && XWINDOWEVENT_ON
    /* 框架窗口装饰输入拦截（无窗口管理器环境的自绘系统标题栏）：条带
     * 内事件全部接管（按钮/拖拽移动/双击最大化/右键系统菜单/滚轮吞
     *掉）；边缘改尺寸带仅在无子控件接住按下时接管（子控件优先，模块
     * 内自行 childAt 判定）。置于局部抓取分支之前：装饰拖拽经
     * grabMouse 收敛的 MOVE/RELEASE 仍须先到这里推进状态机。 */
    /* 【抓取优先 2026-10-31 真机残留根修】显式鼠标抓取在位且抓取者
     * 不是本窗口自身 ⇒ 事件归抓取者，装饰**不得**按条带吞掉。fbdev
     * 无 WM、标题条由框架自绘（CSD）：停靠面板脱靠成浮动态后，抓取在
     * 面板控件上，而手指正落在 CSD 标题条带内 ⇒ 装饰吞掉 MOVE/RELEASE
     * ⇒ ①面板不跟手（浮动后每步 MOVE 到不了面板控件）；②抬起时的
     * RELEASE 也被吞 ⇒ 拖动永不收口、落点指示器留屏＝真机「拖动有
     * 残留、脱手不重绘」根因。桌面 WM 态装饰不接管（原生标题条由 WM
     * 画）⇒ 桌面不复现，与「桌面无残留、fbdev 屏有残留」现场一致。
     * 装饰自身拖动/改尺寸的抓取者即本窗口（XWidget_grabMouse(top)），
     * 不受此门影响（其 MOVE/RELEASE 仍须先到装饰推进状态机）。 */
    if (XWindowDecoration_activeFor(top) &&
        XWindowDecoration_handlePointer(top, event))
        return true;
#endif
    if (g_mouseGrabWidget &&
        XWidget_topLevel(g_mouseGrabWidget) == top) {
        /* 鼠标抓取：直接投递抓取控件，不再按命中测试分派（对标 QWidget grabMouse）。 */
        target = g_mouseGrabWidget;
    } else {
        /* [隐式抓取 2026-10-07] Qt buttonDown 语义：按住任一按键期间的
         * MOUSE_MOVE 与 RELEASE 一律改投按压靶（qt_button_down），拖出
         * 控件后按钮不再卡下压态、RELEASE 不丢失；全部按键松开时在投
         * 递后清除（下方）。显式 grabMouse 优先级仍高于本隐式抓取。
         * 触摸合成的鼠标事件不参与（Qt 同口径：合成事件已带 per-point
         * 隐式抓取，混入 buttonDown 会破坏多点 per-id 路由）。
         * [越界读根修 2026-10-11] 类型判定必须先于 m_synthesized 解引
         * 用——本入口还收 ENTER/LEAVE 等非鼠标负载事件（如
         * XWindowSystemInterface_handleEnterEvent 投递的 XEnterEvent，
         * 比 XMouseEvent 小），先强转后判型即小对象尾部越界读：分配块
         * 落在堆段末尾时越数字节踩进未映射页，AV 地址恒为页对齐
         * （用户实测双击最大化循环后崩，0x04D1A000/0x0BE58000）。
         * XEvent_type 只读各事件共有的基类头部，恒安全；MOVE/RELEASE
         * 均为真 XMouseEvent，其后解引用合法。 */
        if (g_buttonDownWidget &&
            (XEvent_type(event) == XEVENT_TYPE_MOUSE_MOVE ||
             XEvent_type(event) == XEVENT_TYPE_MOUSE_BUTTON_RELEASE) &&
            !((const XMouseEvent*)event)->m_synthesized) {
            target = g_buttonDownWidget;
        } else {
            target = XWidget_childAt(top, &pos);
            if (!target) {
                const XRegion* topMask = top ? &top->m_mask : NULL;
                /* 顶层自身有遮罩且点不在遮罩内时不再回退到顶层（对该点不派发）。 */
                if (!topMask || topMask->count <= 0 ||
                    XRegion_contains(topMask, pos.x, pos.y))
                    target = top;
            }
        }
    }
    if (XEvent_type(event) == XEVENT_TYPE_MOUSE_BUTTON_PRESS) {
        /* 初按登记按压靶（g_buttonDownWidget=qt_button_down；合成事件
         * 不登记，见上）。 */
        if (!((const XMouseEvent*)event)->m_synthesized)
            g_buttonDownWidget = target;
    } else if (XEvent_type(event) == XEVENT_TYPE_MOUSE_BUTTON_RELEASE &&
               g_buttonDownWidget &&
               ((const XMouseEvent*)event)->m_buttons == XMouseButton_NoButton) {
        /* 全部按键松开：先收闸再投递（target 局部变量已持按压靶，
         * 投递循环不受清除影响）。 */
        g_buttonDownWidget = NULL;
    }
    /* 按下位置驱动虚拟键盘（标准触摸 UX；XGui 扩展经 XGuiApplication
     * 转发，本核心对键盘类型零依赖）：指针 PRESS 命中受支持编辑框→键
     * 盘弹出/重绑（已弹同框保持），命中非编辑区域（页面空白/按钮/标
     * 签）→收起（点空白不迁移焦点也能收，守护 200ms 焦点边沿降为换框
     * 兜底）；键盘自身按键不受影响（通知侧子树豁免）。单次汇聚点=本
     * 函数命中测试后：真实鼠标与 touch→mouse 合成 press 同路（原生触
     * 摸被控件接受的序列不经本函数，由守护兜底）；点击外部收起与同框
     * retap 重弹双向语义见 XVirtualKeyboard_notifyPress。 */
#if XAPPLICATION_ON && XGUIAPPLICATION_ON
    if (XEvent_type(event) == XEVENT_TYPE_MOUSE_BUTTON_PRESS)
        XGuiApplication_virtualKeyboardNotifyPress(target);
#endif
    /* [集中移焦 2026-10-07] 对标 Qt giveFocusAccordingToFocusPolicy
     * （qapplication.cpp:3661：Press/DblClick 按 ClickFocus 位、Wheel 按
     * WheelFocus 位，先于事件送达）：命中靶策略含点击焦点位时以
     * Mouse 原因移焦。NoFocus 不动；各类内既有移焦调用语义保持
     * （setFocus 同靶幂等，不产生行为差）。
     * 【父链上溯 2026-11-05】对标 Qt（qapplication.cpp:3693-3714）：
     * 命中靶不可聚焦时沿**父链**上溯找可聚焦祖先（Qt 的 while 循环：
     * 逐级 parentWidget()，遇 isWindow 截断），并要求命中靶本体与
     * 其最深代理**同时**满足策略位（shouldSetFocus，qapplication.cpp:
     * 3717-3728）。此前 X 只判命中靶 → 点击不可聚焦容器时焦点不落，
     * 与 Qt 相反（最常见的交互语义差异）。 */
    if (target &&
        (XEvent_type(event) == XEVENT_TYPE_MOUSE_BUTTON_PRESS ||
         XEvent_type(event) == XEVENT_TYPE_MOUSE_BUTTON_DBL_CLICK)) {
        /* 对标 Qt：viewport 等命中靶的焦点判定沿 focusProxy 链解析
         * （qabstractscrollarea.cpp:272 viewport->setFocusProxy(q)——
         * 点击视口时以滚动区自身的策略位为准，proxy 靶 NoFocus 不致
         * 移焦死路）。 */
        XWidget* focusProbe = XWidget_deepestFocusProxy(target);
        XWidgetFocusPolicy policy = XWidget_focusPolicy(
            focusProbe ? focusProbe : target);
        /* Qt 口径：命中靶本体与最深代理必须**同时**含点击焦点位。 */
        bool targetPolicyOk =
            (XWidget_focusPolicy(target) & XWidgetFocusPolicy_ClickFocus) != 0;
        bool proxyPolicyOk =
            !focusProbe || focusProbe == target ||
            (XWidget_focusPolicy(focusProbe) &
             XWidgetFocusPolicy_ClickFocus) != 0;
        if (targetPolicyOk && proxyPolicyOk) {
            XWidget_setFocus_2(focusProbe ? focusProbe : target,
                                   XFocusReason_Mouse);
        } else {
            /* 沿父链上溯找可聚焦祖先（Qt qapplication.cpp:3693-3714）。 */
            XWidget* anc = XWidget_parentWidget(target);
            while (anc) {
                XWidget* ancProxy = XWidget_deepestFocusProxy(anc);
                XWidgetFocusPolicy ancPolicy = XWidget_focusPolicy(
                    ancProxy ? ancProxy : anc);
                bool ancOk =
                    (XWidget_focusPolicy(anc) &
                     XWidgetFocusPolicy_ClickFocus) != 0;
                bool ancProxyOk =
                    !ancProxy || ancProxy == anc ||
                    (XWidget_focusPolicy(ancProxy) &
                     XWidgetFocusPolicy_ClickFocus) != 0;
                if (ancOk && ancProxyOk) {
                    XWidget_setFocus_2(ancProxy ? ancProxy : anc,
                                           XFocusReason_Mouse);
                    break;
                }
                if (XWidget_isWindow(anc)) break;
                anc = XWidget_parentWidget(anc);
            }
        }
    } else if (target && XEvent_type(event) == XEVENT_TYPE_WHEEL) {
        XWidget* focusProbe = XWidget_deepestFocusProxy(target);
        XWidgetFocusPolicy policy = XWidget_focusPolicy(
            focusProbe ? focusProbe : target);
        if ((policy & XWidgetFocusPolicy_WheelFocus) ==
            XWidgetFocusPolicy_WheelFocus)
            XWidget_setFocus_2(focusProbe ? focusProbe : target,
                                   XFocusReason_Mouse);
    }
    w = target;
    while (w) {
        XPoint off = XWidget_accumulateOffset(w);
        XPoint local;
        local.x = pos.x - off.x;
        local.y = pos.y - off.y;
        XWidget_eventSetPosition(event, &local);
        if (!XWidget_attrTest(&w->m_attributes, XWidgetAttribute_TransparentForMouseEvents)) {
            XWidget_sendEvent(w, event);
#if XWINDOWSYSTEMINTERFACE_ON && XWINDOW_ON && XWINDOWEVENT_ON
            /* 悬停合成器回报钩子（第八轮 R1 悬停收口，见
               XWindowSystemInterface.c xwsi_hoverTopForWindow 回退④注）：
               原生窗边界 ENTER 经本桥命中实投时，把首个非透明接收者
               （w==target，与 xwsi_hoverPickTarget 同口径）回报给合成器
               登记——纯悬停冷会话三锚全空时，合成器据此以登记靶为回退锚
               解析窗→顶层并换靶。合成器自派的链上 ENTER 走
               XCoreApplication_sendEvent 直投控件事件槽、不经本桥，无重
               入；传播链后续接收者不回报（悬停靶=命中靶，非上抛靶）。 */
            if (XEvent_type(event) == XEVENT_TYPE_ENTER && w == target)
                XWindowSystemInterface_setHoverTarget(w);
#endif
            if (XEvent_isAccepted(event)) {
                accepted = true;
                break;
            }
            if (XWidget_attrTest(&w->m_attributes, XWidgetAttribute_NoMousePropagation)) break;
        }
        if (w == top) break;
        w = XWidget_parentWidget(w);
    }
    /* 悬停上溯（对标 Qt 6.8.3 qapplication.cpp:2788-2806）：MouseMove
     * 投递之后沿同一接收者父链，给每个声明 WA_Hover 的控件补发带坐标的
     * HoverMove——指针落在内嵌行编辑等深层子控件上时，组合框/微调框/
     * 滚动条等祖先仍能拿到悬停更新（详见 xwidget_dispatchHoverMove 注）。
     * 只对 MOUSE_MOVE 生效（Qt 同款）；不受事件接受位影响（Qt 亦然——
     * hover 扇出在接收者循环之外，按链投递）。 */
    if (XEvent_type(event) == XEVENT_TYPE_MOUSE_MOVE)
        xwidget_dispatchHoverMove(target, top, &pos, event);
    if (accepted) return true;
#if XWINDOWEVENT_ON
    /* 对标 Qt：右键按下未被接受时合成上下文菜单事件，发给命中控件
       （QGuiApplicationPrivate::processMouseEvent 在 press 未接受且
       button==RightButton 时向窗口合成 QContextMenuEvent，最终由
       QWidgetWindow 转发到鼠标下控件）。
       坐标契约：local 必须逐接收者换算（pos − 累计偏移），global 以
       顶层本地坐标统一换算——此前 local 取传播循环改写后的最后一个
       接收者坐标、global 又按 target 本地坐标换算，双重偏移导致菜单
       弹出位置错误（14.124 补充四 ①）。
       传递契约：接收者未显式接受时沿父链继续投递——滚动区内部
       viewport 等无上下文菜单槽的控件会静默吞掉事件，导致多行编辑
       右键无菜单（14.124 补充四 ②）；Qt 中被忽略的 QContextMenuEvent
       同样交由父级处理。 */
    if (!XEvent_isAccepted(event) &&
        XEvent_type(event) == XEVENT_TYPE_MOUSE_BUTTON_PRESS &&
        ((const XMouseEvent*)event)->m_button == XMouseButton_RightButton) {
        XWidget* w = target;
        while (w) {
            XContextMenuEvent* ctx;
            XPoint off = XWidget_accumulateOffset(w);
            XPoint local;
            XPoint global;
            local.x = pos.x - off.x;
            local.y = pos.y - off.y;
            global = XWidget_mapToGlobal(top, &pos);
            ctx = XContextMenuEvent_create_ex(
                XCLASS_DEFAULT_MEMORY_TYPE, XEVENT_TYPE_CONTEXT_MENU, &local,
                &global, XContextMenuReason_Mouse,
                ((const XMouseEvent*)event)->m_modifiers);
            if (ctx) {
                XEvent_ignore((XEvent*)ctx); /* 默认忽略：处理者显式接受 */
                XWidget_sendEvent(w, (XEvent*)ctx);
                if (XEvent_isAccepted((XEvent*)ctx)) {
                    XClassDelete((XEvent*)ctx);
                    return true;
                }
                XClassDelete((XEvent*)ctx);
            }
            if (w == top) break;
            w = XWidget_parentWidget(w);
        }
    }
#endif /* XWINDOWEVENT_ON */
    return XEvent_isAccepted(event);
}

/* ==================== ShortcutOverride 询问（对标 QEvent::ShortcutOverride） ==================== */

/** @brief 虚表槽位指针比较用的通用函数指针型（仅作恒等比较，不调用）。 */
typedef void (*XWidgetVtableSlot)(void);

#if XLINEEDIT_ON && XLINECONTROL_ON
/**
 * @brief      行编辑族判定并取编辑控制器（ShortcutOverride 接收侧，内部）。
 * @details    判据=虚表 Copy 槽与 XLineEdit_class_init() 共享表同函数指针：
 *             XVTABLE_INHERIT_XCLASS(XLineEdit) 把基类槽位复制进子类表，
 *             而 XComboEdit（XComboBox.c 内嵌可编辑下拉框行编辑）与
 *             XItemLineEditor（XItemDelegate.c 视图单元格编辑器）均只覆写
 *             按键/失焦槽，结构上等价 is-a-XLineEdit，并自动覆盖未来未
 *             覆写 Copy 槽的子类；两个子类结构体均以 XLineEdit m_base 为
 *             首成员（XComboEdit 见 XComboBox.c xcomboEdit_create），故
 *             (XLineEdit*) 向下转换地址不变。壳→控制器转交对标
 *             QLineEdit::event 的 ShortcutOverride 分支
 *             （qlineedit.cpp:1451 → control->processShortcutOverrideEvent）。
 * @param      self 待判定控件；可为 NULL。
 * @return     行编辑族的编辑控制器；非行编辑族返回 NULL。
 */
static XLineControl* xwidget_shortcutOverrideLineControl(XWidget* self)
{
    XVtable* vt;
    XVtable* le;
    if (!self) return NULL;
    vt = XClassGetVtable(self);
    le = XLineEdit_class_init();
    if (!vt || !le) return NULL;
    if (XVtableGetFunc(vt, EXClass_Copy, XWidgetVtableSlot) ==
        XVtableGetFunc(le, EXClass_Copy, XWidgetVtableSlot))
        return ((XLineEdit*)self)->m_control;
    return NULL;
}
#endif /* XLINEEDIT_ON && XLINECONTROL_ON */

#if XTEXTCONTROL_ON && XPLAINTEXTEDIT_ON
/**
 * @brief      多行编辑族 ShortcutOverride 转交（接收侧，内部）。
 * @details    判据=虚表 Deinit 槽与 XPlainTextEdit_class_init() 同函数指针
 *             （XPlainTextEdit 仅覆写 Deinit 槽；XTextEdit 的键入经聚焦的
 *             内嵌 XPlainTextEdit 承载，同落本判据）。命中后转交
 *             XTextControl_processEvent——其 XEVENT_TYPE_SHORTCUT_OVERRIDE
 *             分支按既有口径决定 accept/ignore；非本族控件不转交，事件
 *             保持忽略（快捷键照常激活）。
 * @param      self 接收到询问事件的控件；可为 NULL。
 * @param      ke   ShortcutOverride 询问事件。
 */
static void xwidget_shortcutOverrideDelegate(XWidget* self, XKeyEvent* ke)
{
    XVtable* vt;
    XVtable* pte;
    if (!self || !ke) return;
    vt = XClassGetVtable(self);
    pte = XPlainTextEdit_class_init();
    if (!vt || !pte) return;
    if (XVtableGetFunc(vt, EXClass_Deinit, XWidgetVtableSlot) ==
        XVtableGetFunc(pte, EXClass_Deinit, XWidgetVtableSlot)) {
        XPlainTextEdit* edit = (XPlainTextEdit*)self;
        if (edit->m_control)
            XTextControl_processEvent(edit->m_control, (XEvent*)ke);
    }
}
#endif /* XTEXTCONTROL_ON && XPLAINTEXTEDIT_ON */

/**
 * @brief      快捷键激活前的 ShortcutOverride 询问（内部）。
 * @details    对标 qt_sendShortcutOverrideEvent
 *             （qwindowsysteminterface.cpp:1175-1199）与
 *             qapplication.cpp:2665-2675：命中快捷键后、激活前，向焦点
 *             对象发送 QEvent::ShortcutOverride；控件 accept（文本编辑
 *             要吃这颗键，如行编辑的裸字母/Shift+字母）则调用方跳过
 *             快捷键激活，按键随后按正常路径送达焦点控件；ignore 才
 *             真正激活快捷键。询问范围与下方按键投递同口径：仅同顶层
 *             的当前焦点控件；禁用控件不询问（对标 QWidget::event 丢弃
 *             禁用控件的键盘输入）。
 * @param      top  正在派发按键的顶层控件。
 * @param      key  原始 KEY_PRESS 事件。
 * @return     true=焦点控件接受覆盖（跳过 XShortcut_activate）。
 */
static bool xwidget_shortcutOverrideAsk(const XWidget* top, const XKeyEvent* key)
{
    XWidget* focus = g_focusWidget;
    XKeyEvent ask;
    if (!focus || !key) return false;
    if (XWidget_topLevel(focus) != top) return false;
    if (!XWidget_isEnabled(focus)) return false;
    XKeyEvent_init(&ask, XEVENT_TYPE_SHORTCUT_OVERRIDE,
                   key->m_key, key->m_modifiers);
    XEvent_ignore((XEvent*)&ask); /* 默认忽略：接收侧显式 accept 才覆盖 */
    XWidget_sendEvent(focus, (XEvent*)&ask);
    XClassDeinit((XClass*)&ask); /* 栈上询问事件：无堆资源，走基类清理 */
    return XEvent_isAccepted((XEvent*)&ask);
}

/** @brief 键盘事件投递：优先焦点控件，其次顶层控件；未接受沿父链上抛。 */
static bool XWidget_dispatchKeyEvent(const XWidget* top, XEvent* event)
{
    XWidget* target;
    XEventType type;
    bool bubble;
    if (!top || !event) return false;
    type = XEvent_type(event);
    /* 屏幕键盘按键转化层（XGui 扩展，2026-10-04 用户反馈根修；对标
       Qt 输入法拦截按键语义 QInputMethod::filterEvent）：面板弹出时
       按键先进键盘转化——组串中数字 1..9 选对应编号候选、字母/空格/
       退格/回车进组串链；消费即终止分派（按键不再进焦点控件），未消
       费（英文态打字/面板未弹/单例缺席 peek 恒 NULL 零开销）照常走
       下方快捷键与焦点控件投递。位置在快捷键匹配之前——转化层优先
       级最高（组串态数字键永远意味着选候选，不是快捷键也不是字符）。 */
    if (type == XEVENT_TYPE_KEY_PRESS &&
        XGuiApplication_virtualKeyboardNotifyKey(
            (int)((XKeyEvent*)event)->m_key,
            ((XKeyEvent*)event)->m_modifiers))
        return true;
    /* 快捷键优先（对标 QShortcutMap：按键先过快捷键表，命中即消费）。
     * 命中后、激活前先向焦点控件发 ShortcutOverride 询问（对标
     * qt_sendShortcutOverrideEvent，qwindowsysteminterface.cpp:1175）：
     * 焦点是文本编辑控件且这颗键要进编辑框（如裸字母 t 对 #32b）时
     * accept → 跳过快捷键，按键继续走下方焦点控件正常投递；否则照旧
     * 激活快捷键。 */
    if (type == XEVENT_TYPE_KEY_PRESS) {
        /* [台账 §B12 2026-11-15] 修饰位感知：按键的修饰位随事件携带
         * （XKeyEvent::m_modifiers，平台后端已端到端翻译），匹配走
         * XShortcut_match_2 → Ctrl+S 与 S 是两条互不干扰的快捷键。
         * 此前只传键码（等价 NoModifier），带修饰位的序列永远匹配不上。 */
        XShortcut* sc = XShortcut_match_2(
            (int)((XKeyEvent*)event)->m_key,
            ((const XKeyEvent*)event)->m_modifiers, (XShortcutContext)0,
            g_focusWidget);
        if (sc) {
            /* [P3-33 2026-11-11] 自动重复守卫（对标 QShortcutMap::tryShortcut，
             * qshortcutmap.cpp:588-591：
             *   `if (!next || (e->isAutoRepeat() && !next->autorepeat))
             *        return;`）——按住不放产生的重复键对
             * autoRepeat=false 的快捷键**不激活**，但按键本身不被消费：
             * 落到下方焦点控件投递（Qt 那个 return 也只放弃快捷键激活，
             * QKeyEvent 照常发给控件）。autoRepeat 缺省 true ⇒ 与旧行为
             * 完全一致。平台后端已端到端携带该标志
             * （XKeyEvent::m_autoRepeat / XKeyEvent_setAutoRepeat），无需
             * 新事件类型。 */
            if (!((const XKeyEvent*)event)->m_autoRepeat ||
                XShortcut_autoRepeat(sc)) {
                if (!xwidget_shortcutOverrideAsk(top,
                                                 (const XKeyEvent*)event)) {
                    /* 激活也带修饰位：歧义判定按**完整序列**（Ctrl+S 与
                     * Alt+S 不算歧义，对标 QShortcutMap 以 keySequence 为键）。 */
                    XShortcut_activate_2(
                        sc, (int)((XKeyEvent*)event)->m_key,
                        ((const XKeyEvent*)event)->m_modifiers);
                    return true;
                }
            }
        }
    }
    target = g_keyboardGrabWidget;
    if (!target || XWidget_topLevel(target) != top)
        target = g_focusWidget;
    if (!target || XWidget_topLevel(target) != top) target = (XWidget*)top;
    /* 仅按键按下/释放参与父链上抛；输入法事件仍单点投递（对标 Qt：
       QInputMethodEvent 只发焦点控件，不做父链传播）。键盘抓取
       （g_keyboardGrabWidget）仅决定起点，沿用既有目标选择逻辑。 */
    bubble = (type == XEVENT_TYPE_KEY_PRESS ||
              type == XEVENT_TYPE_KEY_RELEASE);
    if (target) {
        XWidget* w = target;
        while (w) {
            XWidget_sendEvent(w, event);
            /* 对标 Qt：焦点控件 ignore 的按键沿父链逐级重投（QKeyEvent
               在 QApplication::notify 的父链传播），接受即止；到达顶层
               或链中窗口型控件不再外抛。QDialog 依赖该传播实现"行编辑
               有焦点时 Esc 也 reject"：子行编辑 ignore → 对话框
               keyPress 收到 Esc → reject。此前仅投单个 target，ignore
               后事件直接丢弃（复扫 P1-1；上抛范式与
               XWidget_dispatchPointerEvent 的父链传播同口径）。 */
            if (XEvent_isAccepted(event)) return true;
            if (w == (XWidget*)top || w->m_isWindow) break;
            w = XWidget_parentWidget(w);
        }
        return XEvent_isAccepted(event);
    }
    return XWidget_event_base((XWidget*)top, event);
}

/** @brief 按命中测试 + 父链传播投递定位类输入事件（触摸/数位板共用）。
 * @details 参照 XWidget_dispatchPointerEvent 的命中与坐标平移方式，但不含
 *          鼠标抓取与右键上下文菜单合成（两者是 QMouseEvent 专属语义）。
 *          命中：childAt 按主点位置（对标 QWidgetWindow::handleTouchEvent
 *          / handleTabletEvent 的 childAt 形态）；传播：接收者未接受时沿
 *          父链继续（与鼠标同一 accept 语义）。
 * @return 接受事件的控件（含沿父链上溯后接受者）；无人接受返回 NULL。 */
static XWidget* XWidget_dispatchInputAt(XWidget* top, XEvent* event)
{
    XWidget* target;
    XPoint pos;
    XWidget* w;
    XPoint prevOff;
    if (!top || !event) return NULL;
    pos = XWidget_eventPosition(event);
    XPoint_init(&prevOff, 0, 0);
    target = XWidget_childAt(top, &pos);
    if (!target) {
        const XRegion* topMask = &top->m_mask;
        /* 与指针派发一致：顶层有遮罩且点不在遮罩内时不派发。 */
        if (topMask->count > 0 && !XRegion_contains(topMask, pos.x, pos.y))
            return NULL;
        target = top;
    }
    w = target;
    while (w) {
        XPoint off = XWidget_accumulateOffset(w);
        XPoint local;
        local.x = pos.x - off.x;
        local.y = pos.y - off.y;
        XWidget_eventSetPosition(event, &local);
        /* 触摸逐点坐标随接收者同步平移（[2026-10-25 触摸坐标口径归一]
           Qt 口径：整份事件随接收控件平移——主点与逐点列表**同一坐标空间**
           （QPointerEvent 的点随 QWidgetWindow 的事件平移一并换算）。
           此前只平移主点（XWidget_eventSetPosition 仅改主点字段），逐点
           列表留顶层局部 → 消费逐点坐标的控件（如远控客户端把触摸点逆映射
           成远端坐标）会整体偏一个「控件在顶层内的原点偏移」：安卓走触摸
           通道偏、桌面走鼠标通道不偏。增量式（相对上一级）避免沿父链累减。 */
        if (XEvent_type(event) == XEVENT_TYPE_TOUCH_BEGIN ||
            XEvent_type(event) == XEVENT_TYPE_TOUCH_UPDATE ||
            XEvent_type(event) == XEVENT_TYPE_TOUCH_END ||
            XEvent_type(event) == XEVENT_TYPE_TOUCH_CANCEL) {
            XTouchEvent* te = (XTouchEvent*)event;
            int dx = prevOff.x - off.x;
            int dy = prevOff.y - off.y;
            int k;
            if (dx || dy) {
                for (k = 0; k < te->m_pointCount; ++k) {
                    te->m_points[k].m_position.x += dx;
                    te->m_points[k].m_position.y += dy;
                }
            }
        }
        prevOff = off;
        if (!XWidget_attrTest(&w->m_attributes, XWidgetAttribute_TransparentForMouseEvents)) {
            XWidget_sendEvent(w, event);
            if (XEvent_isAccepted(event)) return w;
            if (XWidget_attrTest(&w->m_attributes, XWidgetAttribute_NoMousePropagation)) break;
        }
        if (w == top) break;
        w = XWidget_parentWidget(w);
    }
    return NULL;
}

/** @brief 合成鼠标事件并复用鼠标命中/派发管线（对标 QGuiApplicationPrivate::
 *         synthesizeMouseFromTouchEvents 的 QMouseEvent 语义）。
 * @details topLocal 为触摸主点的顶层局部坐标（与鼠标事件同一坐标系契约），
 *          经 XWidget_dispatchPointerEvent 做命中测试 + 父链传播 + 逐接收者
 *          坐标换算；来源标志置 m_synthesized=1（对标 Qt 的
 *          MouseEventSynthesizedBySystem，经 XMouseEvent_isSynthesized
 *          可与真实鼠标区分）。
 * @return 合成鼠标事件被接受返回 true；分配失败/无人接受返回 false。 */
static bool XWidget_synthesizeMouseFromTouch(XWidget* top, XEventType type,
                                             XMouseButton button,
                                             XMouseButton buttons,
                                             const XPoint* topLocal)
{
    XMouseEvent* mouse;
    bool accepted;
    if (!top || !topLocal) return false;
    mouse = XMouseEvent_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, type, button,
                                  (XKeyboardModifiers)XKeyboardModifier_NoModifier,
                                  *topLocal);
    if (!mouse) return false;
    /* 全局坐标补全（2026-10-04 拖动对话框白屏/冻结根修）：合成事件此前
     * 只带顶层局部坐标、globalPosition 恒 (0,0)——fbdev 装饰拖拽按
     * globalPosition 差分 applyMove，锚点与增量全零 ⇒ 对话框冻结且松手
     * 清扫把面板\对话框整片洗成桌面底色（真机实证）。此处按 fbinput
     * 同一口径补 global = 顶层窗口全局原点 + 顶层局部坐标。 */
    {
        XPoint synthGlobal;
        synthGlobal.x = top->m_windowRect.x + topLocal->x;
        synthGlobal.y = top->m_windowRect.y + topLocal->y;
        XMouseEvent_setGlobalPosition(mouse, &synthGlobal);
    }
    XMouseEvent_setButtons(mouse, buttons);
    XMouseEvent_setSynthesized(mouse, true); /* 合成来源标志。 */
    /* [2026-11-17 合并修复] 合成事件按框架惯例**先置未接受**再派发
     * （同款先例：合成 DRAG_ENTER 的 `XEvent_ignore(enter)`——「由接受
     * 者显式接受」，XWidget.c:2867）。XEvent_init 缺省 m_accepted=true，
     * 于是接收方「不 accept」与「接受」不可区分 ⇒ 框架的右键上下文菜单
     * 合成闸（`!XEvent_isAccepted(event) && button==RightButton`，
     * XWidget.c:3116）永远不成立 ⇒ 触摸长按合成的右键按下弹不出
     * CONTEXT_MENU（回归锁 Test/XGuiTest/XTouchMultiPointTest.c 的
     * 「4.4 long-press：右键按下自动弹 CONTEXT_MENU」）。
     * 置未接受后：接收方显式 accept ⇒ 认领（行为不变）；不 accept ⇒
     * 保持未接受 ⇒ 触发框架的上下文菜单合成（Qt 同款：右键按下未被
     * 接受才由 QGuiApplication 合成 QContextMenuEvent）。 */
    XEvent_ignore((XEvent*)mouse);
    /* 触摸时间戳透传：合成鼠标事件继承源触摸序列时间（对标 Qt 合成
       QMouseEvent 继承触摸 timestamp 语义）；无同步触摸派发时为 0。 */
#if XWINDOWSYSTEMINTERFACE_ON && XWINDOW_ON && XWINDOWEVENT_ON
    XMouseEvent_setTimestamp(mouse, XWindowSystemInterface_touchTimestamp());
#endif
    accepted = XWidget_dispatchPointerEvent(top, (XEvent*)mouse);
    XClassDelete((XEvent*)mouse);
    return accepted;
}

/** @brief 触摸手势下发（XGui 扩展统一手势通道）：构造手势标记的
 *         XGestureEvent（type=XEVENT_TYPE_TOUCH_DRAG、m_gestureType=
 *         手势类型、m_state=手势状态）经指针派发管线（装饰拦截+鼠标
 *         抓取改道+命中父链传播）送达命中控件，控件经 TouchDragEvent
 *         虚槽定夺——接受=true=控件认领该手势（调用方按手势语义免合成/
 *         转拖动模式分流），无人接受=false=回落既有合成语义。
 *         位置取手势判定基准（序列起点，非当前指尖）：平移手势 Started
 *         的判定域=按压落点（压在哪块拖动面即由那块控件定夺，越阈时指尖
 *         已滑出面板的边界序列不误判），长按/双击同域；Updated/Finished/
 *         Canceled 位置=当前主点。
 * @details 手势类型与状态对齐 Qt（[减负对齐 QTouchEvent 2026-10-29]：
 *          手势载荷自 XTouchEvent 迁出，统一由 XGui/Gesture 的
 *          XGestureEvent 承载）：原四类拖动手势 DragBegin/DragUpdate/
 *          DragEnd/DragCancel 映射为**平移手势的四个状态**
 *          (Pan + Started/Updated/Finished/Canceled)，与 Qt
 *          QPanGesture 的状态序列一一对应。
 * @param gestureType 手势类型（存 XGestureEventType）。
 * @param gestureState 手势状态（存 XGestureState）。
 * @param dragModeOut 非空时回填被接受事件上的拖动模式标记
 *        （XGestureDragMode；无人接受或调用方不关心传 NULL——回填值
 *        仅平移 Started 认领路径消费，其余手势恒 SimulateMouse 无副作用）。 */
static bool xwidget_touchGestureNotify(XWidget* top, int gestureType,
                                        int gestureState,
                                        const XPoint* topLocal,
                                        const XPoint* globalPos,
                                        int* dragModeOut)
{
    XGestureEvent* drag;
    bool accepted;
    if (!top || !topLocal) return false;
    drag = XGestureEvent_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                   XEVENT_TYPE_TOUCH_DRAG);
    if (!drag) return false;
    drag->m_gestureType = (uint8_t)gestureType;
    drag->m_state = (uint8_t)gestureState;
    drag->m_position = *topLocal;
    drag->m_lastPosition = *topLocal;
    drag->m_startPosition = *topLocal;
    if (globalPos) drag->m_globalPosition = *globalPos;
    /* 【认领判定根修 2026-11-21】缺省「**未认领**」：XEvent 缺省已接受
     *   （对标 Qt 6.8 QEvent::m_accept = true，qcoreevent.h:344），若不
     *   先置忽略位，则命中控件只要**覆写** TouchDragEvent 槽而未显式
     *   ignore（生产控件普遍如此：XAbstractScrollArea 的非认领分支直接
     *   return、XVirtualKeyboard 的非认领分支同样），事件仍停在「已接受」
     *   态 ⇒ dispatchPointerEvent 首个命中控件即 break ⇒ 判定为「已认领」
     *   ⇒ 双击不合成 DBL_CLICK、拖动走左键按住仿真而非滚轮、长按不合成
     *   右键（2026-11-21 实测：多点触摸 4.2/4.3/4.4 与虚拟键盘 ⑦.9 二拍
     *   全灭）。
     *   先 ignore ⇒ 只有控件**显式 accept** 才算认领——与 Qt「控件事件
     *   槽默认 ignore、认领方显式 accept」同款（qwidget.cpp:9532-9534
     *   QWidget::mousePressEvent 首行 event->ignore()）。 */
    XEvent_ignore((XEvent*)drag);
    accepted = XWidget_dispatchPointerEvent(top, (XEvent*)drag);
    if (accepted && dragModeOut)
        *dragModeOut = XGestureEvent_dragMode(drag);
    XClassDelete((XEvent*)drag);
    return accepted;
}

/* ==================== 主点触摸手势状态机（单击/双击/长按/拖动） ==================== */

/** 双击布防再按下最小间隔 ms：前次 tap 收口后该间隔内的再次 BEGIN 视为
 *  电阻屏接触抖动（幻触沿），不布防双击、照常合成普通 press。真指二次
 *  点击须物理抬离再落下，抬落间隔实测少低于 50ms；TSC2007 抖动沿成对
 *  出现在 1~3 个报文帧内（<30ms）。真机症状（RK3506+TSC2007）：菜单
 *  分割条一触即收（抖动沿被布防成双击→DBL_CLICK→handleClicked(index,1)
 *  切换折叠）且拖动断流（布防序列不合成 press，转拖后无挂按键）。 */
#define XWIDGET_TOUCH_DBL_ARM_MIN_GAP_MS 50

/** @brief 查询双击判定间隔 ms（对标 QApplication::doubleClickInterval；
 *         XApplication 不可用时回退 Qt 默认 400）。 */
static int xwidget_gestureDoubleClickInterval(void)
{
#if XAPPLICATION_ON && XGUIAPPLICATION_ON
    int ms = XApplication_doubleClickInterval(); /* 内部已带 400 回退。 */
    if (ms > 0) return ms;
#else
    (void)0;
#endif /* XAPPLICATION_ON && XGUIAPPLICATION_ON */
    return 400;
}

/** @brief 查询长按判定间隔 ms（对标 QStyleHints::mousePressAndHoldInterval；
 *         XStyleHints 不可用时回退 Qt 默认 800，见 XStyleHints.c 默认表）。 */
static int xwidget_gesturePressAndHoldInterval(void)
{
#if XSTYLEHINTS_ON && XGUIAPPLICATION_ON
    XStyleHints* hints = XGuiApplication_styleHints();
    if (hints) {
        int ms = XStyleHints_mousePressAndHoldInterval(hints);
        if (ms > 0) return ms;
    }
#else
    (void)0;
#endif /* XSTYLEHINTS_ON && XGUIAPPLICATION_ON */
    return 800;
}

/** @brief 查询拖动启动距离 px（对标 QApplication::startDragDistance；
 *         XApplication 不可用时回退 Qt 默认 10）。 */
static int xwidget_gestureStartDragDistance(void)
{
#if XAPPLICATION_ON && XGUIAPPLICATION_ON
    int dist = XApplication_startDragDistance(); /* 内部已带 10 回退。 */
    if (dist >= 0) return dist;
#else
    (void)0;
#endif /* XAPPLICATION_ON && XGUIAPPLICATION_ON */
    return 10;
}

/** @brief 手势时钟：触摸时间戳域优先（同一序列各事件同域可比，对标 Qt
 *         触摸事件 timestamp 一致性）；无同步触摸派发（时间戳 0）时回退
 *         单调毫秒墙钟（约束文档时间源规则，见 XDateTime.h）。 */
static int64_t xwidget_gestureNowMs(void)
{
#if XWINDOWSYSTEMINTERFACE_ON && XWINDOW_ON && XWINDOWEVENT_ON
    {
        uint32_t ts = XWindowSystemInterface_touchTimestamp();
        if (ts != 0) return (int64_t)ts;
    }
#endif
    return XDateTime_currentMSecsSinceEpoch();
}

/** @brief 撤长按定时器（宿主存活时经 XObject_killTimer 注销）。 */
static void xwidget_touchGestureKillTimer(void)
{
    if (g_touchGesture.m_longPressTimerId == XTIMER_INVALID_ID) return;
    if (g_touchGesture.m_longPressHost)
        XObject_killTimer(g_touchGesture.m_longPressHost,
                          g_touchGesture.m_longPressTimerId);
    g_touchGesture.m_longPressTimerId = XTIMER_INVALID_ID;
    g_touchGesture.m_longPressHost = NULL;
}

/** @brief 清全部单序列状态（不动跨序列 lastTapEnd 历史；定时器一并撤）。 */
static void xwidget_touchGestureReset(void)
{
    xwidget_touchGestureKillTimer();
    XMemset(&g_touchGesture, 0, sizeof(g_touchGesture));
    g_touchGesture.m_longPressTimerId = XTIMER_INVALID_ID;
    g_touchGesture.m_primaryId = 0;
}

/* ---- 长按定时器专用内部宿主（模块内部 XObject 派生类，静态存储） ---- */

/** @brief 内部定时器宿主虚表枚举（仅重载 TimerEvent 槽；容量随 XObject）。 */
XCLASS_DEFINE_BEGING(xwidget_touchTimerHost)
XCLASS_DEFINE_EXTEND_END(xwidget_touchTimerHost, XObject)

/**
 * @brief 触摸长按定时器专用内部宿主（模块内部类，XObject 直接派生）。
 * @details 独立复审 P2：十余个叶子类（XLineEdit/XTabBar/XMenu/
 *          XAbstractButton/XAbstractSlider/XComboBox/XTitleBar/XToolButton
 *          等）覆写 EXObject_TimerEvent 后或链回 XObject 默认（仅 accept），
 *          或干脆忽略（XTabBar）——以序列顶层控件作宿主时，到期事件按
 *          宿主最派生类虚表槽派发（XObject_timerEvent_base），被叶子槽
 *          吞掉，长按静默退化为 UPDATE/END 惰性兜底（XMenu 弹出窗等现实
 *          宿主全中）。宿主固定为本模块自持的专用类实例：其
 *          EXObject_TimerEvent 槽即 xwidget_touchTimerHost_timerEvent，
 *          到期事件必达；序列真实顶层另存 m_top（合成事件目标/析构自清
 *          判据）。宿主为模块级静态存储对象，零堆分配（内存 Soak 门禁
 *          不记账），惰性初始化一次（幂等守卫），创建后
 *          Set_Class_IsHeap 保持 false；无父对象、非 widget
 *          （m_is_widget=0）、无几何，不进任何控件枚举/命中路径。分发器经
 *          XObject_eventDispatcher 的应用级回退取得（XObject.c:438-446），
 *          无应用环境 startTimer 返回 XTIMER_INVALID_ID 静默不布防（惰性
 *          兜底覆盖，既有口径）。 */
typedef struct xwidget_touchTimerHost
{
    XObject m_base;      /**< 基类 XObject；必须是第一个成员。 */
} xwidget_touchTimerHost;

/** @brief 宿主唯一实例（静态存储；与 g_touchGesture 同一生命周期纪律）。 */
static xwidget_touchTimerHost g_touchTimerHostInstance;
/** @brief 宿主惰性初始化守卫（幂等；首次布防长按定时器时构造一次）。 */
static bool g_touchTimerHostReady = false;

/** @brief 宿主定时器事件槽：比对到期 timerId 与长按布防 id，命中则触发
 *         手势长按超时处理（xwidget_touchGestureTimerExpired），未命中
 *         忽略（宿主不承载其他定时器）。 */
static void xwidget_touchTimerHost_timerEvent(XObject* object,
                                              XTimerEvent* event)
{
    (void)object; /* 单例宿主，无需回读；手势状态自 g_touchGesture 取。 */
    if (!event) return;
    if (XTimerEvent_timerId(event) != XTIMER_INVALID_ID &&
        XTimerEvent_timerId(event) == g_touchGesture.m_longPressTimerId) {
        xwidget_touchGestureTimerExpired();
        XEvent_accept((XEvent*)event);
    }
}

/** @brief 宿主类虚函数表（继承 XObject 全部槽位 + 重载 TimerEvent）。 */
static XVtable* xwidget_touchTimerHost_class_init(void)
{
    XVTABLE_INIT_DEFAULT(xwidget_touchTimerHost)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXObject_TimerEvent,
                             xwidget_touchTimerHost_timerEvent);
    return XVTABLE_DEFAULT;
}

/** @brief 宿主实例初始化（对标 XTimer_init 惯用法：XObject_init 后改绑
 *         本类虚表；XObject_init→XClass_init 已置 IsHeap=false，静态存储
 *         零堆分配）。 */
static void xwidget_touchTimerHost_init(xwidget_touchTimerHost* host)
{
    if (!host) return;
    XObject_init(&host->m_base);
    XClassSetVtable(&host->m_base, xwidget_touchTimerHost);
    /* 静态存储宿主非堆对象：Set_Class_IsHeap 钉住 false（XObject_init→
     * XClass_init 已置，此处显式复述口径防回归）。 */
    Set_Class_IsHeap(&host->m_base, false);
}

/** @brief 取长按定时器宿主（惰性初始化一次；返回宿主基类指针供
 *         XObject_startTimer_ms/XObject_killTimer 同源使用；线程=首次
 *         调用处即手势所在 GUI 线程，XObject_init 就地绑定 threadData）。 */
static XObject* xwidget_touchTimerHostInstance(void)
{
    if (!g_touchTimerHostReady)
    {
        g_touchTimerHostReady = true;
        xwidget_touchTimerHost_init(&g_touchTimerHostInstance);
    }
    return &g_touchTimerHostInstance.m_base;
}

/** @brief 远偏移释放点：begin+(4096,4096)（XPoint 为 short，4096 偏移在
 *         常规控件坐标域合法）；钳位 short 上限防回绕落回按钮。 */
static XPoint xwidget_gestureFarPoint(int beginX, int beginY)
{
    XPoint p;
    int x = beginX + 4096;
    int y = beginY + 4096;
    if (x > 32767) x = 32767;
    if (y > 32767) y = 32767;
    p.x = (short)x;
    p.y = (short)y;
    return p;
}

/** @brief 长按触发动作：LongPress 手势先问控件（TouchDragEvent 虚槽
 *         接受=控件认领长按，自管语义——挂着的合成左键按住续持，由
 *         END/CANCEL 在收口位配对 RELEASE；长按重复类控件（屏幕键盘
 *         连删等）跨长按间隔不再断流，2026-10-25 长按退格中断根修）；
 *         无人认领时远偏移释放关闭挂着的左键序列（press 靶的
 *         pressed/hitButton 必假，防长按把按住中的按钮误判 click——对标
 *         长按取消点击语义）+ 合成右键按下（自动弹 CONTEXT_MENU，见
 *         XWidget_dispatchPointerEvent 尾部契约）+ 右键释放配对收口；
 *         longFired 后本序列 UPDATE 不再合成鼠标事件。 */
static void xwidget_touchGestureFireLongPress(XWidget* top)
{
    XPoint beginPos;
    XPoint farPos;
    if (!g_touchGesture.m_active || g_touchGesture.m_dragging ||
        g_touchGesture.m_longFired)
        return;
    g_touchGesture.m_longFired = true;
    xwidget_touchGestureKillTimer();
    beginPos.x = (short)g_touchGesture.m_beginX;
    beginPos.y = (short)g_touchGesture.m_beginY;
    /* a) LongPress 手势先问控件：接受=控件认领（右键序列免合成，挂
     *    着的左键 press 续持，END/Abort 收口位配对释放）。 */
    {
        XPoint beginGlobal = XWidget_mapToGlobal(top, &beginPos);
        if (xwidget_touchGestureNotify(top, XGestureEventType_TapAndHold,
                                       XGestureState_Finished,
                                       &beginPos, &beginGlobal, NULL))
            return;
    }
    farPos = xwidget_gestureFarPoint(g_touchGesture.m_beginX,
                                     g_touchGesture.m_beginY);
    if (g_touchGesture.m_synthPressSent) {
        /* b) 已合成左键 press：远偏移释放关闭左键序列（释放沿命中管线
         *    落在序列起点之外，不再构成按钮点击）。 */
        XWidget_synthesizeMouseFromTouch(top, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                                         XMouseButton_LeftButton,
                                         XMouseButton_NoButton, &farPos);
        g_touchGesture.m_synthPressSent = false;
    }
    /* c) 右键按下（自动弹 CONTEXT_MENU）+ 右键释放（普通点击对收口）。 */
    XWidget_synthesizeMouseFromTouch(top, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                                     XMouseButton_RightButton,
                                     XMouseButton_RightButton, &beginPos);
    XWidget_synthesizeMouseFromTouch(top, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                                     XMouseButton_RightButton,
                                     XMouseButton_NoButton, &beginPos);
}

/** @brief 长按定时器到期命中处理（自 XWidget 级定时器事件重载抽出的独立
 *         静态函数，宿主专属槽 xwidget_touchTimerHost_timerEvent 调用）：
 *         先经 KillTimer 真正注销分发器侧定时器、再清布防标记（宿主+id，
 *         令后续 KillTimer 幂等）——分发器注册的是周期型定时器
 *         （registerTimer 零初始化 XTimerData，singleShot=false），时间
 *         轮对非 singleShot 节点到期后无条件重挂，只清标记则本函数与
 *         KillTimer 的 INVALID_ID 早退守卫互相空转，后续 End/Reset/
 *         Abort/析构自清永远无法注销，每触发一次长按即永久泄漏
 *         TimerInfo+时间轮节点+Fd 表项，且此后每周期空唤醒、堆分配一个
 *         被宿主槽 id 比对守卫忽略的 TIMER 事件。槽运行于事件循环派发
 *         上下文、注销只作用于时间轮侧，重入安全；清标记后队列残余的
 *         重复 TIMER 事件因 id 已清被守卫忽略，不二次触发（另有
 *         m_longFired 双保险）。再以序列真实顶层 m_top 触发长按
 *         （FireLongPress 内复核未拖动、未 END/CANCEL、未触发）。 */
static void xwidget_touchGestureTimerExpired(void)
{
    xwidget_touchGestureKillTimer();
    /* 到期触发目标=序列真实顶层（非定时器宿主）。 */
    xwidget_touchGestureFireLongPress(g_touchGesture.m_top);
}

/** @brief 长按惰性兜底：触屏按住不动没有事件流，定时器驱动为主；下一个
 *         UPDATE/END 到达时若已超长按间隔且未拖动未触发，先行触发长按
 *         （纯注入式测试无需真等 800ms，亦覆盖定时器槽被子类覆写的场景）。 */
static void xwidget_touchGestureLazyLongPress(XWidget* top)
{
    int64_t now;
    if (!g_touchGesture.m_active || g_touchGesture.m_dragging ||
        g_touchGesture.m_longFired || g_touchGesture.m_beginMs <= 0)
        return;
    now = xwidget_gestureNowMs();
    if (now < g_touchGesture.m_beginMs) return; /* 跨时钟域/回绕防御。 */
    if (now - g_touchGesture.m_beginMs <
        (int64_t)xwidget_gesturePressAndHoldInterval())
        return;
    xwidget_touchGestureFireLongPress(top);
}

/** @brief 拖动滚动合成滚轮事件（角度换算 k=2：60px 手指位移=1 格=120
 *         角度）。非收口按「|角度|>=120 才发、发整格数、余数保留」节流；
 *         finalEnd 发 phase=ScrollEnd 收口事件（余数角度随事件下发，
 *         不足一格消费方按 0 步滚动自动吞掉，无害）。主导轴：横向角度
 *         绝对值更大只填 x，否则只填 y。移动端跟手口径（手指方向=
 *         内容移动方向，对标安卓）：accY 为屏幕系 dy（y 向下为正），
 *         手指下滑 accY>0 → angleDelta.y=+2*accY 为正 → 消费端
 *         value=当前值-steps*60 减小=滚向内容开头=内容随手下移；
 *         angleDelta.x 预取反——消费端横向 delta 取反（Qt
 *         scrollByDelta 口径），合成端再取反恰好抵消，手指右滑=
 *         内容右移；source=SynthesizedByQt、buttons/modifiers=0、
 *         position=主点 top-local、global=主点 global。 */
static void xwidget_touchGestureEmitWheel(XWidget* top, bool finalEnd,
                                          const XPoint* topLocal,
                                          const XPoint* globalPos)
{
    int angleX = -(g_touchGesture.m_accX * 2); /* 横向预取反（抵消费端取反=跟手）。 */
    int angleY = g_touchGesture.m_accY * 2;    /* 纵向不取反（下滑=正角度=滚向开头）。 */
    int axAbs = angleX >= 0 ? angleX : -angleX;
    int ayAbs = angleY >= 0 ? angleY : -angleY;
    int n;
    int phase;
    XPoint angle;
    XWheelEvent* wheel;
    if (!finalEnd && axAbs < 120 && ayAbs < 120)
        return;
    angle.x = 0;
    angle.y = 0;
    if (finalEnd) {
        /* 收口：携带全部余数角度并清累积（不足一格被消费方吞掉）。 */
        if (axAbs > ayAbs) angle.x = angleX; else angle.y = angleY;
        g_touchGesture.m_accX = 0;
        g_touchGesture.m_accY = 0;
    } else if (axAbs > ayAbs) {
        n = angleX / 120;                 /* C 整除向零截断=整格数。 */
        angle.x = n * 120;
        g_touchGesture.m_accX += n * 60;  /* 余数保留（px 域，consumed px=-n*60）。 */
    } else {
        n = angleY / 120;
        angle.y = n * 120;
        g_touchGesture.m_accY -= n * 60;  /* 余数保留（px 域，consumed px=+n*60）。 */
    }
    wheel = XWheelEvent_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                  XEVENT_TYPE_WHEEL, topLocal, globalPos,
                                  &angle, XMouseButton_NoButton,
                                  (XKeyboardModifiers)XKeyboardModifier_NoModifier);
    if (!wheel) return;
    phase = g_touchGesture.m_wheelSent ? XWheelEventPhase_ScrollUpdate
                                       : XWheelEventPhase_ScrollBegin;
    if (finalEnd) phase = XWheelEventPhase_ScrollEnd;
    XWheelEvent_setPhase(wheel, phase);
    XWheelEvent_setSource(wheel, XWheelEventSource_SynthesizedByQt);
    g_touchGesture.m_wheelSent = true;
    (void)XWidget_dispatchPointerEvent(top, (XEvent*)wheel);
    XClassDelete((XEvent*)wheel);
}

/** @brief BEGIN 布防：记录序列基准（主点/位置/时刻）；双击窗口内且起点
 *         邻近上次 tap 收口 → 布防双击（本序列 BEGIN 不合成左键 press，
 *         tap 收口改发 DBL_CLICK+RELEASE）；否则按既有仿真合成左键 press；
 *         并布防长按定时器（宿主=模块内部专用静态宿主对象，见
 *         xwidget_touchTimerHost 注释）。上一序列未收口（平台漏
 *         END/CANCEL 或第二指 BEGIN 打断）时先按 CANCEL 语义兜底收口。 */
static void xwidget_touchGestureBegin(XWidget* top, const XTouchEvent* te,
                                      const XPoint* topLocal,
                                      bool primaryAccepted)
{
    int64_t now;
    int dblMs;
    int dist;
    int dx;
    int dy;
    if (g_touchGesture.m_active)
        xwidget_touchGestureAbort(top);
    if (primaryAccepted) {
        /* 触摸被控件接受：序列归接受控件所有（同一 BEGIN 只走 touch 或
         * 合成一条路，对标 AA_SynthesizeMouseForUnhandledTouchEvents 的
         * 未处理序列语义），状态机整体不跟进——既不合成 press/滚轮，
         * 也不布防长按。 */
        return;
    }
    now = xwidget_gestureNowMs();
    dblMs = xwidget_gestureDoubleClickInterval();
    dist = xwidget_gestureStartDragDistance();
    g_touchGesture.m_active = true;
    g_touchGesture.m_primaryId = xwidget_touchPrimaryId(te);
    g_touchGesture.m_beginX = topLocal->x;
    g_touchGesture.m_beginY = topLocal->y;
    g_touchGesture.m_lastX = topLocal->x;
    g_touchGesture.m_lastY = topLocal->y;
    g_touchGesture.m_beginMs = now;
    g_touchGesture.m_accX = 0;
    g_touchGesture.m_accY = 0;
    g_touchGesture.m_wheelSent = false;
    g_touchGesture.m_dragging = false;
    g_touchGesture.m_leftDrag = false;
    g_touchGesture.m_scrollDrag = false;
    g_touchGesture.m_longFired = false;
    g_touchGesture.m_synthPressSent = false;
    /* 双击布防：上次 tap 收口后 dblMs 内、起点与收口点邻域（manhattan
     * 距离<=startDragDistance，对标 QStyleHints 双击窗口+拖动阈值语义）。 */
    dx = topLocal->x - g_touchLastTapEndX;
    dy = topLocal->y - g_touchLastTapEndY;
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;
    g_touchGesture.m_armedDouble =
        (g_touchLastTapEndMs > 0 && now >= g_touchLastTapEndMs &&
         now - g_touchLastTapEndMs >= XWIDGET_TOUCH_DBL_ARM_MIN_GAP_MS &&
         now - g_touchLastTapEndMs <= (int64_t)dblMs && (dx + dy) <= dist);
    if (!g_touchGesture.m_armedDouble) {
        /* tap 首段：合成左键 press（对标 Qt
         * AA_SynthesizeMouseForUnhandledTouchEvents；button 与 buttons
         * 一致携带 LeftButton）。双击布防序列不合成 press。 */
        g_touchGesture.m_synthPressSent = true;
        XWidget_synthesizeMouseFromTouch(top,
            XEVENT_TYPE_MOUSE_BUTTON_PRESS, XMouseButton_LeftButton,
            XMouseButton_LeftButton, topLocal);
    }
    /* 长按定时器：触屏按住不动没有事件流，必须定时器驱动（另有
     * UPDATE/END 的惰性兜底覆盖无事件环的注入式路径）。宿主=模块内部
     * 专用定时器宿主对象（叶子类 timerEvent 覆写会吞掉顶层到期事件，见
     * xwidget_touchTimerHost 注释）；序列真实顶层记入 m_top。 */
    g_touchGesture.m_top = top;
    g_touchGesture.m_longPressHost = xwidget_touchTimerHostInstance();
    g_touchGesture.m_longPressTimerId = XObject_startTimer(
        g_touchGesture.m_longPressHost,
        (uint64_t)xwidget_gesturePressAndHoldInterval(),
        XTimerType_CoarseTimer);
}

/** @brief UPDATE 推进：惰性长按兜底先行；超拖动阈值转拖（撤长按表；
 *         DragBegin 手势先问控件——接受=左键按住拖动仿真（press 续持、
 *         MOVE 随行，标题栏移窗/悬浮窗/紧凑键盘拖移由既有鼠标逻辑驱动），
 *         无人接受=滚轮滚动（远偏移释放关闭左键序列，累积位移合成滚轮）；
 *         未转拖时维持既有 touch→mouse 仿真（MOUSE_MOVE 随 UPDATE）。 */
static void xwidget_touchGestureUpdate(XWidget* top, const XTouchEvent* te,
                                       const XPoint* topLocal,
                                       const XPoint* globalPos)
{
    int dx;
    int dy;
    (void)te; /* 主点位置经 topLocal 快照承载，te 仅入参对称保留。 */
    if (!g_touchGesture.m_active)
        return;
    xwidget_touchGestureLazyLongPress(top);
    if (g_touchGesture.m_longFired)
        return; /* 长按后本序列不再合成任何鼠标事件。 */
    if (!g_touchGesture.m_dragging) {
        dx = topLocal->x - g_touchGesture.m_beginX;
        dy = topLocal->y - g_touchGesture.m_beginY;
        if (dx < 0) dx = -dx;
        if (dy < 0) dy = -dy;
        if ((dx + dy) <= xwidget_gestureStartDragDistance()) {
            /* 未超阈值：维持按住态，MOUSE_MOVE 随行（button=NoButton、
             * buttons 保持按压，与旧仿真块逐位一致）。 */
            if (g_touchGesture.m_synthPressSent)
                XWidget_synthesizeMouseFromTouch(top, XEVENT_TYPE_MOUSE_MOVE,
                                                 XMouseButton_NoButton,
                                                 XMouseButton_LeftButton,
                                                 topLocal);
            return;
        }
        /* 转拖：撤长按表。两代守卫并集（2026-10-05 合并裁定）：按下链
         * 上已有鼠标抓取者（窗口装饰拖动/滑杆等拖拽语义控件已
         * grabMouse）=「拖」不是「滚」，保持 touch→mouse 仿真（UPDATE
         * 随行、END 同位收口）——远偏移 RELEASE 会在拖动中途触发装饰
         * 松手清扫，把面板\本窗（含父窗区域）整片洗成桌面底色（真机
         * 拖动对话框全屏白屏实证 2026-10-04）；无抓取者先问 DragBegin
         * 手势（判定基准=序列起点），按接受控件在事件上标记的拖动模式
         * 分流：Track=滚动拖动（挂着的左键 press 以远偏移释放关闭，防
         * 按钮卡按压态；下方 scrollDrag 分支自本帧起派发 DragUpdate
         * 原始位移流）；SimulateMouse（默认，历史语义）=左键按住拖动
         * 仿真（挂着的 press 续持，MOVE 随行至收口）；无人接受=滚轮
         * 滚动（挂着的左键 press 以远偏移释放关闭，防止后续滚轮序列
         * 仍处于左键按压态），累积器自序列起点重新计。 */
        g_touchGesture.m_dragging = true;
        xwidget_touchGestureKillTimer();
        if (g_touchGesture.m_synthPressSent) {
            if (XWidget_mouseGrabber() != NULL) {
                /* 抓取者在位：本序列归抓取者（保持仿真，见上注）。 */
            } else {
                XPoint beginPos;
                int dragMode = XGestureDragMode_SimulateMouse;
                bool dragAccepted;
                beginPos.x = (short)g_touchGesture.m_beginX;
                beginPos.y = (short)g_touchGesture.m_beginY;
                dragAccepted = xwidget_touchGestureNotify(
                    top, XGestureEventType_Pan, XGestureState_Started,
                    &beginPos, globalPos, &dragMode);
                if (dragAccepted &&
                    dragMode == XGestureDragMode_Track) {
                    /* 滚动拖动：远偏移释放关闭挂着的合成 press（按钮
                     * 按下态就地解除），此后本序列走 scrollDrag 位移流。 */
                    XPoint farPos = xwidget_gestureFarPoint(
                        g_touchGesture.m_beginX, g_touchGesture.m_beginY);
                    XWidget_synthesizeMouseFromTouch(top,
                        XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                        XMouseButton_LeftButton, XMouseButton_NoButton,
                        &farPos);
                    g_touchGesture.m_synthPressSent = false;
                    g_touchGesture.m_scrollDrag = true;
                } else if (dragAccepted) {
                    g_touchGesture.m_leftDrag = true;
                } else {
                    XPoint farPos = xwidget_gestureFarPoint(
                        g_touchGesture.m_beginX, g_touchGesture.m_beginY);
                    XWidget_synthesizeMouseFromTouch(top,
                        XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                        XMouseButton_LeftButton, XMouseButton_NoButton,
                        &farPos);
                    g_touchGesture.m_synthPressSent = false;
                }
            }
        }
        if (!g_touchGesture.m_leftDrag) {
            g_touchGesture.m_accX = 0;
            g_touchGesture.m_accY = 0;
        }
    }
    if (g_touchGesture.m_leftDrag) {
        /* 左键按住拖动仿真：MOUSE_MOVE 随行（button=NoButton、buttons=
         * LeftButton），等效真实鼠标左键拖拽——拖动面控件（标题栏/悬浮
         * 窗/紧凑键盘）的既有鼠标拖动逻辑直接驱动。last 基准随行同步：
         * CANCEL 异常收口按最近位置释放（按增量移窗的消费方不得拿到
         * 回跳位移）。 */
        g_touchGesture.m_lastX = topLocal->x;
        g_touchGesture.m_lastY = topLocal->y;
        if (g_touchGesture.m_synthPressSent)
            XWidget_synthesizeMouseFromTouch(top, XEVENT_TYPE_MOUSE_MOVE,
                                             XMouseButton_NoButton,
                                             XMouseButton_LeftButton,
                                             topLocal);
        return;
    }
    if (g_touchGesture.m_synthPressSent && g_touchGesture.m_dragging) {
        /* 抓取拖拽模式：MOVE 随真实位置行走（窗口跟手，对标旧版触摸
         * 仿真语义），并保持主点位置基准连续。 */
        XWidget_synthesizeMouseFromTouch(top, XEVENT_TYPE_MOUSE_MOVE,
                                         XMouseButton_NoButton,
                                         XMouseButton_LeftButton,
                                         topLocal);
        g_touchGesture.m_lastX = topLocal->x;
        g_touchGesture.m_lastY = topLocal->y;
        return;
    }
    if (g_touchGesture.m_scrollDrag) {
        /* 滚动拖动：派发 DragUpdate 原始位移流（位置=当前主点；消费方
         * 按帧间差分自滚，跟手无量化；最后一帧主点基准随行，供异常
         * 收口 DragCancel 取最近位置）。 */
        (void)xwidget_touchGestureNotify(top, XGestureEventType_Pan,
                                         XGestureState_Updated,
                                         topLocal, globalPos, NULL);
        g_touchGesture.m_lastX = topLocal->x;
        g_touchGesture.m_lastY = topLocal->y;
        return;
    }
    /* 累积本帧位移（增量基准=上次主点位置）并发整格滚轮。 */
    g_touchGesture.m_accX += topLocal->x - g_touchGesture.m_lastX;
    g_touchGesture.m_accY += topLocal->y - g_touchGesture.m_lastY;
    g_touchGesture.m_lastX = topLocal->x;
    g_touchGesture.m_lastY = topLocal->y;
    xwidget_touchGestureEmitWheel(top, false, topLocal, globalPos);
}

/** @brief END 收口：左键拖动仿真→当前位置 RELEASE 收口（不记 tap、不
 *         补滚轮）；滚轮拖动→补 phase=ScrollEnd 滚轮；双击布防且 tap 收
 *         口→DoubleTap 手势先问控件（接受=控件接管，免合成），否则合成
 *         DBL_CLICK+RELEASE（代替 press+release）；普通合成序列→
 *         RELEASE（同点）+ Tap 收口通知（仅告知，配对 release 已合成）；
 *         长按被控件认领→挂着的左键 press 按当前位置 RELEASE 收口（不
 *         构成 tap）；长按未认领→不再合成任何鼠标事件。
 *         tap 收口记录跨序列 lastTapEnd（双击窗口基准）；末尾清全部
 *         单序列状态。 */
/** @brief 收口前补派末段 MOUSE_MOVE（[末段保派 2026-10-29]）。
 *  @details 输入泵帧界折叠期间（fbdev 触摸泵把帧界内纯 UPDATE 帧折为
 *           单帧末态，重排频率钳到帧界），末段位移的 MOUSE_MOVE 可能
 *           整段未派发——收口位与上次合成 MOVE 基准有差时，先按收口位
 *           补一次 MOUSE_MOVE 再 RELEASE（Qt 压缩保末帧口径：压缩只丢
 *           中间帧，release 前位置必达）。拖拽语义控件不必再用 release
 *           自带坐标自行补偿（demo 分割条尾帧补偿段同拍退役）。同位
 *           零动作；长按认领序列不适用（该序列 END 前不再合成事件）。 */
static void xwidget_touchGestureDeliverPendingMove(XWidget* top,
                                                   const XPoint* topLocal)
{
    if (!top || !topLocal) return;
    if (!g_touchGesture.m_synthPressSent) return;
    if (topLocal->x == g_touchGesture.m_lastX &&
        topLocal->y == g_touchGesture.m_lastY) return;
    XWidget_synthesizeMouseFromTouch(top, XEVENT_TYPE_MOUSE_MOVE,
                                     XMouseButton_NoButton,
                                     XMouseButton_LeftButton, topLocal);
    g_touchGesture.m_lastX = topLocal->x;
    g_touchGesture.m_lastY = topLocal->y;
}

static void xwidget_touchGestureEnd(XWidget* top, const XTouchEvent* te,
                                    const XPoint* topLocal)
{
    XPoint globalPos = te->m_globalPosition;
    bool tapDone = false;
    if (!g_touchGesture.m_active)
        return;
    xwidget_touchGestureLazyLongPress(top); /* 惰性兜底先行。 */
    if (g_touchGesture.m_scrollDrag) {
        /* 滚动拖动收口：DragEnd 原始位移流（位置=当前主点；挂着的合成
         * press 已在转拖位关闭，无鼠标收口事务），随后清序列状态。 */
        (void)xwidget_touchGestureNotify(top, XGestureEventType_Pan,
                                         XGestureState_Finished,
                                         topLocal, &globalPos, NULL);
        xwidget_touchGestureReset();
        return;
    }
    if (g_touchGesture.m_leftDrag) {
        /* 左键按住拖动仿真收口：当前位置 RELEASE（拖动面控件按位移
         * 落定终点；同真实鼠标拖拽语义，不构成 tap）。 */
        if (g_touchGesture.m_synthPressSent) {
            xwidget_touchGestureDeliverPendingMove(top, topLocal);
            XWidget_synthesizeMouseFromTouch(top,
                XEVENT_TYPE_MOUSE_BUTTON_RELEASE, XMouseButton_LeftButton,
                XMouseButton_NoButton, topLocal);
            g_touchGesture.m_synthPressSent = false;
        }
    } else if (g_touchGesture.m_dragging) {
        /* 抓取拖拽模式收口（转拖时抓取者在位=序列归抓取者、挂着的合成
           左键 press 保留）：END 按当前位置配对 RELEASE（兑现转拖分支
           「END 同位收口」契约——抓取者 mouseReleaseEvent 就地解除抓
           取/落定拖拽态；缺此步抓取滞留，下一次 tap 的合成 press 被
           抓取改道仍投旧抓取者，触摸拖选后的键盘点按全部落空——
           2026-10-25 症状③触摸拖选→退格链路的框架缺口）。
           滚轮模式（press 已远偏移关闭）synthPressSent 已 false，
           不受影响。 */
        if (g_touchGesture.m_synthPressSent) {
            xwidget_touchGestureDeliverPendingMove(top, topLocal);
            XWidget_synthesizeMouseFromTouch(top,
                XEVENT_TYPE_MOUSE_BUTTON_RELEASE, XMouseButton_LeftButton,
                XMouseButton_NoButton, topLocal);
            g_touchGesture.m_synthPressSent = false;
        }
        xwidget_touchGestureEmitWheel(top, true, topLocal, &globalPos);
    } else if (!g_touchGesture.m_longFired) {
        if (g_touchGesture.m_armedDouble) {
            /* 双击：DoubleTap 手势先问控件（接受=控件接管，DBL_CLICK
             * 序列免合成）；否则 DBL_CLICK（button 与 buttons 携带
             * LeftButton）+ 配对 RELEASE，代替普通 tap 的 press+release。 */
            if (!xwidget_touchGestureNotify(top, XGestureEventType_DoubleTap,
                                            XGestureState_Finished,
                                            topLocal, &globalPos, NULL)) {
                XWidget_synthesizeMouseFromTouch(top,
                    XEVENT_TYPE_MOUSE_BUTTON_DBL_CLICK,
                    XMouseButton_LeftButton,
                    XMouseButton_LeftButton, topLocal);
                XWidget_synthesizeMouseFromTouch(top,
                    XEVENT_TYPE_MOUSE_BUTTON_RELEASE, XMouseButton_LeftButton,
                    XMouseButton_NoButton, topLocal);
            }
        } else if (g_touchGesture.m_synthPressSent) {
            /* 单击：release@END 同点（与旧仿真块逐位一致）。 */
            XWidget_synthesizeMouseFromTouch(top,
                XEVENT_TYPE_MOUSE_BUTTON_RELEASE, XMouseButton_LeftButton,
                XMouseButton_NoButton, topLocal);
            /* Tap 收口通知（仅告知；控件自定是否消费 touch 语义）。 */
            (void)xwidget_touchGestureNotify(top, XGestureEventType_Tap,
                                             XGestureState_Finished,
                                             topLocal, &globalPos, NULL);
        }
        tapDone = (g_touchGesture.m_synthPressSent ||
                   g_touchGesture.m_armedDouble);
    } else if (g_touchGesture.m_synthPressSent) {
        /* 长按被控件认领（FireLongPress 免远偏移释放）：挂着的左键
         * press 由 END 在当前位置配对 RELEASE 收口——按住重复类控件
         * （屏幕键盘连删）在收口位解除按压态/抓取/节拍；不构成 tap
         * （认领者自管长按语义，tap 收口记录不更新）。 */
        XWidget_synthesizeMouseFromTouch(top,
            XEVENT_TYPE_MOUSE_BUTTON_RELEASE, XMouseButton_LeftButton,
            XMouseButton_NoButton, topLocal);
        g_touchGesture.m_synthPressSent = false;
    }
    if (tapDone) {
        /* tap 收口记录：下一序列 BEGIN 的双击窗口/邻域判定基准。 */
        g_touchLastTapEndMs = xwidget_gestureNowMs();
        g_touchLastTapEndX = topLocal->x;
        g_touchLastTapEndY = topLocal->y;
    }
    xwidget_touchGestureReset();
}

/** @brief 序列异常收口（CANCEL / 新 BEGIN 打断 / 顶层析构）：撤长按表；
 *         挂着的左键 press 收口关闭——左键拖动仿真按最近主点位置释放
 *         （拖动面控件的拖拽状态就地落定，远偏移释放会被按增量移窗的
 *         消费方当终帧位移把窗口甩飞），普通序列沿用远偏移释放（防
 *         半路落点误构成点击）；拖动/长按路径已自行关断则不重复；清
 *         全部单序列状态。跨序列 lastTapEnd 历史保留——CANCEL 不构成
 *         tap，亦不抹既有记录。 */
static void xwidget_touchGestureAbort(XWidget* top)
{
    if (!g_touchGesture.m_active)
        return;
    xwidget_touchGestureKillTimer();
    if (g_touchGesture.m_scrollDrag) {
        /* 滚动拖动异常收口（CANCEL/新 BEGIN 打断）：DragCancel 原始位
         * 移流（位置=最近主点；派发对象=序列真实顶层——本函数 top 形参
         * 在新 BEGIN 打断路径传入的是新序列顶层，误用会把收口发错树；
         * 挂着的合成 press 已在转拖位关闭，无鼠标收口事务）。 */
        XWidget* scrollTop = g_touchGesture.m_top ? g_touchGesture.m_top
                                                  : top;
        XPoint lastPos;
        lastPos.x = (short)g_touchGesture.m_lastX;
        lastPos.y = (short)g_touchGesture.m_lastY;
        (void)xwidget_touchGestureNotify(scrollTop,
                                         XGestureEventType_Pan,
                                         XGestureState_Canceled,
                                         &lastPos, NULL, NULL);
        xwidget_touchGestureReset();
        return;
    }
    if (g_touchGesture.m_synthPressSent && !g_touchGesture.m_longFired &&
        !g_touchGesture.m_dragging) {
        XPoint farPos = xwidget_gestureFarPoint(g_touchGesture.m_beginX,
                                                g_touchGesture.m_beginY);
        XWidget_synthesizeMouseFromTouch(top, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                                         XMouseButton_LeftButton,
                                         XMouseButton_NoButton, &farPos);
    } else if (g_touchGesture.m_longFired && g_touchGesture.m_synthPressSent) {
        /* 长按被控件认领（FireLongPress 免远偏移释放）：挂着的左键
         * press 按最近主点位置收口（同左键拖动收口域，防半路落点误
         * 构成点击；按住重复类控件就地解除按压态/抓取/节拍）。 */
        XPoint lastPos;
        lastPos.x = (short)g_touchGesture.m_lastX;
        lastPos.y = (short)g_touchGesture.m_lastY;
        XWidget_synthesizeMouseFromTouch(top, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                                         XMouseButton_LeftButton,
                                         XMouseButton_NoButton, &lastPos);
        g_touchGesture.m_synthPressSent = false;
    } else if (g_touchGesture.m_dragging && g_touchGesture.m_synthPressSent) {
        /* 抓取拖拽模式异常收口（新 BEGIN/CANCEL 打断）：挂着的合成左键
         * press 按最近主点位置配对 RELEASE（同 END 收口契约；last 基准
         * 在抓取拖拽 MOVE 随行中同步，防半路落点误构成点击）。 */
        XPoint lastPos;
        lastPos.x = (short)g_touchGesture.m_lastX;
        lastPos.y = (short)g_touchGesture.m_lastY;
        XWidget_synthesizeMouseFromTouch(top, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                                         XMouseButton_LeftButton,
                                         XMouseButton_NoButton, &lastPos);
        g_touchGesture.m_synthPressSent = false;
    } else if (g_touchGesture.m_leftDrag && g_touchGesture.m_synthPressSent) {
        XPoint lastPos;
        lastPos.x = (short)g_touchGesture.m_lastX;
        lastPos.y = (short)g_touchGesture.m_lastY;
        XWidget_synthesizeMouseFromTouch(top, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                                         XMouseButton_LeftButton,
                                         XMouseButton_NoButton, &lastPos);
        g_touchGesture.m_synthPressSent = false;
    }
    xwidget_touchGestureReset();
}

/** @brief 手势状态机分派入口（主点驱动；多点时非主点只做触摸派发不进
 *         手势——UPDATE/END 按主点 id 过滤，交错多点序列的他人帧不动
 *         状态机）。 */
static void xwidget_touchGestureStep(XWidget* top, const XTouchEvent* te,
                                     XEventType type, const XPoint* topLocal,
                                     const XPoint* globalPos,
                                     bool primaryAccepted)
{
    switch (type) {
    case XEVENT_TYPE_TOUCH_BEGIN:
        xwidget_touchGestureBegin(top, te, topLocal, primaryAccepted);
        break;
    case XEVENT_TYPE_TOUCH_UPDATE:
        if (!g_touchGesture.m_active ||
            xwidget_touchPrimaryId(te) != g_touchGesture.m_primaryId)
            break;
        xwidget_touchGestureUpdate(top, te, topLocal, globalPos);
        break;
    case XEVENT_TYPE_TOUCH_END:
        if (!g_touchGesture.m_active ||
            xwidget_touchPrimaryId(te) != g_touchGesture.m_primaryId)
            break;
        /* 真帧聚合守卫：主点未随本帧 RELEASED（他人点先行收尾的负载）
           不收口手势，序列继续等主点自身的 END 帧。旧单点负载（无列表）
           不设此门，行为等价旧单指针模型。 */
        if (te->m_pointCount > 0 &&
            te->m_points[0].m_state != XTOUCHPOINT_STATE_RELEASED)
            break;
        xwidget_touchGestureEnd(top, te, topLocal);
        break;
    default:
        /* CANCEL 收口在 XWidget_dispatchTouchEvent 的 CANCEL 尾部无条件
           执行（不设门）：本帧主点 id 可能已被他人抓取（真帧聚合），带门
           跳过会让合成路径序列连带着长按定时器残留到下一序列。 */
        break;
    }
}

/** @brief 触摸事件命中派发：per-id 触点隐式抓取 + 按靶分组派发 +
 *         主点手势状态机（对标 QWidgetWindow::handleTouchEvent /
 *         QApplicationPrivate::translateRawTouchEvent，Qt 6.8
 *         qapplication.cpp:3791-3842 per-point 契约）。
 * @details Qt 语义：BEGIN（Pressed）逐点 childAt 命中；被接受的触点按 id
 *          记入隐式抓取表（activateImplicitTouchGrab 记于触点）；非
 *          Pressed 逐点取各自 target，抓取期查无该 id 的点丢弃
 *          （:3824-3826 if(!target) continue）；连续同靶点合并为一次
 *          投递（:3840-3842 按靶分组）。真帧聚合负载按触点状态过滤：
 *          BEGIN 只派发 PRESSED、UPDATE 只派发 UPDATED、END 只派发
 *          RELEASED（STATIONARY 随行点不重复投递；旧单点负载不过滤）。
 *          跨顶层按各点各自 grab 的 topLevel 换算转投。END 按事件携带
 *          id 逐 id 摘表，CANCEL 全清。
 *          TouchBegin 未被任何控件接受的序列进入主点手势状态机（对标
 *          AA_SynthesizeMouseForUnhandledTouchEvents，默认开启）：单击
 *          合成 MOUSE_BUTTON_PRESS@BEGIN/RELEASE@END、UPDATE 随行
 *          MOUSE_MOVE、拖动转合成滚轮（ScrollBegin/Update/End）、双击
 *          合成 DBL_CLICK+RELEASE、长按（定时器+惰性兜底）合成右键
 *          press/release（未被接受时框架自动弹 CONTEXT_MENU），复用鼠标
 *          命中/派发管线；同一 BEGIN 只走 touch 或合成一条路。多点模型
 *          下仿真门控仅由主点 id 驱动（主点被抓取即整批不合成；非主点
 *          不单独合成、不进手势）。无触点列表的旧单点负载以主点字段
 *          合成单点、id 取主点哨兵，行为等价旧单指针模型。 */
static bool XWidget_dispatchTouchEvent(XWidget* top, XEvent* event)
{
    XTouchEvent* te = (XTouchEvent*)event;
    XEventType type;
    XPoint topLocal;
    XPoint topGlobal;
    int32_t primaryId;
    bool anyAccepted = false;
    bool primaryAccepted = false;
    XTouchPoint group[XWIDGET_TOUCH_GRAB_CAPACITY];
    XTouchPoint pt;
    XWidget* groupTarget = NULL;
    bool groupDirect = false;
    bool groupHasPrimary = false;
    int groupCount = 0;
    int total;
    int i;
    if (!top || !event) return false;
    if (XWidget_attrTest(&top->m_attributes, XWidgetAttribute_TransparentForMouseEvents))
        return false;
    type = XEvent_type(event);
    /* 顶层局部坐标快照：后续命中派发会把事件位置改写为接收者局部坐标，
       仿真鼠标必须以同一触摸主点坐标进入鼠标管线。 */
    topLocal = XWidget_eventPosition(event);
    /* 主点全局坐标快照：合成滚轮事件的 global 负载（与 topLocal 同点）。 */
    topGlobal = te->m_globalPosition;
    /* 逐点路由（对标 translateRawTouchEvent 逐点循环）：BEGIN 逐点
       childAt 命中；非 BEGIN 逐点取各自抓取靶，抓取期查无该 id 丢点。
       抓取表为空（非抓取期）时保持既有主点命中形态——touch→mouse
       仿真序列从不抓取，语义与旧单指针模型逐位一致。 */
    total = te->m_pointCount > 0 ? te->m_pointCount : 1;
    primaryId = xwidget_touchPrimaryId(te);
    for (i = 0; i < total; ++i) {
        XWidget* target;
        bool direct;
        if (te->m_pointCount > 0) {
            pt = te->m_points[i];
            /* 多点状态过滤（修真帧聚合双投）：BEGIN 只派发 PRESSED 点、
               UPDATE 只派发 UPDATED 点、END 只派发 RELEASED 点——真帧
               负载会把未变化触点以 STATIONARY 随行（第二指落下帧尤其
               如此），不过滤则旧触点被二次投递 TouchBegin/重复 UPDATE
               （对标 Qt6 QEventPoint::State 按状态拆分派发语义）。旧单点
               负载（下方 else 分支合成）不过滤，与旧单指针模型逐位一致。 */
            if ((type == XEVENT_TYPE_TOUCH_BEGIN &&
                 pt.m_state != XTOUCHPOINT_STATE_PRESSED) ||
                (type == XEVENT_TYPE_TOUCH_UPDATE &&
                 pt.m_state != XTOUCHPOINT_STATE_UPDATED) ||
                (type == XEVENT_TYPE_TOUCH_END &&
                 pt.m_state != XTOUCHPOINT_STATE_RELEASED))
                continue;
        } else {
            /* 旧单点负载（无触点列表）：主点字段合成单触点，id 取主点
               哨兵。 */
            pt.m_id = primaryId;
            pt.m_state = (type == XEVENT_TYPE_TOUCH_BEGIN)
                             ? XTOUCHPOINT_STATE_PRESSED
                             : ((type == XEVENT_TYPE_TOUCH_END)
                                    ? XTOUCHPOINT_STATE_RELEASED
                                    : XTOUCHPOINT_STATE_UPDATED);
            pt.m_position = te->m_position;
            pt.m_globalPosition = te->m_globalPosition;
            pt.m_pressure = 1.0f;
        }
        if (type == XEVENT_TYPE_TOUCH_BEGIN || g_touchGrabCount == 0) {
            /* Pressed 点（及非抓取期）：逐点 childAt 命中，含顶层遮罩
               回退（与 dispatchInputAt 同口径）。 */
            target = XWidget_childAt(top, &pt.m_position);
            if (!target) {
                const XRegion* topMask = &top->m_mask;
                if (topMask->count > 0 &&
                    !XRegion_contains(topMask, pt.m_position.x, pt.m_position.y))
                    target = NULL; /* 遮罩外：该点不派发。 */
                else
                    target = top;
            }
            direct = false;
        } else {
            /* 非 Pressed：逐点取各自抓取靶；抓取期查无该 id 的点丢弃
               （对标 qapplication.cpp:3824-3826 if(!target) continue）。 */
            target = xwidget_touchGrabFind(pt.m_id);
            if (!target) continue;
            direct = true;
        }
        if (groupCount > 0 &&
            (target != groupTarget || direct != groupDirect ||
             groupCount >= XWIDGET_TOUCH_GRAB_CAPACITY)) {
            /* 靶/路径切换或组满：先派发已积组。 */
            if (XWidget_dispatchTouchGroup(top, event, type, group, groupCount,
                                           groupTarget, groupDirect)) {
                anyAccepted = true;
                if (groupHasPrimary) primaryAccepted = true;
            }
            groupCount = 0;
            groupHasPrimary = false;
        }
        if (!target) continue; /* 遮罩外点：不派发、不分组。 */
        if (groupCount == 0) {
            groupTarget = target;
            groupDirect = direct;
        }
        group[groupCount++] = pt;
        if (i == 0) groupHasPrimary = true;
    }
    if (groupCount > 0) {
        if (XWidget_dispatchTouchGroup(top, event, type, group, groupCount,
                                       groupTarget, groupDirect)) {
            anyAccepted = true;
            if (groupHasPrimary) primaryAccepted = true;
        }
    }
    /* 主点手势状态机（接管旧无条件 touch→mouse 仿真块）：单击=左键
       press@BEGIN/release@END（tap 子情况与旧实现逐位一致）、双击=
       DBL_CLICK+RELEASE、长按=右键（自动弹 CONTEXT_MENU）、拖动=合成
       滚轮（ScrollBegin/Update/End）。仅主点 id 驱动——主点已被触点
       隐式抓取时整批不进状态机；BEGIN 未被接受（主点无抓取且命中组未
       被接受）时进入合成路径（对标 Qt per-point 状态机的单点收敛；
       回归锁「touch→mouse 仿真 itemClicked」实证 TouchBegin 被接受才
       抓取、不合成）。 */
    if (g_touchMouseSynthEnabled && !xwidget_touchGrabFind(primaryId))
        xwidget_touchGestureStep(top, te, type, &topLocal, &topGlobal,
                                 primaryAccepted);
    /* Qt 语义：序列结束（END）按事件携带 id 逐 id 摘表；CANCEL 全清
       （手势单序列状态已由上方状态机收口复位）。 */
    if (type == XEVENT_TYPE_TOUCH_END) {
        if (te->m_pointCount > 0) {
            int k;
            for (k = 0; k < te->m_pointCount; ++k)
                xwidget_touchGrabRemoveId(te->m_points[k].m_id);
        } else {
            xwidget_touchGrabRemoveId(primaryId);
        }
    } else if (type == XEVENT_TYPE_TOUCH_CANCEL) {
        /* CANCEL 全清：手势单序列收口不设门（无条件）——合成路径序列的
           长按定时器/挂起 press 必须随序列异常终止回收，即便本帧主点 id
           已被他人抓取导致上方状态机带门跳过。 */
        xwidget_touchGestureAbort(top);
        xwidget_touchGrabClear();
    }
    return anyAccepted;
}

/** @brief 数位板事件命中派发：与鼠标一致的按压命中路径（对标 QWidgetWindow::
 *         handleTabletEvent——数位板事件按鼠标同型 childAt 命中 + 父链传播，
 *         只是负载多压力/指针类型；不参与触摸抓取）。 */
static bool XWidget_dispatchTabletEvent(XWidget* top, XEvent* event)
{
    if (!top || !event) return false;
    if (XWidget_attrTest(&top->m_attributes, XWidgetAttribute_TransparentForMouseEvents))
        return false;
    (void)XWidget_dispatchInputAt(top, event);
    return XEvent_isAccepted(event);
}

/* ==================== DPR 逻辑↔设备矩形映射（Qt qbackingstore.cpp 对齐） ====================
 * 后备图像在 DPR 模式下是物理尺寸（逻辑×dpr，XBackingStore_paintImage 挂
 * devicePixelRatio 元数据）；凡**直写后备像素**的入口（XImage_fillRect、
 * 表面裁剪 XPainter_setSurfaceClipRect、PARTIAL tile 的 paintTree 域换算）
 * 消费的逻辑矩形在此换域。矩形用**边坐标取整**（四边各自 round 后求尺寸，
 * XBackingStore.c xbs_mapRectToDevice 同款约定）：相邻矩形映射后仍无缝隙/
 * 无重叠，dpr==1 恒等（floorf(v+0.5f) 对整数值不变）。设备像素真值取
 * **图像 dpr 标签**（XImage_devicePixelRatio），不读进程开关——取到
 * 1.0 标签的图像（dpr=1 窗口/离屏逻辑画布）自动落回旧直通数学。
 * [2026-11-12] grab 路径 2/grab_2 的快照画布改为 DPR 感知（round(逻辑×dpr)
 * 物理分配 + 标签，见「快照与离屏渲染公开入口」段头注释）后，重定向画布
 * 的标签可为 >1.0，本节映射对其同样成立（PAINT 事件矩形/绘制偏移仍是
 * 逻辑域，直写像素入口按标签换域）。 */

/** @brief 逻辑矩形→设备矩形（四边各自 ×dpr 后 round，保相邻无缝）。 */
static XRect xwidget_mapRectToDevice(const XRect* rect, float dpr)
{
    XRect out;
    int left;
    int top;
    int right;
    int bottom;
    left = (int)floorf((float)rect->x * dpr + 0.5f);
    top = (int)floorf((float)rect->y * dpr + 0.5f);
    right = (int)floorf((float)(rect->x + rect->width) * dpr + 0.5f);
    bottom = (int)floorf((float)(rect->y + rect->height) * dpr + 0.5f);
    out.x = left;
    out.y = top;
    out.width = right - left;
    out.height = bottom - top;
    return out;
}

/** @brief 设备矩形→逻辑矩形（四边各自 ÷dpr 后 round；PARTIAL tile 等已
 *         在设备域的矩形折回逻辑域供 paintTree/painter 基变换再映射）。 */
static XRect xwidget_mapRectFromDevice(const XRect* rect, float dpr)
{
    XRect out;
    int left;
    int top;
    int right;
    int bottom;
    left = (int)floorf((float)rect->x / dpr + 0.5f);
    top = (int)floorf((float)rect->y / dpr + 0.5f);
    right = (int)floorf((float)(rect->x + rect->width) / dpr + 0.5f);
    bottom = (int)floorf((float)(rect->y + rect->height) / dpr + 0.5f);
    out.x = left;
    out.y = top;
    out.width = right - left;
    out.height = bottom - top;
    return out;
}

/* ==================== 25 个默认事件槽（对标 QWidget 默认实现） ==================== */

/** @brief 默认绘制槽：autoFillBackground 时用活动组 Window 色填充绘制矩形。 */
static void XWidget_paintEvent_default(XWidget* self, XEvent* event)
{
#if !XPALETTE_ON || !XWINDOWEVENT_ON
    (void)self; (void)event;
    return;
#else
    XPaintEvent* pe;
    XRect rect;
    XPoint offset;
    XImage* image;
    XPalette palette;
    XColor color;
    if (!self || !event || XEvent_type(event) != XEVENT_TYPE_PAINT) return;
    if (!self->m_autoFillBackground) return;
    pe = (XPaintEvent*)event;
    palette = XWidget_palette(self);
    /* [根修 2026-10-15] 按控件背景角色取色（对标 Qt 
       QWidget::paintEvent 的 autoFillBackground→backgroundRole 语义）：
       此前硬编码 Window 角色——QAbstractScrollArea 视口按 Qt 定版用
       Base 角色（qabstractscrollarea.cpp:252），角色被硬编后滚动暴露
       区填充与页面白底有色差，视口底色修复无处落地。默认角色仍为
       Window，存量控件逐位不变。 */
    color = XPalette_color(&palette, XPaletteColorGroup_Active,
                           XWidget_backgroundRole(self));
    rect = XPaintEvent_rect(pe);
    offset = XWidget_paintOffset(self);
    rect.x += offset.x;
    rect.y += offset.y;
    /* 只填充事件脏区：容器整页背景在最大化下约 250 万像素/帧，
       而小区域刷新（性能浮层/光标闪烁）的常见脏区远小于控件矩形。
       Qt 的 fillRegion 语义同样是按事件区域回填背景。 */
    {
        /* rect 已折算为顶层后备存储坐标：裁剪须按控件在顶层的实际
         * 矩形 (offset, w, h)。此前按局部 (0,0,w,h) 裁剪，非窗口原点
         * 的子控件（offset 非 0）填充矩形被整体裁掉（填充缺失根因）。
         * 顶层窗口 offset=(0,0)，行为与旧实现逐位一致。 */
        int w = XWidget_width(self);
        int h = XWidget_height(self);
        int wx = offset.x;
        int wy = offset.y;
        if (rect.x < wx) { rect.width -= wx - rect.x; rect.x = wx; }
        if (rect.y < wy) { rect.height -= wy - rect.y; rect.y = wy; }
        if (rect.x + rect.width > wx + w) rect.width = wx + w - rect.x;
        if (rect.y + rect.height > wy + h) rect.height = wy + h - rect.y;
        if (rect.width <= 0 || rect.height <= 0) return;
    }
    image = XWidget_paintImage(self);
    if (image)
    {
        /* [2026-12-07 体检三·GPU 直通 autoFill 根修] 子控件 autoFill 背景
         * 原先 XImage_fillRect **直写后备像素**——窗口直通会话下可见性
         * 真相源是 FBO，直写的白卡填充永远不上屏（实测 GPU 降级渲染截图
         * config/阀卡白底整块=页面底色，软件模式正常）。与 P1-3 顶层预填
         * 底同款机制、子控件漏改。现改走 XPainter：窗口帧活动时
         * begin_image 以嵌套 painter（帧表命中，零 begin 成本）把填充送
         * 进 GPU/FBO；无活动会话（纯软件/offscreen）时 begin_image 失败
         * 或落软件光栅，回退既有直写路径逐位不变。 */
        int filled = 0;
        {
            XPainter bgPainter;
            XPainter_init(&bgPainter, NULL);
            if (XPainter_begin_image(&bgPainter, image))
            {
                /* XPainter_begin_image 已从目标图像挂 DPR 基变换：rect 是
                 * 逻辑域（事件矩形+paintOffset），经基变换自动映射，不再
                 * 手工 ×dpr（对标 P1-3 预填底同参）。 */
                XPainter_fillRect(&bgPainter, &rect, XColor_rgba(&color));
                XPainter_end(&bgPainter);
                filled = 1;
            }
            XPainter_deinit(&bgPainter);
        }
        if (!filled)
        {
        /* [DPR 对齐 2026-11-09] XImage_fillRect 直写后备像素：rect 此刻
         * 是逻辑域（事件矩形+paintOffset，paintOrigin 已由
         * XBackingStore_paintOrigin ÷dpr 归逻辑），后备图像为物理尺寸
         * 时须 ×dpr 映射（对标 Qt qbackingstore.cpp beginPaint 对
         * region ×factor 的合域；dpr=1 走旧直通逐位不变）。dpr 取图像
         * 标签——grab 路径 2/grab_2 的 DPR 感知快照画布（2026-11-12）
         * 亦带 >1.0 标签，同一映射自动成立。 */
        float fillDpr = XImage_devicePixelRatio(image);
        if (fillDpr != 1.0f)
        {
            XRect devRect = xwidget_mapRectToDevice(&rect, fillDpr);
            XImage_fillRect(image, &devRect, XColor_rgba(&color));
        }
        else
        {
            XImage_fillRect(image, &rect, XColor_rgba(&color));
        }
        }
    }
#endif /* XPALETTE_ON */
}

/** @brief 默认关闭槽：接受关闭（对标 QWidget::closeEvent 默认接受）。 */
static void XWidget_closeEvent_default(XWidget* self, XEvent* event)
{
    (void)self;
    if (event) XEvent_accept(event);
}

/** @brief 默认输入忽略槽：键盘/鼠标/滚轮/进入/离开默认忽略以允许父链冒泡。 */
static void XWidget_ignoreEvent_default(XWidget* self, XEvent* event)
{
    (void)self;
    if (event) XEvent_ignore(event);
}

/** @brief 双击默认槽：转发 mousePressEvent（对标 QWidget::
 *         mouseDoubleClickEvent 默认实现，Qt 6.8 qwidget.cpp:9579-9582
 *         「mousePressEvent(event)」口径）。
 * @details 触摸双击序列的第二拍由手势机合成 DBL_CLICK（XWidget.c
 *          xwidget_touchGestureEnd）——此前默认忽略使只处理 PRESS 的
 *          控件（屏幕键盘按下即触发面等）对第二拍失明，快速两拍丢一
 *          拍（2026-10-25 键速丢字根修）。转发保持事件原 type 与负
 *          载，经虚槽分派到最派生 press 槽；接受状态由 press 槽定
 *          夺，未接受仍沿父链传播（与 Qt 忽略语义一致）。覆写了双击
 *          槽的控件（列表/编辑框等）不经本默认，行为零变化。 */
static void XWidget_mouseDoubleClickForward_default(XWidget* self,
                                                    XEvent* event)
{
    XWidget_mousePressEvent_base(self, event);
}

/** @brief 默认拖放槽：仅在 setAcceptDrops(true) 时接受。 */
static void XWidget_dropEvent_default(XWidget* self, XEvent* event)
{
    if (!event) return;
    if (self && self->m_acceptDrops) XEvent_accept(event);
    else XEvent_ignore(event);
}

/** @brief 默认空实现槽：resize/move/focus/show/hide 默认无操作。 */
static void XWidget_noopEvent_default(XWidget* self, XEvent* event)
{
    (void)self;
    (void)event;
}

/** @brief 焦点变化默认槽：聚焦/失焦即重绘（对标 QWidget::focusInEvent /
 *         focusOutEvent 默认 update()，qwidget.cpp:9714/:9740）。
 * @details 样式层 HasFocus 焦点框（dotted frame）只在重绘时呈现——
 *          此前默认槽为空操作，Tab 移动焦点后新旧焦点控件都不重绘，
 *          焦点框要等无关重绘才出现甚至永不出现（问题 #13 键盘焦点
 *          完全不可见的另一半根因）。
 *          FocusOwnerQuiet 宿主（滚区/条目视图族，paintEvent 不读
 *          HasFocus，焦点视觉=当前格高亮的子矩形路径）跳过整件
 *          update——真机大表每次点击聚焦/失焦各免一次视口带整刷
 *          （脏区收窄 2026-10-15，与 setFocusReason 宿主补 update
 *          循环同一豁免语义）。 */
static void XWidget_focusEvent_default(XWidget* self, XEvent* event)
{
    (void)event;
    /* 对标 Qt 6.8（qwidget.cpp:9714-9719 / 9740-9744）：默认实现仅在
     * `focusPolicy() != Qt::NoFocus || !isWindow()` 时 update()——NoFocus
     * 策略的**窗口**不重绘（无焦点视觉可言）。本实现此前无条件 update
     * → 多余重绘。FocusOwnerQuiet 豁免保留（宿主不读 HasFocus 态）。 */
    if (self &&
        !XWidget_attrTest(&self->m_attributes,
                          XWidgetAttribute_FocusOwnerQuiet) &&
        (XWidget_focusPolicy(self) != XWidgetFocusPolicy_NoFocus ||
         !XWidget_isWindow(self)))
        XWidget_update(self);
}

/* ==================== XWidgetWindow 桥接窗口类 ==================== */

XVtable* XWidgetWindow_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XWidgetWindow)
    XVTABLE_INHERIT_XCLASS(XWindow);
    XVTABLE_OVERLOAD_DEFAULT(EXObject_Event, VXWidgetWindow_event);
    return XVTABLE_DEFAULT;
}

/** @brief 顶层控件是否为 Popup 型原生窗（模态门豁免判定，见
 *  VXWidgetWindow_event 应用模态拦截注释）。无桥接窗按非 Popup 处理。 */
static bool XWidget_topIsPopup(const XWidget* top)
{
    return top && top->m_windowHandle &&
           XWindow_type((XWindow*)top->m_windowHandle) ==
               XWindowType_Popup;
}

/** @brief 平台窗口状态回写：桥接窗口生效态 → 控件侧镜像 + 还原补画。
 * @details 【镜像回写 2026-11-08】控件侧 m_windowState 是 Qt 语义的逻辑
 *          window_state（XWidget_isMinimized/windowState/saveGeometry/
 *          overrideWindowState 的读写面），此前**只有本端请求路径写**、
 *          平台回写路径（XWindow_reportWindowStateChanged）从不写 ⇒ 两侧
 *          长期分叉：系统标题栏/任务栏最小化后镜像不置位、系统还原后镜像
 *          恒残留 Minimized（公共查询与 saveGeometry 报错误状态）。
 *          绘制闸本身不读镜像（另有 xwidget_paintSuppressedByMinimize
 *          只认窗口侧），所以本条不回写也不会冻结画面；回写是为了让公共
 *          查询面与平台一致。
 *          本函数在平台回写事件到达控件前把生效态并回镜像（对标 Qt
 *          QWidgetWindow::handleWindowStateChangedEvent 先同步 widget 的
 *          window_state 再派 QEvent::WindowStateChange），只并三个特殊位，
 *          其余位（Active 等）保持控件侧原值。
 *          **不**调 XWidget_setWindowState：那条路径会回写平台
 *          （XWindow_setWindowStates → 平台 setWindowState），形成注入回环。
 * @note      进入特殊态补存 normalGeometry，与 XWidget_setWindowState 同
 *            口径；最小化→非最小化补整窗脏区（闸在最小化期丢掉了所有
 *            PAINT、脏区留在 m_dirty，没有新的暴露事件时画面会停在旧帧）。 */
static void XWidget_syncWindowStateFromPlatform(XWidget* top)
{
    XWindowStates special;
    XWindowStates reported;
    XWindowStates old;
    XWindowStates merged;
    if (!top || !top->m_windowHandle) return;
    special = (XWindowStates)(XWindowState_Minimized |
                              XWindowState_Maximized |
                              XWindowState_FullScreen);
    reported = (XWindowStates)(XWindow_windowStates(
                                   (const XWindow*)top->m_windowHandle) &
                               special);
    old = top->m_windowState;
    merged = (XWindowStates)((old & ~special) | reported);
    if (merged != old)
    {
        /* 首次进入最小化/最大化/全屏：保存正常几何（同 setWindowState）。 */
        if ((old & special) == 0 && (merged & special) != 0)
            top->m_normalGeometry = top->m_windowRect;
        top->m_windowState = merged;
    }
    if ((old & (XWindowStates)XWindowState_Minimized) &&
        (reported & (XWindowStates)XWindowState_Minimized) == 0 &&
        top->m_visible && !top->m_deiniting)
        xwidget_invalidateOwnArea(top);
}

/** @brief 顶层桥接窗口事件总入口：把窗口事件转译为控件事件。 */
static bool VXWidgetWindow_event(XWidgetWindow* self, XEvent* event)
{
    XWidget* top;
    XEventType type;
    if (!self || !event) return false;
    top = self->m_widget;
    if (!top) {
        return XClass_Parent(XWindow, EXObject_Event,
                             bool(*)(XObject*, XEvent*))((XObject*)self, event);
    }
    type = XEvent_type(event);
    /* 应用模态输入拦截（对标 QApplication 模态语义）：存在活动模态
       控件时，非模态顶层窗口的输入事件一律吞掉（对标 Qt
       QGuiApplicationPrivate::isWindowBlocked）。
       Popup 豁免（页6 文件对话框组合框弹层不可选根修，2026-09-25）：
       Qt::Popup 是模态面板的瞬态输入延伸——Qt 模态对话框内的
       QComboBox 下拉/QMenu 弹层可正常交互，isWindowBlocked 不阻塞
       Popup。本框架子控件形态对话框（XFileDialog/XInputDialog/
       QColorDialog，flags 无 Window 位）的 modalTop=主窗顶层，而组合
       框弹层（XComboPopupView）是独立顶层 Popup 窗：不加豁免时，平台
       XGrabPointer/XGrabKeyboard 把用户输入全部重定向进弹层原生窗，
       却在本门被 modalTop!=top 吞掉——弹层行点击/Return/Esc 全部失效
       且点击外部无法收层（弹层僵尸化，实测 :120 页6 复现）。弹层关闭
       经 hidePopup 焦点回交宿主（XComboBox_hidePopup_base），模态语义
       不受损。 */
    if (g_applicationModalWidget || g_windowModalCount > 0) {
        static const XEventType inputTypes[] = {
            XEVENT_TYPE_MOUSE_BUTTON_PRESS, XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
            XEVENT_TYPE_MOUSE_BUTTON_DBL_CLICK, XEVENT_TYPE_MOUSE_MOVE,
            XEVENT_TYPE_WHEEL, XEVENT_TYPE_KEY_PRESS,
            XEVENT_TYPE_KEY_RELEASE, XEVENT_TYPE_CONTEXT_MENU,
            /* 触摸/数位板同属输入事件：模态阻塞窗口一并吞掉（对标
               QGuiApplicationPrivate::isWindowBlocked 对全部输入生效）。 */
            XEVENT_TYPE_TOUCH_BEGIN, XEVENT_TYPE_TOUCH_UPDATE,
            XEVENT_TYPE_TOUCH_END, XEVENT_TYPE_TOUCH_CANCEL,
            XEVENT_TYPE_TABLET_PRESS, XEVENT_TYPE_TABLET_RELEASE,
            XEVENT_TYPE_TABLET_MOVE
        };
        size_t ti;
        for (ti = 0; ti < sizeof(inputTypes) / sizeof(inputTypes[0]); ++ti) {
            if (type == inputTypes[ti]) {
                /* 【2026-11-24 窗口模态收口】阻断单源谓词：应用模态
                   优先（原口径不变），缺位时按 WindowModal 在册表
                   （阻断父窗子树内非模态子树；自身/后代/异根豁免）。 */
                XWidget* modalTop = XWidget_modalityBlockingTopFor(top);
                if (modalTop && !XWidget_topIsPopup(top)) {
                    XEvent_accept(event);
                    return true;
                }
                break;
            }
        }
    }
    switch (type) {
    case XEVENT_TYPE_RESIZE: {
        XResizeEvent* re = (XResizeEvent*)event;
        XSize oldSize = XResizeEvent_oldSize(re);
        XRect geometry = XWindow_geometry((XWindow*)self);
        XWidget_applyWindowGeometry(top, &geometry, &oldSize);
        return true;
    }
    case XEVENT_TYPE_EXPOSE: {
        XRegion region;
        XRect rect;
        ++g_exposeEvtCount;
        /* 原生窗口首次映射或重新暴露后，服务器端像素不再可靠。即使
         * X11 只报告最后一块 Expose，也必须把顶层后备存储完整合成并
         * 提交；否则高频局部 update 只能补回悬浮层等脏区，留下黑底。
         * 这对应 QWidgetWindow 收到 expose 后重建可见窗口内容的边界。 */
        XRegion_init(&region);
        rect = XWidget_rect(top);
        XRegion_addRect(&region, &rect);
        {
            extern volatile int g_xgui_rprofFlushSrc;
            g_xgui_rprofFlushSrc = 1;
        }
        XWidget_flushBackingStore(top, &region);
        XRegion_deinit(&region);
        XEvent_accept(event);
        return true;
    }
    case XEVENT_TYPE_PAINT: {
        /* [wprof] frame chain H2: the event loop just handed over the
           PAINT event; frameStart..now settles as disp (queue lag incl.
           other events ahead of paint). paintDisp stamps the pre-flush
           part of paint handling, settled at flush entry (pev). */
        if (xwidget_wprofOn)
        {
            int64_t nowNs = XDateTime_currentNSecsSinceEpoch();
            if (xwidget_wprofFrameStartNs != 0)
                xwidget_wprof_add(XW_WPROF_SEG_DISP,
                                  xwidget_wprofFrameStartNs);
            xwidget_wprofPaintDispNs = nowNs;
        }
        /* PAINT 事件已被事件循环取出并开始处理，清掉投递占位位，
           允许本次绘制期间或之后产生的 update() 再次入队。必须先于
           flush 清零：flush 内部 paintEvent 触发的 update 依赖该位为 0
           才能重新投递，否则绘制中产生的脏区会被永久吞掉。 */
        XAtomic_store_int32(&top->m_paintEventPosted, 0,
                            XAtomic_MemoryOrder_Release);
#if XWINDOWEVENT_ON
        /* 借用事件内部区域直接交给 flush（flush 对 region 只读：copy 进
           whole、与 m_dirty 求差都不写入），省掉 XPaintEvent_region 的
           深拷贝 + XRegion_deinit —— 每帧固定 1 次 malloc/free。事件本体
           由投递方在派发返回后统一释放，借用生命周期覆盖整个同步 flush。 */
        XWidget_flushBackingStore(top,
                                  &((XPaintEvent*)event)->m_region);
#else
        {
            XRegion region;
            XRect rect = XWidget_rect(top);
            XRegion_init(&region);
            XRegion_addRect(&region, &rect);
            XWidget_flushBackingStore(top, &region);
            XRegion_deinit(&region);
        }
#endif /* XWINDOWEVENT_ON */
        XEvent_accept(event);
        return true;
    }
    case XEVENT_TYPE_MOUSE_BUTTON_PRESS:
    case XEVENT_TYPE_MOUSE_BUTTON_RELEASE:
    case XEVENT_TYPE_MOUSE_BUTTON_DBL_CLICK:
    case XEVENT_TYPE_MOUSE_MOVE:
    case XEVENT_TYPE_WHEEL:
    case XEVENT_TYPE_ENTER:
        return XWidget_dispatchPointerEvent(top, event);
    case XEVENT_TYPE_TOUCH_BEGIN:
    case XEVENT_TYPE_TOUCH_UPDATE:
    case XEVENT_TYPE_TOUCH_END:
    case XEVENT_TYPE_TOUCH_CANCEL:
        /* 对标 QWidgetWindow::handleTouchEvent：桥接窗口把窗口级触摸事件
           按主点命中转发控件 touchEvent 虚槽。 */
        return XWidget_dispatchTouchEvent(top, event);
    case XEVENT_TYPE_TABLET_PRESS:
    case XEVENT_TYPE_TABLET_RELEASE:
    case XEVENT_TYPE_TABLET_MOVE:
        /* 对标 QWidgetWindow::handleTabletEvent：数位板事件按鼠标一致
           的命中路径转发控件 tabletEvent 虚槽。 */
        return XWidget_dispatchTabletEvent(top, event);
    case XEVENT_TYPE_LEAVE:
#if XWIDGET_ON && XWINDOW_ON && XSTYLE_ON && XWINDOWEVENT_ON
        /* 指针离开顶层窗口：清标题栏悬停底色（防热态残留）。 */
        XWindowDecoration_handleLeave(top);
#endif
        /* 差量清理：仅对悬停外观真翻转的控件补重绘（顶层 LEAVE 的
         * update 已由 VXWidget_event 的 Hover 收口门裁掉，整窗标脏
         * 消失——见 XWidget_clearUnderMouseRepaintHover 注）。 */
        XWidget_clearUnderMouseRepaintHover(top);
        XWidget_sendEvent(top, event);
        /* HoverLeave 伴生（对标 Qt 6.8.3 qapplication.cpp:2086-2098：
         * dispatchEnterLeave 对链上每个 WA_Hover 控件在 LEAVE 之后补发
         * HoverLeave，位置 (-1,-1)、旧位置为离开点局部坐标）。链内
         * 其它控件由 XWindowSystemInterface_handleLeaveEvent 的旧靶链
         * 派发（含各自 HoverLeave，且 stopAtWindow 跳过顶层避免重复
         * LEAVE）；顶层自身的 HoverLeave 由本分支补齐。全局坐标未知
         * （窗口 LEAVE 事件无负载），按 (0,0) 退化——消费者只读局部
         * 坐标 (-1,-1)，与 Qt 的语义一致。 */
        if (XWidget_attrTest(&top->m_attributes, XWidgetAttribute_Hover)) {
            XHoverEvent hoverLeave;
            XPoint neg;
            XPoint zero;
            XPoint_init(&neg, -1, -1);
            XPoint_init(&zero, 0, 0);
            XHoverEvent_init(&hoverLeave, XEVENT_TYPE_HOVER_LEAVE, &neg,
                             &zero, &zero, (XKeyboardModifiers)0);
            XWidget_sendEvent(top, (XEvent*)&hoverLeave);
            XClassDeinit((XClass*)&hoverLeave);
        }
        return XEvent_isAccepted(event);
    case XEVENT_TYPE_KEY_PRESS:
    case XEVENT_TYPE_KEY_RELEASE:
    case XEVENT_TYPE_INPUT_METHOD:
        return XWidget_dispatchKeyEvent(top, event);
    case XEVENT_TYPE_CONTEXT_MENU:
        /* 对标 Qt：上下文菜单事件发给鼠标下控件（QWidgetWindow::
           handleContextMenuEvent 命中转发）。 */
        return XWidget_dispatchPointerEvent(top, event);
    case XEVENT_TYPE_DRAG_ENTER:
    case XEVENT_TYPE_DRAG_MOVE:
    case XEVENT_TYPE_DRAG_LEAVE:
    case XEVENT_TYPE_DROP:
        return XWidget_dispatchDragDropEvent(top, event);
    case XEVENT_TYPE_CLOSE:
        XWidget_sendEvent(top, event);
        return XEvent_isAccepted(event);
    case XEVENT_TYPE_WINDOW_STATE_CHANGE:
        /* 【平台回写转发 2026-10-28 对齐 Qt】窗口状态改变事件到达**窗口
         * 对象**时转发归属顶层控件（Qt QWidgetWindow::event 对
         * QEvent::WindowStateChange 的桥接：事件先到 QWindow，桥转发
         * widget 走 changeEvent）。来源=XWindow_reportWindowStateChanged
         * （WM 回写/平台强制改态——安卓沉浸式启动对齐等）；软件请求路径
         * （XWidget_setWindowState）已在控件侧直派同一事件，不经此处，
         * 无双重派发。
         * 【状态镜像回写 2026-11-08】派发 changeEvent **之前**把桥接窗口
         * 的生效态并回控件侧 m_windowState：平台强制改态只落窗口侧，
         * 不回写则控件侧镜像永久失同步（重绘闸读错事实源 → 系统最小化
         * 时闸失效、系统还原后闸永久早退 = 画面冻结）。与 Qt 一致：状态
         * 先落、事件后派，changeEvent 内读到的是收敛后的状态。 */
        XWidget_syncWindowStateFromPlatform(top);
        XWidget_sendEvent(top, event);
        return XEvent_isAccepted(event);
    case XEVENT_TYPE_SHOW:
    case XEVENT_TYPE_HIDE:
        /* 对标 Qt：showEvent/hideEvent 由 QWidget::setVisible 经
           XWidget_sendShowHide 按可见性翻转恰好发送一次；桥接窗口
           自身的映射/取消映射事件（XWindow_setVisible 合成）不再
           转发控件，避免同一翻转双次发射 visibilityChanged 等信号。 */
        XEvent_accept(event);
        return true;
    case XEVENT_TYPE_DEFERRED_DELETE:
        /* 桥接窗自身的延迟回收：deleteLater(本窗) 投递的事件接收者=
           本窗对象，必须由本窗承接 delete_base(本窗)（对标 Qt
           QDeferredDelete 派发到对象即删对象）。此前 default 转发
           top（桥接的控件）→ VXObject_event 把 DEFERRED_DELETE 当作
           控件自身的延迟删除 → 控件被误删（实机：悬浮键盘每次弹出
           的 setParent 降级投递桥接窗延迟回收，帧泵兑现时键盘单例
           被 VXKeyboard_deinit 析构，应用级 m_virtualKeyboard 悬垂，
           下一年编提交 disconnect_1 解引已释放堆页 AV——页堆取证
           XMemory_free ← XClass_delete_base ← XDeferredDeleteEvent_
           handler ← VXWidgetWindow_event 链实证）。 */
        XClassDelete((XClass*)self);
        XEvent_accept(event);
        return true;
    default:
        return XWidget_event_base(top, event);
    }
}

/* ==================== 界外按下重放（悬浮弹层点外语义，内部） ==================== */

XWidget* XWidget_find(const XWindow* window)
{
    if (!window) return NULL;
    /* 桥窗口判定=虚表与 XWidgetWindow_class_init() 共享表同指针
       （XWidget_createWindow 经 XClassSetVtable(win, XWidgetWindow)
       落表；纯 XWindow（无控件归属）走回退返回 NULL）。 */
    if (XClassGetVtable((XObject*)window) != XWidgetWindow_class_init())
        return NULL;
    return ((const XWidgetWindow*)window)->m_widget;
}

/* ==================== 场景图代理回读 / 原生窗口嵌入容器（2026-11-23） ====================
 * 对齐 Qt 6.8：qwidget.cpp:12489-12496（graphicsProxyWidget 从
 * d->extra->proxyWidget 回读）、qwindowcontainer.cpp:182-197
 * （createWindowContainer 若 window 是 QWidgetWindow：先
 * `widget->setParent(parent)` 再返回原 widget；否则 new QWindowContainer
 * 嵌入）。回指键与 XGraphicsProxyWidget.c 同源。
 */

/** @brief 代理回指动态属性键（与 XGraphicsProxyWidget.c 字面量逐字一致）。 */
#define XWIDGET_PROXY_BACKREF_KEY "__xgui_proxy_widget__"

XGraphicsProxyWidget* XWidget_graphicsProxyWidget(const XWidget* self)
{
    XString key;
    XVariant* v;
    void* p;
    if (!self) return NULL;
    XString_init(&key);
    XString_assign_utf8(&key, XWIDGET_PROXY_BACKREF_KEY);
    v = XObject_property_const((const XObject*)self, &key);
    XClassDeinit((XClass*)&key);
    if (!v || XVariant_type(v) != XVariantType_Ptr) return NULL;
    p = XVariant_toPtr(v);
    return (XGraphicsProxyWidget*)p;
}

#if XWINDOW_ON
XWidget* XWidget_createWindowContainer(XWindow* window, XWidget* parent,
                                       XWidgetFlags flags)
{
    XWidget* existing;
    XWindowContainer* container;
    if (!window) return NULL;
    /* Qt 分支①：window 是 QWidget 的原生窗口 → 先把归属控件重挂到
     * parent，再直接返回它（qwindowcontainer.cpp:187-195 原文：
     *   `widget->setParent(parent);` :193 → `return widget;` :194）。
     * 不取得所有权、不新建容器；flags 分支内被忽略（:189-192 qWarning
     * 后不建容器 ⇒ 本侧同样不下传）。parent 为空时保持原状返回——
     * 命中控件通常即该原生窗口的归属顶层控件，Qt `setParent(nullptr)`
     * 对同父（已顶层）控件是早退空操作（qwidget.cpp:10668-10673）；
     * 本函数按审计最小修法只覆盖 parent 非空的重挂。重挂走
     * `XWidget_setParent_2`（其自述对位 qwidget.cpp:10668-10673 的
     * `setParent(QWidget*)` 单参重载：清窗口类型位、同父早退）。 */
    existing = XWidget_find(window);
    if (existing) {
        if (parent) XWidget_setParent_2(existing, parent);
        return existing;
    }
    /* Qt 分支②：纯 XWindow（无控件归属）→ new 容器包装并持有它。 */
    container = XWindowContainer_create(parent, flags, window);
    return (XWidget*)container;
}
#endif /* XWINDOW_ON */

bool XWidget_replayPressAtGlobal(const XMouseEvent* src, const XPoint* global)
{
#if XAPPLICATION_ON && XGUIAPPLICATION_ON && \
    XWINDOWSYSTEMINTERFACE_ON && XWINDOW_ON && XWINDOWEVENT_ON
    XWindow* win;
    XWidget* top;
    XPoint local;
    if (!src || !global) return false;
    /* 全局坐标→顶层窗口（登记逆序、优先可见；XGuiApplication_topLevelAt
       返回 XWindow*，经桥窗口反查顶层控件——纯 XWindow 不承载控件树，
       无可重放目标）。 */
    win = XGuiApplication_topLevelAt(global);
    if (!win) return false;
    top = XWidget_find(win);
    if (!top) return false;
    local = XWidget_mapFromGlobal(top, global);
    /* 经窗口系统接口完整负载注入 PRESS：从桥接窗口事件总入口走完整
       派发管线（装饰拦截→跨顶层抓取改道→childAt 命中→notifyPress
       汇聚点→控件事件槽），与原生平台按下同路。调用方必须已处于无
       抓取态（先 closePopup 归还双抓取），单次派发无回环。对标 Qt
       qwidgetwindow.cpp 关层后向光标下控件重放。 */
    return XWindowSystemInterface_handleMouseEvent_ex(
        win, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
        XMouseEvent_button(src), XMouseEvent_buttons(src),
        XMouseEvent_modifiers(src), local, global,
        XMouseEvent_timestamp(src));
#else
    (void)src;
    (void)global;
    return false; /* 窗口/应用层裁剪：无可重放目标，回退空实现。 */
#endif
}

/* ==================== XWidget 类初始化与生命周期 ==================== */

#if XINPUTMETHOD_ON
/** @brief XWidget_inputMethodQuery_base 基类默认实现（对标 QWidget::inputMethodQuery
 *         默认实现；各查询项返回值见 XWidget.h 声明处文档）。 */
static XVariant* XWidget_inputMethodQuery_default(const XWidget* self,
                                                  XInputMethodQuery query)
{
    if (!self) return NULL;
    switch (query) {
    case XInputMethodQuery_ImCursorRectangle:
        /* 对标 Qt：QRectF(width() / 2.0, 0, 1, height())。 */
        {
            XRectF rect;
            /* 对标 Qt 6.8（qwidget.cpp:9966）：光标矩形用**整数除法**
             * `QRect(width() / 2, 0, 1, height())`——奇数宽度时得
             * width/2（整除），本实现此前用浮点除法得 x.5 → 微焦点位置
             * 错位（输入法光标框偏移半个像素）。 */
            rect.x = (float)(XWidget_width(self) / 2);
            rect.y = 0.0f;
            rect.width = 1.0f;
            rect.height = (float)XWidget_height(self);
            return XVariant_create(&rect, sizeof(rect), XVariantType_User);
        }
    case XInputMethodQuery_ImInputItemClipRectangle:
        /* 对标 Qt：QRectF(rect())，控件矩形的浮点副本。 */
        {
            XRect rect = XWidget_rect(self);
            XRectF rectF;
            rectF.x = (float)rect.x;
            rectF.y = (float)rect.y;
            rectF.width = (float)rect.width;
            rectF.height = (float)rect.height;
            return XVariant_create(&rectF, sizeof(rectF), XVariantType_User);
        }
    case XInputMethodQuery_ImHints:
        /* 对标 Qt：(int)inputMethodHints()。 */
        {
            int32_t value = (int32_t)XWidget_inputMethodHints(self);
            return XVariant_create(&value, sizeof(value), XVariantType_Int32);
        }
    case XInputMethodQuery_ImEnabled:
        /* 对标 Qt：基类 QWidget::inputMethodQuery 不实现 ImEnabled（返回
           无效 QVariant），由 QEvent::InputMethodQuery 分发兜底回退
           testAttribute(WA_InputMethodEnabled) 且仅 isEnabled() 时生效
           （qwidget.cpp:9057-9065 口径）。本适配单层承载合并该回退：
           isEnabled() && WA_InputMethodEnabled——评审遗留修正（原缺
           isEnabled 合取，会让父链禁用传播的持焦控件误报可接受）。
           编辑控件（XLineEdit/XPlainTextEdit/XTextEdit/XDateTimeEdit）
           init 置位 WA14 后启用的控件为 true，未接入输入法的控件、
           禁用控件与显式 opt-out
           （setAttribute(WA_InputMethodEnabled,false)）返回 false。 */
        {
            bool enabled = XWidget_isEnabled(self) &&
                           XWidget_testAttribute(
                               self, XWidgetAttribute_InputMethodEnabled);
            return XVariant_create(&enabled, sizeof(enabled), XVariantType_Bool);
        }
    default:
        /* 对标 Qt：其余查询项返回无效 QVariant（NULL 等价）。 */
        return NULL;
    }
}
#endif /* XINPUTMETHOD_ON */

/* SizeHint / MinimumSizeHint 基类默认实现（`VX*` 槽体，定义在本文件尺寸
 * 查询段）：按《api命名风格》约束，业务逻辑只放 `VX*` 槽体并注册进虚表
 * 默认槽；对外唯一入口是分派 `XWidget_sizeHint_base`，不承载业务。 */
static XSize VXWidget_sizeHint(const XWidget* self);
static XSize VXWidget_minimumSizeHint(const XWidget* self);

XVtable* XWidget_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XWidget)
    XVTABLE_INHERIT_XCLASS(XObject);
    void* table[] = {
        XWidget_paintEvent_default,        /* PaintEvent */
        XWidget_noopEvent_default,         /* ResizeEvent */
        XWidget_noopEvent_default,         /* MoveEvent */
        XWidget_closeEvent_default,        /* CloseEvent */
        XWidget_focusEvent_default,        /* FocusInEvent（对标 QWidget::focusInEvent 默认 update()） */
        XWidget_focusEvent_default,        /* FocusOutEvent（对标 QWidget::focusOutEvent 默认 update()） */
        XWidget_ignoreEvent_default,       /* EnterEvent */
        XWidget_ignoreEvent_default,       /* LeaveEvent */
        XWidget_ignoreEvent_default,       /* KeyPressEvent */
        XWidget_ignoreEvent_default,       /* KeyReleaseEvent */
        XWidget_ignoreEvent_default,       /* InputMethodEvent */
        XWidget_dropEvent_default,         /* DragEnterEvent */
        XWidget_dropEvent_default,         /* DragMoveEvent */
        XWidget_dropEvent_default,         /* DragLeaveEvent */
        XWidget_dropEvent_default,         /* DropEvent */
        XWidget_ignoreEvent_default,       /* MousePressEvent */
        XWidget_ignoreEvent_default,       /* MouseReleaseEvent */
        XWidget_mouseDoubleClickForward_default, /* MouseDoubleClickEvent（对标 Qt 默认转发 mousePressEvent） */
        XWidget_ignoreEvent_default,       /* MouseMoveEvent */
        XWidget_ignoreEvent_default,       /* WheelEvent */
        XWidget_noopEvent_default,         /* ShowEvent */
        XWidget_noopEvent_default,         /* HideEvent */
        XWidget_noopEvent_default,         /* ChangeEvent */
        XWidget_ignoreEvent_default,       /* ContextMenuEvent */
        XWidget_ignoreEvent_default,       /* TouchEvent（默认忽略→沿父链传播；对标 QWidget 默认 touchEvent） */
        XWidget_ignoreEvent_default        /* TabletEvent（默认忽略→沿父链传播；对标 QWidget 默认 tabletEvent） */
#if XINPUTMETHOD_ON
        ,XWidget_inputMethodQuery_default /* InputMethodQuery（对标 QWidget::inputMethodQuery） */
#endif /* XINPUTMETHOD_ON */
        ,XWidget_ignoreEvent_default       /* TouchDragEvent（XGui 扩展：默认忽略→沿父链传播；接受=控件认领手势） */
        ,XWidget_ignoreEvent_default       /* GestureEvent（手势事件；默认忽略→沿父链传播，对标 QWidget::gestureEvent） */
        ,(void*)VXWidget_sizeHint          /* SizeHint（对标 QWidget::sizeHint） */
        ,(void*)VXWidget_minimumSizeHint   /* MinimumSizeHint（对标 QWidget::minimumSizeHint） */
        ,(void*)xwidget_focusNextPrevChild_default /* FocusNextPrevChild（对标 QWidget::focusNextPrevChild） */
        ,(void*)xwidget_setVisible_default   /* SetVisible（对标 QWidget::setVisible） */
        ,(void*)xwidget_setWindowModality_default /* SetWindowModality（【2026-12-10 尾部追加】对标
                                        QWidget::setWindowModality；XMessageBox 覆写，见 qmessagebox.cpp:2721-2730） */
    };
    XVTABLE_ADD_FUNC_LIST_DEFAULT(table);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXWidget_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Copy, VXWidget_copy);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Move, VXWidget_move);
    XVTABLE_OVERLOAD_DEFAULT(EXObject_Event, VXWidget_event);
    /* 注意：本类不重载 EXObject_TimerEvent（对标 QWidget：控件无定时器
       事件语义，恢复既有 vtable）。触摸长按定时器由模块内部专用宿主对象
       承载——叶子子类覆写本槽后链回 XObject 默认或干脆忽略（XTabBar），
       以顶层控件作宿主时到期事件会被吞掉，见 xwidget_touchTimerHost
       注释。 */
    return XVTABLE_DEFAULT;
}

void XWidget_init(XWidget* self, XWidget* parent, XWidgetFlags flags)
{
    if (!self) return;
    /* 根因防护：父指针必须是已初始化的 XWidget（XObject::m_is_widget=1）。
       裸 XWindow 等非控件对象被调用方强转 XWidget* 当父传入时（如
       XLineEdit_create((XWidget*)XWindow_create(), 0)），其结构体远小于
       XWidget，挂父后 XLineEdit_init 尾部 xlineedit_updateSizeHints →
       XWidget_updateGeometry 沿父链读 parent->m_layout 会越界读到堆残留，
       非零垃圾被当 XLayout* 传入 XLayout_activate 解引用段错误。
       此处把非控件父一律按无父（顶层窗口）处理，杜绝垃圾强转；真实
       控件父 m_is_widget 恒为 1（XWidget_init 统一置位），正常路径零变化。 */
    if (parent && !((const XObject*)parent)->m_is_widget)
        parent = NULL;
    XMemset(self, 0, sizeof(XWidget));
    XObject_init(&self->m_class);
    ((XObject*)self)->m_is_widget = 1;
    XClassSetVtable(self, XWidget);
    self->m_windowFlags = flags;
    if (!parent && !(self->m_windowFlags & (XWindowFlags)XWindowType_Window))
        self->m_windowFlags |= (XWindowFlags)XWindowType_Window;
    /* 对标 Qt：Qt::Popup 即窗口（见 init 有父分支同规则注释）。 */
    self->m_isWindow = (!parent ||
                        (self->m_windowFlags & (XWindowFlags)XWindowType_Window) ||
                        (self->m_windowFlags & (XWindowFlags)XWindowType_Popup)) ? 1 : 0;
    self->m_focusPolicy = XWidgetFocusPolicy_NoFocus;
    /* Qt QWidget 的默认值是 DefaultContextMenu，不是 NoContextMenu。 */
    self->m_contextMenuPolicy = XWidgetContextMenuPolicy_DefaultContextMenu;
    self->m_layoutDirection = XWidgetLayoutDirection_LeftToRight;
    self->m_enabled = 1;
    self->m_updatesEnabled = 1;
    /* [遮挡裁剪 2026-10-31] 不透明度缓存初值=待重算（XMemset 已清零，
       置脏保证首次 xwidget_isOpaque 按真实属性/调色板算一次）。 */
    self->m_dirtyOpaque = 1;
    /* QWidgetPrivate::init 设置 WA_WState_Hidden：新控件在显式
     * show() 前保持隐藏，父控件首次显示时不会误显示该子控件。 */
    /* 对标 Qt：顶层控件初始 Hidden（需显式 show），子控件不 Hidden
     * （随父控件 show 自动显示）。 */
    XWidget_attrSet(&self->m_attributes, XWidgetAttribute_WState_Hidden,
                    parent == NULL);
    /* [QuitOnClose 2026-12-10 对标 Qt WA_QuitOnClose] Qt
     * QWidgetPrivate::init 对窗口缺省置位该属性（qwidget.cpp init）：
     * 「点 ✕ 退出进程」不是无条件行为，而是**逐窗口属性**——带属性的
     * 窗口关闭且无剩余可见顶层时才走 lastWindowClosed→quit；清掉属性
     * 的窗口（工具浮窗/副屏窗口等）关闭不牵动退出。X 侧同口径：窗口
     * 缺省置位，hide 路径按属性门控（见 setVisibleImpl）。 */
    if (parent == NULL)
        XWidget_attrSet(&self->m_attributes,
                        XWidgetAttribute_QuitOnClose, true);
    /* QWidgetPrivate::init 在 create() 前为控件预置几何：顶层窗口
     * 640x480，子控件 100x30。该尺寸不是布局结果，而是首个显式
     * setGeometry/布局激活前 QWidget::geometry() 的默认值。 */
    XRect_init(&self->m_windowRect, 0, 0, parent ? 100 : 640,
               parent ? 30 : 480);
    XRect_init(&self->m_contentsRect, 0, 0, self->m_windowRect.width,
               self->m_windowRect.height);
    XMargins_init(&self->m_contentsMargins, 0, 0, 0, 0);
    XFont_init(&self->m_font);
    self->m_backgroundRole = XPaletteColorRole_NoRole;
    self->m_foregroundRole = XPaletteColorRole_NoRole;
    XSize_init(&self->m_minimumSize, 0, 0);
    XSize_init(&self->m_maximumSize, XWIDGET_MAX_SIZE, XWIDGET_MAX_SIZE);
    XSize_init(&self->m_baseSize, 0, 0);
    XSize_init(&self->m_sizeIncrement, 0, 0);
    XSize_init(&self->m_sizeHint, -1, -1);
    XSize_init(&self->m_minimumSizeHint, -1, -1);
    self->m_windowOpacity = 1.0f;
    self->m_heightForWidthHandler = NULL;
    self->m_heightForWidthUserData = NULL;
    self->m_focusNext = NULL;
    self->m_focusPrev = NULL;
    self->m_focusProxy = NULL;
    self->m_windowIconText = NULL;
    self->m_windowTitleDerived = NULL;
    self->m_statusTip = NULL;
    self->m_whatsThis = NULL;
    self->m_accessibleName = NULL;
    self->m_accessibleDescription = NULL;
    self->m_windowRole = NULL;
    self->m_styleSheet = NULL;
    /* QSS 控件身份规则表块：绘制查询路径由样式侧懒分配，此处仅置空。 */
    self->m_sssStyleCache = NULL;
    /* 对标 Qt 6.8（qwidget.cpp:11743-11749）：toolTipDuration 默认 -1
     * （动态时长，按文本长度决定）。本实现此前用 0 表达"系统默认"——
     * 同一数值两套语义，跨端移植会误读；该值在 X 侧从未被消费，统一
     * 哨兵零风险。 */
    self->m_toolTipDuration = -1;
    self->m_inputMethodHints = 0;
    self->m_windowState = XWindowState_NoState;
    self->m_windowModality = XWindowModality_NonModal;
    self->m_sizePolicy = XWidgetSizePolicy_create();
#if XWINDOW_ON && XACCESSIBLE_ON
    self->m_accessible = XAccessible_createForWidget(self);
#endif
#if XPALETTE_ON
    self->m_palette = NULL; /* 惰性调色板：setPalette 首设才分配（Qt 同模型）。 */
#else
    self->m_palette = NULL;
#endif
    XIcon_init(&self->m_icon);
    XRegion_init(&self->m_dirty);
    XRegion_init(&self->m_staticContents);
    XRegion_init(&self->m_visibleRegionCache);
    XRegion_init(&self->m_childrenRegionCache);
    self->m_contentCache = NULL;
    self->m_contentCacheDirty = true;
    self->m_staticLayer = NULL;
    self->m_staticLayerEnabled = false;
    self->m_staticLayerDirty = true;
    self->m_staticLayerBuilding = false;
    XRegion_init(&self->m_staticLayerDirtyRegion);
    /* [fxhints 2026-11-17] 控件级渲染提示镜像：0=不干预（绘制器保持
       QPainter::TextAntialiasing 缺省，qpainter.cpp:1830）。显式清零，
       不依赖上面的 XMemset（MSVC /RTC1 纪律：交给框架的结构体逐字段点名）。 */
    self->m_paintHints = 0u;
    XRegion_init(&self->m_mask);
#if XPAINTDEVICE_ON
    XPaintDevice_init(&self->m_paintDevice, XPaintDeviceType_Widget, self,
                      xwidget_paintDeviceMetric, XPaintEngineType_Raster,
                      (uint32_t)XPaintEngineFeature_AllFeatures);
#endif
    if (parent) {
        XObject_setParent(&self->m_class, (XObject*)parent);
        /* 对标 Qt：Qt::Popup 即窗口（isWindow() 为真）——弹出层须以
         * 自身窗口承载后备存储，否则 flushBackingStore 顶层回溯落到
         * 宿主窗，弹层永久透明（14.111 combo 弹层实测）。 */
        self->m_isWindow =
            (self->m_windowFlags &
             ((XWindowFlags)XWindowType_Window |
              (XWindowFlags)XWindowType_Popup)) ? 1 : 0;
#if XLAYOUT_ON
        /* [自动可见 2026-10-29] 对标 Qt QWidget::setParent（qwidget.cpp：
         * `if (parent && parent->isVisible() && !q->testAttribute(WA_WState_ExplicitShowHide)) q->show();`）
         * 与 QWidgetPrivate::init 的同款语义——**父已可见时创建的子控件
         * 立即可见**。本框架 m_explicitShow 默认为 0 且此前无任何自动
         * show 路径：父若早已 show 过（动态建控件的常态），新控件永远
         * 不可见（症状：页面翻层后整片空白——只有页面首次 show 时的
         * showChildren 传播能救一次）。
         * 显式隐藏位 WA_WState_Hidden 已由 init 按「有父=不 Hidden」置位，
         * 故此处不会误显「显式隐藏」的控件。 */
        if (!self->m_isWindow && parent->m_visible &&
            !XWidget_attrTest(&self->m_attributes,
                              XWidgetAttribute_WState_Hidden)) {
            self->m_explicitShow = 1;
            self->m_visible = 1;
        }
#endif /* XLAYOUT_ON */
    }
#if XAPPLICATION_ON && XGUIAPPLICATION_ON
    if (self->m_isWindow)
        XApplication_registerTopLevelWidget(self);
#endif
#if XWINDOW_ON && XACCESSIBLE_ON
    XPlatformAccessibility_notifyWidget(XAccessibleEvent_ObjectCreated, self);
#endif
}

XWidget* XWidget_create_ex(XMemoryType memory, XWidget* parent, XWidgetFlags flags)
{
    XWidget* self = (XWidget*)XMemory_malloc(sizeof(XWidget), memory);
    if (!self) return NULL;
    XMemset(self, 0, sizeof(XWidget));
    XWidget_init(self, parent, flags);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

/** @brief 释放控件内容离屏缓存并把脏标记复位为待重建。 */
static void XWidget_freeContentCache(XWidget* self)
{
    if (!self) return;
    if (self->m_contentCache) {
        XClassDelete(self->m_contentCache);
        self->m_contentCache = NULL;
    }
    self->m_contentCacheDirty = true;
}

/** @brief 把 self 从显式 Tab 链中摘除，避免析构后留下悬空引用。 */
static void XWidget_unlinkFocusChain(XWidget* self)
{
    if (!self) return;
    if (self->m_focusPrev && self->m_focusPrev->m_focusNext == self)
        self->m_focusPrev->m_focusNext = self->m_focusNext;
    if (self->m_focusNext && self->m_focusNext->m_focusPrev == self)
        self->m_focusNext->m_focusPrev = self->m_focusPrev;
    self->m_focusNext = NULL;
    self->m_focusPrev = NULL;
}

/** @brief 返回控件焦点链最深层的代理；无代理返回 NULL。 */
static XWidget* XWidget_deepestFocusProxy(const XWidget* self)
{
    XWidget* cur;
    uint32_t guard;
    if (!self) return NULL;
    cur = self->m_focusProxy;
    guard = 0;
    while (cur && cur->m_focusProxy && guard < 64u) {
        cur = cur->m_focusProxy;
        ++guard;
    }
    return cur;
}

/** @brief 判断 owner 是否已有焦点代理注册条目。 */
static bool XFocusProxy_hasEntry(const XWidget* owner)
{
    XFocusProxyEntry* e;
    for (e = g_focusProxyEntries; e; e = e->next)
        if (e->owner == owner) return true;
    return false;
}

/** @brief 为 owner 的 m_focusProxy（非 NULL）登记注册表条目；重复登记忽略。 */
static void XFocusProxy_register(XWidget* owner)
{
    XFocusProxyEntry* e;
    if (!owner || !owner->m_focusProxy || XFocusProxy_hasEntry(owner)) return;
    e = (XFocusProxyEntry*)XMemory_malloc(sizeof(XFocusProxyEntry),
                                          XCLASS_DEFAULT_MEMORY_TYPE);
    if (!e) return;
    XMemset(e, 0, sizeof(XFocusProxyEntry));
    e->owner = owner;
    e->proxy = owner->m_focusProxy;
    if ((intptr_t)owner > 0x7f0000000000ULL && (intptr_t)owner < 0x800000000000ULL)
        fprintf(stderr, "[FPX] register owner=%p (STACK RANGE!) proxy=%p\n",
                (void*)owner, (void*)owner->m_focusProxy);
    e->next = g_focusProxyEntries;
    if (g_focusProxyEntries) g_focusProxyEntries->prev = e;
    g_focusProxyEntries = e;
}

/** @brief 移除 owner 的注册条目（不改写 m_focusProxy）。 */
static void XFocusProxy_unregisterOwner(XWidget* owner)
{
    XFocusProxyEntry* e;
    if (!owner) return;
    e = g_focusProxyEntries;
    while (e) {
        XFocusProxyEntry* next;
        XFocusProxyEntry* prev;
        if (e->owner == owner) {
            prev = e->prev;
            next = e->next;
            if (prev) prev->next = next; else g_focusProxyEntries = next;
            if (next) next->prev = prev;
            XMemory_free(e, XCLASS_DEFAULT_MEMORY_TYPE);
            return;
        }
        e = e->next;
    }
}

/** @brief 控件销毁清理：移除 owner==self 的条目，并把仍指向 self 的代理字段清空后摘除。 */
static void XFocusProxy_cleanupFor(XWidget* self)
{
    XFocusProxyEntry* e;
    if (!self) return;
    e = g_focusProxyEntries;
    while (e) {
        XFocusProxyEntry* next = e->next;
        if (e->owner == self || e->proxy == self) {
            if (e->proxy == self && e->owner != self)
                e->owner->m_focusProxy = NULL;
            if (e->prev) e->prev->next = e->next; else g_focusProxyEntries = e->next;
            if (e->next) e->next->prev = e->prev;
            XMemory_free(e, XCLASS_DEFAULT_MEMORY_TYPE);
            e = next;
            continue;
        }
        e = next;
    }
 }

/**
 * @brief 归还控件自身持有的资源（不动 XObject 基类身份）。
 * @details 拆自原 VXWidget_deinit 的前半段，供两个调用点共用：
 *          - VXWidget_deinit（真析构）：随后再交 XObject 基类析构
 *            （子树/父登记/信号槽）并归还区域缓冲；
 *          - VXWidget_move（move 赋值）：目标对象**不**析构，本函数返回后
 *            由调用方复位析构闸并覆盖状态。
 *          拆分的依据是本源既有 move 契约（XBarSet.c:221 注释
 *          「XObject 的信号槽与 m_was_deleted 状态须保持存活」）：
 *          move 只替换控件级状态，目标的父子链/信号槽/线程亲和属于
 *          对象身份，不得随 move 拆除。
 */
static void VXWidget_releaseResources(XWidget* self)
{
    if (!self) return;
    /* 【析构入口闸 2026-11-06】先置 m_deiniting：本函数随后会向父控件标脏
     * （XWidget_updateRect）、销毁桥接窗（destroyWindow 链）等，这些动作
     * 都可能触发一次重绘请求 → XWidget_postPaintEvent。
     * 置位后 XWidget_postPaintEvent 见位即早退，析构链内零 PAINT 投递
     * （历史上这条闸还兼防「回填重绘补投表」导致定时器到期持已释放指针
     * 解引用；补投表已于 2026-11-08 随全局帧节拍闸一并移除，本闸保留，
     * 因为它防的 PAINT 投递本身在析构链内同样无意义）。 */
    self->m_deiniting = 1;
    /* [Qt 对齐 2026-10-31 ~QWidget → setDirtyOpaqueRegion
     * （qwidget.cpp:1510 + 1974-1998）] 控件销毁时作废其在**父控件**上
     * 占据的像素：Qt 在析构里把自身及父链的 dirtyOpaqueChildren 置脏，
     * 父控件重绘时不再认为那块区域是不透明子件的覆盖区，从而擦除残留。
     * 本框架此前**完全缺失**这条链——动态控件（demo 测试菜单翻层时旧
     * 按钮 deleteLater）销毁后，父容器不会重绘其占位区域，旧按钮像素永久
     * 停留在屏上：根层 10 个按钮切到子层 5 个后，底部 5 个旧按钮残影不
     * 消失，只有失焦/切页触发整窗重绘才被带走（2026-10-31 用户实测截图）。
     * 失效口径与 hide 分支同款（XWidget_setVisible 的 hide：
     * XWidget_updateRect(parent, &rect)）：m_windowRect 是控件在父坐标下
     * 的矩形。必须在摘父链**之前**取父指针与本控件矩形——析构链后续
     * （destroyWindow/removeChild）会���它们清掉。顶层（m_isWindow）不走：
     * 其像素由窗口系统回收（Qt 同为 isWindow() 早退）。 */
    if (!self->m_isWindow && XWidget_isVisible(self)) {
        XWidget* dparent = XWidget_parentWidget(self);
        if (dparent && XWidget_isVisible(dparent)) {
            XRect drect = self->m_windowRect;
            XWidget_updateRect(dparent, &drect);
        }
    }
    /* 待激活焦点靶登记摘项（登记非空即活对象纪律，同焦点/抓取靶）：
       控件可先于其窗口激活消亡，不摘项则登记表留悬垂 top/target 指针，
       后续激活上报兑现即 UAF。未登记控件线性扫无命中即返，零开销。 */
    xwidget_pendingFocusRemove(self);
#if XWIDGET_ON && XWINDOW_ON && XSTYLE_ON && XWINDOWEVENT_ON
    /* 装饰注册表摘项（键=本控件指针，见 XWindowDecoration_Protected.h）：
       控件可先于其桥接窗口消亡（直接 delete/deferred 删除序），不摘项
       则注册表残留悬垂 m_top，后续任意窗口注销扫表即 UAF（ASan：回归
       套件默认 CSD 下实测）。未登记控件线性扫无命中即返，零开销。 */
    XWindowDecoration_notifyTopDestroyed(self);
#endif
    XWidget_unlinkFocusChain(self);
    XFocusProxy_cleanupFor(self);
#if XLAYOUT_ON
    /* 【二轮对齐 2026-11-06】TakeFor 移出 m_layout 门：接管残账在任何
     * 路径下都不得随控件析构存留。原实现门控在 m_layout 非空上——布局
     * 曾被绕过 setLayout 的路径摘挂（m_layout 已 NULL）时 TakeFor 永不
     * 执行，登记表留 (控件,已释放布局) 悬垂项；布局地址复用后，后续
     * 控件析构的 owned == m_layout 等式可被撞满足 → XClassDelete 误删
     * 借用布局（双删）。摘账无条件执行；释放仍要求 m_layout 作等式
     * 见证（无见证不删，防地址复用误删）——对标 Qt 布局所有权随控件
     * 的口径（qwidget.cpp:10284/10322 `l->setParent(this)` 的释放端）。 */
    {
        XLayout* owned = xwidget_ownedLayoutTakeFor(self);
        if (self->m_layout) {
            /* _ref 接管的布局随控件析构释放（behavior_diff#78 契约落地；
             * 借用布局仅摘挂，所有权仍归调用方）。等式见证 mounted 须在
             * detach **前**捕获——XLayout_detachWidget 会反向清宿主
             * m_layout 槽位，detach 后再读 self->m_layout 恒为 NULL。 */
            XLayout* mounted = self->m_layout;
            XLayout_detachWidget(mounted);
            if (owned && owned == mounted)
                XClassDelete((XClass*)owned);
            /* owned != mounted：残账已由 TakeFor 摘净，无 m_layout 见证
             * 不释放（防地址复用误删），布局所有权仍归调用方。 */
            self->m_layout = NULL;
        }
    }
#endif /* XLAYOUT_ON */
    /* 应用模态门摘除（与下方焦点/抓取/悬停靶「登记非空即活对象」同一
       纪律）：门可指向本控件或其子树（open 的对话框即顶层），而
       destroyWindow→桥接窗 deinit→removeWindow 的 lastWindowClosed
       退出策略会经 XDialog_done 重入门内垂死对话框（done→close→
       setVisible 摸回半析构桥接窗）。析构先摘门，兜底永不指向垂死
       控件。须在 destroyWindow 之前完成，摘门在 destroyWindow 内部
       已来不及。 */
    if (g_applicationModalWidget &&
        (g_applicationModalWidget == self ||
         XWidget_isAncestorOf(self, g_applicationModalWidget)))
        XWidget_setApplicationModalWidget(NULL);
    /* WindowModal 在册表同步摘除（与上方应用模态门同一析构纪律）。 */
    xwidget_windowModalUnregister(self);
    /* [析构顺序根修] 先失焦/摘输入登记，再毁窗口——对标 Qt 6.8.3
     * QWidget 析构（qwidget.cpp:1505 clearFocus 在 :1568 destroy 之前，
     * destroy 内 :12550 deactivateWidgetCleanup）：clearFocusBase 派发
     * FOCUS_OUT → 默认 focusOutEvent 调 update() → 后备存储按其借用的
     * m_window 取窗口。若先 destroyWindow 释放 XWindow，失焦更新即读
     * 已释放窗口（UAF，ASan 实测：XBackingStore→XWindow m_data）。
     * 详见下方原 deactivateWidgetCleanup 收口注释（两路径共用同一清单）。 */
    XWidget_deactivateInputRegistrations(self);
    /* 析构路径：窗口结构体同步归还（defer=false）。 */
    XWidget_destroyWindow(self, false);
#if XAPPLICATION_ON && XGUIAPPLICATION_ON
    /* [2026-11-01 悬垂指针根修] 无条件摘顶层登记表（unregister 入口
       幂等：查表命中才摘，未登记者空转）。
       原守卫 `if (self->m_isWindow)` 会漏摘：XClassMove 的源对象在
       move 后字段被 memset 归零（含 m_isWindow，见 VXWidget_move 末段
       「源对象归零字段」），其析构时 m_isWindow 已为 0 → 顶层登记仍留
       在表里 → 控件释放后任何遍历该表的路径都踩悬垂指针（实测 ASan：
       heap-use-after-free @xpa_registerWidgetTree —— 无障碍驱动
       registerAllWidgets 遍历顶层控件树；XApplication_widgetAt / 调色板
       广播同源）。 */
    XApplication_unregisterTopLevelWidget(self);
#endif
#if XWINDOW_ON && XACCESSIBLE_ON
    XPlatformAccessibility_notifyWidget(XAccessibleEvent_ObjectDestroyed, self);
    if (self->m_accessible) {
        XClassDelete(self->m_accessible);
        self->m_accessible = NULL;
    }
#endif
    if (XObject_parent((XObject*)self))
        XObject_setParent((XObject*)self, NULL);
    /* [析构路径统一收口 2026-10-25] 对标 Qt 6.8.3 QWidget::destroy()
     * （qwidget.cpp:12550）经 deactivateWidgetCleanup 清 qt_button_down
     * 与各抓取登记：隐藏/析构两路径共用 xwidget_deactivateWidgetCleanup，
     * 清单恒等（此前两份手工清单漂移，g_buttonDownWidget 析构侧漏清，
     * 按住状态下销毁控件后下一记 MOVE/RELEASE 派发到野指针——
     * XWidget_accumulateOffset 读 self+0x90 访问违例，GPU 变体回归
     * cdb 实抓崩溃栈；XColorDialog/XFileDialog/XInputDialog 的
     * detachInputRecursive 先隐藏后删属逐案变通，本处为根修）。
     * [2026-12-11 UAF 根修] 该调用已前移到 destroyWindow 之前（见上方
     * 析构顺序根修注）：此处不再重复调用，其余逐项自清保持原位。 */
    /* 触摸长按序列析构自清（登记非空即活对象纪律）：本控件若是在按
       序列的真实顶层（m_top；定时器宿主恒为模块内部专用静态宿主对象
       xwidget_touchTimerHost，永不析构），同步撤表并复位手势单序列状
       态，防到期触发打在垂死对象上。 */
    if (g_touchGesture.m_top == self)
        xwidget_touchGestureReset();
    /* 销毁路径全表遍历摘除该控件全部触点抓取表项（per-id 表；多触点
       抓取同一控件时旧单指针比较会漏摘其余表项）。 */
    xwidget_touchGrabRemoveWidget(self);
    if (g_keyboardGrabWidget == self)
        g_keyboardGrabWidget = NULL;
#if XWINDOWSYSTEMINTERFACE_ON && XWINDOW_ON && XWINDOWEVENT_ON
    /* 悬停合成器登记靶析构自清位（第八轮 R1 悬停收口；与上方焦点/抓取
       清位同纪律）：本控件若是合成器登记靶，失放前同步置空，保证
       WSI 侧「登记非空即活对象」不变量（XWindowSystemInterface.c
       xwsi_hoverTargetAlive 冷会话回退据此信任登记）。 */
    XWindowSystemInterface_clearHoverTarget(self);
#endif
    XWidget_freeString(&self->m_toolTip);
    XWidget_freeString(&self->m_windowTitle);
    XWidget_freeString(&self->m_windowTitleDerived);
    XWidget_freeString(&self->m_windowIconText);
    XWidget_freeString(&self->m_windowFilePath);
    XWidget_freeString(&self->m_statusTip);
    XWidget_freeString(&self->m_whatsThis);
    XWidget_freeString(&self->m_accessibleName);
    XWidget_freeString(&self->m_accessibleDescription);
    XWidget_freeString(&self->m_windowRole);
    XWidget_freeString(&self->m_styleSheet);
    /* QSS 控件身份规则表块归还（块内规则指针为样式侧借用、不通知样式；
     * 块仅在本控件的绘制查询中被样式侧消费，析构后无人再触及）。 */
    if (self->m_sssStyleCache) {
        XFree_System(self->m_sssStyleCache);
        self->m_sssStyleCache = NULL;
    }
#if XCURSOR_ON
    if (self->m_cursor) {
        XClassDelete((XClass*)self->m_cursor);
        self->m_cursor = NULL;
    }
#endif /* XCURSOR_ON */
    XClassDeinit(&self->m_font);
    XClassDeinit(&self->m_icon);
#if XPALETTE_ON
    /* 惰性调色板槽位归还（Qt 同模型：仅显式 setPalette 过的控件有分配）。 */
    if (self->m_palette) {
        XFree_System(self->m_palette);
        self->m_palette = NULL;
    }
#endif /* XPALETTE_ON */
#if XGESTURE_ON
    /* 手势识别器订阅表析构自清：容器持有识别器指针（借用，不拥有），但
     * 识别器内的目标引用指向本控件——析构须先解绑再归还容器，否则识别器
     * 仍指向垂死控件（后续手势投递命中野指针）。 */
    if (self->m_gestureRecognizers) {
        size_t i;
        size_t n = XVector_size(self->m_gestureRecognizers);
        for (i = 0; i < n; ++i) {
            XGestureRecognizer* rec =
                XVector_At_Base(self->m_gestureRecognizers, (int64_t)i,
                                XGestureRecognizer*);
            if (rec && XGestureRecognizer_target(rec) == (XObject*)self)
                XGestureRecognizer_setTarget(rec, NULL);
        }
        XClassDelete(self->m_gestureRecognizers);
        self->m_gestureRecognizers = NULL;
    }
#endif /* XGESTURE_ON */
    /* 动作列表容器析构自清：容器持有动作指针（借用，不拥有——Qt 语义
     * QWidget 不拥有 addAction 加入的动作），只归还容器本身。
     * [Qt 对齐补实现 2026-10-30] 容器为惰性创建，若不释放则每个用过
     * 动作列表的控件都泄漏一个 XVector。 */
    if (self->m_actions) {
        size_t i;
        size_t n = XVector_size(self->m_actions);
        /* 析构/move 归还本控件展示的每个动作的关联登记（对标 QWidget
           析构经 removeAction 逐条 associatedObjects.removeAll）：漏归还
           会让动作被永久误判「仍被展示」，拥有者 XMenu_clear 永不销毁
           该动作。move 路径同样归还目标旧动作——源控件 m_actions 不在
           VXWidget_move 的转移列表内，仍由源自己的析构归还，不会双减。 */
        for (i = 0; i < n; ++i) {
            XAction* action = XVector_At_Base(self->m_actions, (int64_t)i,
                                              XAction*);
            XAction_removeAssociatedObject(action);
        }
        XClassDelete(self->m_actions);
        self->m_actions = NULL;
    }
    /* 显式区域设置名称（本控件拥有，深拷贝）：不释放则泄漏一个 XString。
     * [Qt 对齐补实现 2026-10-30] */
    if (self->m_locale) {
        /* [2026-11-22 泄漏根修] XString_create_copy 分配**堆壳** ⇒ 必须
         * XClassDelete；此前误用 XClassDeinit（只反初始化内容）⇒ 每控件/
         * 每次换值漏一个 XString 外壳。 */
        XClassDelete((XClass*)self->m_locale);
        self->m_locale = NULL;
    }
    self->m_localeSet = 0;
    XWidget_freeContentCache(self);
    xwidget_staticLayerFree(self);
#if XBACKINGSTORE_ON && XPLATFORMBACKINGSTORE_ON && XPLATFORMINTEGRATION_ON
    if (self->m_backingStore) {
        XClassDelete(self->m_backingStore);
        self->m_backingStore = NULL;
    }
#endif /* XBACKINGSTORE_ON && XPLATFORMBACKINGSTORE_ON && XPLATFORMINTEGRATION_ON */
    if (self->m_graphicsEffect) {
        /* 先断源再删（对照 Qt `QGraphicsEffect::~QGraphicsEffect →
         * setGraphicsEffectSource(nullptr)`）：效果 Deinit 槽会反查
         * m_source 做控件侧 detach（直删效果时用），控件自己析构时那一步
         * 既无意义又会在半拆控件上标脏（后备存储已释放）。
         * [P0-14 登记] 本路径**不**发射 SourceDetached（有意偏差）：
         *   Qt 的 ~QGraphicsEffect → setGraphicsEffectSource(nullptr) 会发
         *   SourceDetached，但那是"效果自己析构"；这里是控件析构带走效果，
         *   此刻控件已在半拆状态（后备存储/子链已释放），回调进用户槽再
         *   标脏会重入半拆控件。换装/置 NULL 与"被第二控件夺走"两条
         *   活路径已按 Qt 补发（见 XWidget_setGraphicsEffect）。 */
        XGraphicsEffect* effect = self->m_graphicsEffect;
        self->m_graphicsEffect = NULL;
        XGraphicsEffect_setSource(effect, NULL);
        XClassDelete(effect);
    }
#if XGUI_CUSTOM_TITLEBAR_ON
    if (self->m_titleBarWidget) {
        /* 控件级标题条为借用槽（头文件契约：释放责任归创建方）：析构
         * 级联删子前先摘除父链归还创建方，再清槽位指针（与
         * XDockWidget 析构解挂同口径；基类级联会删除全部子控件，
         * XObject.c VXObject_deinit）。 */
        if (XWidget_parentWidget(self->m_titleBarWidget) == self)
            XWidget_setParent(self->m_titleBarWidget, NULL, 0);
        self->m_titleBarWidget = NULL;
    }
#endif /* XGUI_CUSTOM_TITLEBAR_ON */
}

/** @brief 归还脏区/静态内容/蒙版/可见区缓存等区域缓冲（两者皆置回空区域）。 */
static void xwidget_releaseRegions(XWidget* self)
{
    if (!self) return;
    XRegion_deinit(&self->m_dirty);
    XRegion_deinit(&self->m_staticContents);
    XRegion_deinit(&self->m_staticLayerDirtyRegion);
    XRegion_deinit(&self->m_mask);
    XRegion_deinit(&self->m_visibleRegionCache);
    XRegion_deinit(&self->m_childrenRegionCache);
}

/** @brief 析构：归控件级资源 → XObject 基类（子树/父登记/信号槽）→ 区域缓冲。 */
static void VXWidget_deinit(XWidget* self)
{
#if XPAINTER_PATH_ON
    XGraphicsProxyWidget* proxy;
#endif
    if (!self) return;
    /* 场景图代理自愈（2026-11-23）：控件先于代理析构时，清掉代理侧对
     * 本控件的悬空引用（否则代理 widget() 返回野指针）。取回指发生在
     * 任何资源释放之前——此刻动态属性表还完好；只清代理侧，不删控件、不
     * 回写本控件（正在析构）。代理主动解除/自身析构路径会先清回指，届时
     * 本查询返回 NULL，零额外开销。 */
#if XPAINTER_PATH_ON
    proxy = XWidget_graphicsProxyWidget(self);
    if (proxy) XGraphicsProxyWidget_widgetDestroyed(proxy, self);
#endif
    VXWidget_releaseResources(self);
    XClass_Deinit_Parent(XObject, (XObject*)self);
    /* [泄漏修复] 脏区/静态内容/蒙版区域的后释放必须晚于 destroyed 信号：
     * 父链析构会发射 destroyed，槽内（如键盘 closePopup、工具按钮
     * actionDestroyed）触发的 XWidget_update 会向已析构的顶层 m_dirty
     * 重新 region_reserve 出新缓冲；若区域先于此释放，这些缓冲将无人
     * 回收（ASan 实测每次 64B 定洩）。放在父链析构之后可兜底回收。 */
    xwidget_releaseRegions(self);
}

/** @brief 深拷贝控件布局与外观字段；不复制 XObject 基类/父链/窗口句柄/后备存储。 */
static void VXWidget_copy(XWidget* self, const XWidget* other)
{
    if (!self || !other || self == other) return;
    if (XClassIsVtableNull(self)) XWidget_init(self, NULL, 0);
    /* 释放目标已有字符串、字体和缓存；区域对象由 XRegion_copy 复用容量。 */
    XFocusProxy_unregisterOwner(self);
    self->m_focusProxy = NULL;
    /* 拷贝不继承目标对象的平台资源；目标若已创建过资源，必须先销毁，
       否则下面置 NULL 会泄漏原生窗口、后备存储和无障碍对象。 */
    /* 运行期路径：控件可处于自身事件/信号发射帧，窗口结构体延迟回收
       （defer=true），同步删 UAF（对标 Qt deleteLater 语义）。 */
    XWidget_destroyWindow(self, true);
#if XBACKINGSTORE_ON && XPLATFORMBACKINGSTORE_ON && XPLATFORMINTEGRATION_ON
    if (self->m_backingStore) {
        XClassDelete(self->m_backingStore);
        self->m_backingStore = NULL;
    }
#endif /* XBACKINGSTORE_ON && XPLATFORMBACKINGSTORE_ON && XPLATFORMINTEGRATION_ON */
#if XWINDOW_ON && XACCESSIBLE_ON
    if (self->m_accessible) {
        XClassDelete(self->m_accessible);
        self->m_accessible = NULL;
    }
#endif /* XWINDOW_ON && XACCESSIBLE_ON */
#if XLAYOUT_ON
    if (self->m_layout) {
        /* 【二轮对齐 2026-11-06】拷贝不继承布局（下方字段段 m_layout 不
         * 复制），目标此前 setLayout_ref 接管的布局须先摘账再随覆盖释放
         * ——只摘挂不摘账则登记残项悬垂（布局地址复用后可与其新挂接
         * 布局撞等式 → XClassDelete 误删借用布局），只摘账不释放则接管
         * 布局泄漏。等式见证 mounted 须在 detach **前**捕获——
         * XLayout_detachWidget 会反向清宿主 m_layout 槽位。对标 Qt 布局
         * 所有权随控件口径（qwidget.cpp:10284/10322 `l->setParent(this)`）。 */
        XLayout* owned = xwidget_ownedLayoutTakeFor(self);
        XLayout* mounted = self->m_layout;
        XLayout_detachWidget(mounted);
        if (owned && owned == mounted)
            XClassDelete((XClass*)owned);
        self->m_layout = NULL;
    }
#endif /* XLAYOUT_ON */
    XWidget_freeString(&self->m_toolTip);
    XWidget_freeString(&self->m_windowTitle);
    XWidget_freeString(&self->m_windowTitleDerived);
    XWidget_freeString(&self->m_windowIconText);
    XWidget_freeString(&self->m_windowFilePath);
    XWidget_freeString(&self->m_statusTip);
    XWidget_freeString(&self->m_whatsThis);
    XWidget_freeString(&self->m_accessibleName);
    XWidget_freeString(&self->m_accessibleDescription);
    XWidget_freeString(&self->m_windowRole);
    XWidget_freeString(&self->m_styleSheet);
#if XCURSOR_ON
    if (self->m_cursor) {
        XClassDelete((XClass*)self->m_cursor);
        self->m_cursor = NULL;
    }
#endif /* XCURSOR_ON */
    self->m_cursor = NULL;
    /* 图形效果为控件独占资源：拷贝前释放自身效果，拷贝不继承效果
       （对标 Qt：QWidget 拷贝不复制 graphicsEffect）。断源在先的理由同
       析构路径（效果 Deinit 槽不再反查正在被覆盖的控件槽）。
       [P0-14 登记] 与析构路径同口径**不**发射 SourceDetached：拷贝语义
       下的效果重置不是"源主动脱离"，回调进用户槽会拿到正在被覆盖的目标
       控件状态（字段随后才逐个覆写），属半初始化重入。 */
    if (self->m_graphicsEffect) {
        XGraphicsEffect* effect = self->m_graphicsEffect;
        self->m_graphicsEffect = NULL;
        XGraphicsEffect_setSource(effect, NULL);
        XClassDelete(effect);
    }
    XWidget_freeContentCache(self);
    /* 复制字段（m_class 基类、m_windowHandle、m_backingStore 不复制）。 */
    self->m_windowFlags = other->m_windowFlags;
    self->m_attributes = other->m_attributes;
    self->m_focusPolicy = other->m_focusPolicy;
    self->m_contextMenuPolicy = other->m_contextMenuPolicy;
    self->m_layoutDirection = other->m_layoutDirection;
    self->m_isWindow = other->m_isWindow;
    self->m_isClosing = other->m_isClosing;
    self->m_inShow = other->m_inShow;
    self->m_inPaintEvent = other->m_inPaintEvent;
    self->m_visible = other->m_visible;
    self->m_explicitShow = other->m_explicitShow;
    self->m_enabled = other->m_enabled;
    self->m_updatesEnabled = other->m_updatesEnabled;
    self->m_autoFillBackground = other->m_autoFillBackground;
    self->m_paletteSet = other->m_paletteSet;
    /* 【二轮对齐 2026-11-06】字体/polish 状态位随值拷贝（此前独漏，仅
     * m_paletteSet 同步）：font() 父链解析以「显式 setFont」位为锚
     * （qwidget.cpp:4692-4711 口径），漏拷则拷贝件跳过已随下方
     * XClassCopy 转移的 m_font 直落父链/应用默认——语义错；m_polished
     * 漏拷则拷贝件重复吃 Polish 事件（ensurePolished 幂等锚，
     * qwidget.cpp:10209-10235）。 */
    self->m_fontSet = other->m_fontSet;
    self->m_polished = other->m_polished;
    self->m_mouseTracking = other->m_mouseTracking;
    self->m_tabletTracking = other->m_tabletTracking;
    self->m_acceptDrops = other->m_acceptDrops;
    self->m_windowRect = other->m_windowRect;
    self->m_contentsRect = other->m_contentsRect;
    self->m_contentsMargins = other->m_contentsMargins;
    self->m_backgroundRole = other->m_backgroundRole;
    self->m_foregroundRole = other->m_foregroundRole;
    self->m_minimumSize = other->m_minimumSize;
    self->m_maximumSize = other->m_maximumSize;
    self->m_baseSize = other->m_baseSize;
    self->m_sizeIncrement = other->m_sizeIncrement;
    self->m_sizeHint = other->m_sizeHint;
    self->m_minimumSizeHint = other->m_minimumSizeHint;
    self->m_heightForWidthHandler = other->m_heightForWidthHandler;
    self->m_heightForWidthUserData = other->m_heightForWidthUserData;
    self->m_focusNext = NULL;
    self->m_focusPrev = NULL;
    self->m_sizePolicy = other->m_sizePolicy;
    self->m_normalGeometry = other->m_normalGeometry;
    self->m_windowState = other->m_windowState;
    self->m_windowModality = other->m_windowModality;
    self->m_toolTipDuration = other->m_toolTipDuration;
    self->m_windowOpacity = other->m_windowOpacity;
    self->m_toolTip = XWidget_copyString(other->m_toolTip);
    self->m_windowTitle = XWidget_copyString(other->m_windowTitle);
    self->m_windowTitleDerived = XWidget_copyString(other->m_windowTitleDerived);
    self->m_windowIconText = XWidget_copyString(other->m_windowIconText);
    self->m_windowFilePath = XWidget_copyString(other->m_windowFilePath);
    self->m_statusTip = XWidget_copyString(other->m_statusTip);
    self->m_whatsThis = XWidget_copyString(other->m_whatsThis);
    self->m_accessibleName = XWidget_copyString(other->m_accessibleName);
    self->m_accessibleDescription = XWidget_copyString(other->m_accessibleDescription);
    self->m_windowRole = XWidget_copyString(other->m_windowRole);
    self->m_styleSheet = XWidget_copyString(other->m_styleSheet);
    /* QSS 控件身份规则表块：先释放自身旧块，不继承源块（样式实例/代
     * 次按目标控件身份重填，防跨样式悬垂）——拷贝件懒重建。 */
    if (self->m_sssStyleCache) {
        XFree_System(self->m_sssStyleCache);
        self->m_sssStyleCache = NULL;
    }
    self->m_inputMethodHints = other->m_inputMethodHints;
    /* [fxhints 2026-11-17] 控件级渲染提示是值语义状态，拷贝件逐位继承。 */
    self->m_paintHints = other->m_paintHints;
    /* 惰性调色板拷贝：源有自定义调色板才深拷贝，否则保持 NULL 回落全局
       （copy 构造路径 self 恒 NULL 起步，store 内自管分配；XPALETTE_OFF
       时 helper 整体裁剪、槽位随指针拷贝恒 NULL）。 */
    xwidget_paletteStore(self, other->m_palette);
    XClassCopy(&self->m_font, &other->m_font);
    XClassCopy(&self->m_icon, &other->m_icon);
#if XCURSOR_ON
    if (other->m_cursor) {
        self->m_cursor = XCursor_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
        if (self->m_cursor)
            XClassCopy(self->m_cursor, other->m_cursor);
    }
#endif /* XCURSOR_ON */
    XRegion_copy(&other->m_dirty, &self->m_dirty);
    XRegion_copy(&other->m_staticContents, &self->m_staticContents);
    XRegion_copy(&other->m_mask, &self->m_mask);
    XRegion_copy(&other->m_visibleRegionCache, &self->m_visibleRegionCache);
    XRegion_copy(&other->m_childrenRegionCache, &self->m_childrenRegionCache);
    /* 窗口句柄与后备存储一律置空（拷贝构造不清平台资源）。 */
    self->m_windowHandle = NULL;
    self->m_backingStore = NULL;
#if XGUI_CUSTOM_TITLEBAR_ON
    /* 控件树不可随值拷贝：标题条为借用槽位，置空不复制借用指针。 */
    self->m_titleBarWidget = NULL;
#endif /* XGUI_CUSTOM_TITLEBAR_ON */
    self->m_contentCache = NULL;
    self->m_contentCacheDirty = true;
    /* 子树静态层不随值拷贝：层画布是派生缓存（源控件的子树几何/内容在
       新对象上未必成立），新对象从「未启用/待重建」起步。 */
    self->m_staticLayer = NULL;
    self->m_staticLayerEnabled = false;
    self->m_staticLayerDirty = true;
    self->m_staticLayerBuilding = false;
    XRegion_init(&self->m_staticLayerDirtyRegion);
#if XWINDOW_ON && XACCESSIBLE_ON
    if (!self->m_accessible)
        self->m_accessible = XAccessible_createForWidget(self);
#endif
#if XLAYOUT_ON
    /* 布局为借用指针，不随控件拷贝（对标 Qt：布局对象独立拥有）。 */
    self->m_layout = NULL;
#endif /* XLAYOUT_ON */
}

/** @brief 移动语义：先释放目标资源，再转移源拥有指针（源归零）。 */
static void VXWidget_move(XWidget* self, XWidget* other)
{
    bool wasWindow = false;
    if (!self || !other || self == other) return;
    if (XClassIsVtableNull(self)) XWidget_init(self, NULL, 0);
    /* 源控件此刻的顶层身份（move 会把 m_isWindow 转移给目标并把源归零，
       故须在归零前留存：顶层表的登记项要随之转移，见函数末尾）。 */
    wasWindow = other->m_isWindow;
    /* move 赋值只替换**控件级**状态：目标的 XObject 身份（父子链、信号槽、
       对象名、线程亲和）必须保持存活——本源既有 move 契约（XBarSet.c:221
       「XObject 的信号槽与 m_was_deleted 状态须保持存活」）。
       此前此处调 VXWidget_deinit 走完整 XObject 基类析构，留下三个目标侧
       缺陷：① 目标被标记 m_was_deleted，move 之后重建的对象级资源
       （XLabel_move 的 label_connectTextControl 会重新接出一个 XSignalSlot）
       在最终析构时被 VXObject_deinit 的早退闸整段跳过 ⇒ 每次 move 泄漏
       448 字节（XPerformanceOverlay.defaultsAndValueSemantics 实测）；
       ② m_deiniting 被永久置位 ⇒ XWidget_postPaintEvent 对目标永久早退，
       移入的控件再也画不出来；③ m_threadData 被清空 ⇒ 目标收不到任何
       posted 事件（deleteLater/定时器/元调用静默丢弃）。
       故只归还控件级资源（含区域缓冲），不拆基类身份。 */
    VXWidget_releaseResources(self);
    self->m_deiniting = 0; /* move 后目标仍是活控件：析构入口闸复位 */
    xwidget_releaseRegions(self);
    /* 拥有指针转移 */
    self->m_toolTip = other->m_toolTip;         other->m_toolTip = NULL;
    self->m_windowTitle = other->m_windowTitle; other->m_windowTitle = NULL;
    self->m_windowTitleDerived = other->m_windowTitleDerived;
    other->m_windowTitleDerived = NULL;
    self->m_windowIconText = other->m_windowIconText; other->m_windowIconText = NULL;
    self->m_windowFilePath = other->m_windowFilePath; other->m_windowFilePath = NULL;
    self->m_statusTip = other->m_statusTip;       other->m_statusTip = NULL;
    self->m_whatsThis = other->m_whatsThis;       other->m_whatsThis = NULL;
    self->m_accessibleName = other->m_accessibleName; other->m_accessibleName = NULL;
    self->m_accessibleDescription = other->m_accessibleDescription; other->m_accessibleDescription = NULL;
    self->m_windowRole = other->m_windowRole;     other->m_windowRole = NULL;
    self->m_styleSheet = other->m_styleSheet;     other->m_styleSheet = NULL;
    /* QSS 控件身份规则表块所有权转移（目标旧块已在上方
     * VXWidget_releaseResources 归还；键=(样式,代次,类) 与控件身份解耦、
     * 随块平移仍有效）。 */
    self->m_sssStyleCache = other->m_sssStyleCache;
    other->m_sssStyleCache = NULL;
    self->m_inputMethodHints = other->m_inputMethodHints; other->m_inputMethodHints = 0;
    /* [fxhints 2026-11-17] 渲染提示随"控件级状态整体转移"（move 语义）；源
       归零后其绘制回到缺省 TextAntialiasing。 */
    self->m_paintHints = other->m_paintHints; other->m_paintHints = 0u;
    XFocusProxy_unregisterOwner(other);
    self->m_focusProxy = other->m_focusProxy; other->m_focusProxy = NULL;
    XFocusProxy_register(self);
#if XCURSOR_ON
    self->m_cursor = other->m_cursor;           other->m_cursor = NULL;
#endif /* XCURSOR_ON */
    self->m_graphicsEffect = other->m_graphicsEffect;
    other->m_graphicsEffect = NULL;
    /* 移动后效果源必须改绑到目标控件：否则 source() 仍指旧控件，
       其 update()/boundingRect() 会把脏区标到源身上（源可能已析构）。 */
    if (self->m_graphicsEffect)
        XGraphicsEffect_setSource(self->m_graphicsEffect, self);
    self->m_windowHandle = other->m_windowHandle; other->m_windowHandle = NULL;
    self->m_backingStore = other->m_backingStore; other->m_backingStore = NULL;
    self->m_contentCache = other->m_contentCache;
    other->m_contentCache = NULL;
    self->m_contentCacheDirty = other->m_contentCacheDirty;
    other->m_contentCacheDirty = true;
    /* 静态层随移动转移所有权（预算记账不重复计；源回到未启用/待重建）。 */
    self->m_staticLayer = other->m_staticLayer;
    other->m_staticLayer = NULL;
    self->m_staticLayerEnabled = other->m_staticLayerEnabled;
    other->m_staticLayerEnabled = false;
    self->m_staticLayerDirty = other->m_staticLayerDirty;
    other->m_staticLayerDirty = true;
    self->m_staticLayerBuilding = false;
    other->m_staticLayerBuilding = false;
    /* 局部失效区域随层平移（源归零为空区域）。 */
    self->m_staticLayerDirtyRegion = other->m_staticLayerDirtyRegion;
    XRegion_init(&other->m_staticLayerDirtyRegion);
#if XWINDOW_ON && XACCESSIBLE_ON
    self->m_accessible = XAccessible_createForWidget(self);
    if (other->m_accessible) {
        XClassDelete(other->m_accessible);
        other->m_accessible = NULL;
    }
#endif
    XClassMove(&self->m_icon, &other->m_icon);
    XClassMove(&self->m_font, &other->m_font);
#if XLAYOUT_ON
    /* 布局为借用指针：转移挂接并把布局反向引用改指目标控件。
     * 【二轮对齐 2026-11-06】_ref 接管登记随挂接同步转移：先摘源控件
     * 名下账目（TakeFor；目标旧接管布局已随上方 VXWidget_releaseResources
     * 归还），
     * 确为转移中的布局则改记 (目标, 布局)——否则目标析构 TakeFor 落空
     * → 接管布局泄漏；源控件析构携旧账 → 登记表留悬垂项（地址复用后
     * 可误删借用布局）。对标 Qt 布局所有权随控件口径
     * （qwidget.cpp:10284/10322 `l->setParent(this)`）。 */
    {
        XLayout* ownedLayout = xwidget_ownedLayoutTakeFor(other);
        self->m_layout = other->m_layout;
        if (self->m_layout) {
            self->m_layout->m_parentWidget = self;
            other->m_layout = NULL;
        }
        if (ownedLayout && ownedLayout == self->m_layout)
            xwidget_ownedLayoutRegister(self, self->m_layout);
    }
#endif /* XLAYOUT_ON */
    self->m_dirty = other->m_dirty;
    XRegion_init(&other->m_dirty);
    self->m_staticContents = other->m_staticContents;
    XRegion_init(&other->m_staticContents);
    self->m_mask = other->m_mask;
    XRegion_init(&other->m_mask);
    self->m_visibleRegionCache = other->m_visibleRegionCache;
    XRegion_init(&other->m_visibleRegionCache);
    self->m_childrenRegionCache = other->m_childrenRegionCache;
    XRegion_init(&other->m_childrenRegionCache);
    /* 普通值字段整体转移 */
    self->m_windowFlags = other->m_windowFlags;
    self->m_attributes = other->m_attributes;
    self->m_focusPolicy = other->m_focusPolicy;
    self->m_focusNext = NULL;
    self->m_focusPrev = NULL;
    self->m_contextMenuPolicy = other->m_contextMenuPolicy;
    self->m_layoutDirection = other->m_layoutDirection;
    self->m_isWindow = other->m_isWindow;
    self->m_isClosing = other->m_isClosing;
    self->m_inShow = other->m_inShow;
    self->m_inPaintEvent = other->m_inPaintEvent;
    self->m_visible = other->m_visible;
    self->m_explicitShow = other->m_explicitShow;
    self->m_enabled = other->m_enabled;
    self->m_updatesEnabled = other->m_updatesEnabled;
    self->m_autoFillBackground = other->m_autoFillBackground;
    self->m_paletteSet = other->m_paletteSet;
    /* 【二轮对齐 2026-11-06】字体/polish 状态位随值转移（源侧由下方整体
     * XMemset 归零，与 m_paletteSet 同款）：font() 父链解析以「显式
     * setFont」位为锚（qwidget.cpp:4692-4711 口径），漏转则新控件跳过
     * 已转移的 m_font 直落父链/应用默认——语义错；m_polished 漏转则
     * 新控件重复吃 Polish 事件（ensurePolished 幂等锚，
     * qwidget.cpp:10209-10235）。 */
    self->m_fontSet = other->m_fontSet;
    self->m_polished = other->m_polished;
    self->m_mouseTracking = other->m_mouseTracking;
    self->m_tabletTracking = other->m_tabletTracking;
    self->m_acceptDrops = other->m_acceptDrops;
    self->m_windowRect = other->m_windowRect;
    self->m_contentsRect = other->m_contentsRect;
    self->m_contentsMargins = other->m_contentsMargins;
    self->m_backgroundRole = other->m_backgroundRole;
    self->m_foregroundRole = other->m_foregroundRole;
    self->m_minimumSize = other->m_minimumSize;
    self->m_maximumSize = other->m_maximumSize;
    self->m_baseSize = other->m_baseSize;
    self->m_sizeIncrement = other->m_sizeIncrement;
    self->m_sizeHint = other->m_sizeHint;
    self->m_minimumSizeHint = other->m_minimumSizeHint;
    self->m_heightForWidthHandler = other->m_heightForWidthHandler;
    self->m_heightForWidthUserData = other->m_heightForWidthUserData;
    self->m_sizePolicy = other->m_sizePolicy;
    self->m_normalGeometry = other->m_normalGeometry;
    self->m_windowState = other->m_windowState;
    self->m_windowModality = other->m_windowModality;
    self->m_toolTipDuration = other->m_toolTipDuration;
    self->m_windowOpacity = other->m_windowOpacity;
#if XPALETTE_ON
    /* 惰性调色板 move：所有权转移（下方源对象 XMemset 归零槽位，
     * 不会双释放）；目标旧槽若有先归还。 */
    if (self->m_palette) {
        XFree_System(self->m_palette);
        self->m_palette = NULL;
    }
    self->m_palette = other->m_palette;
#else
    self->m_palette = other->m_palette;
#endif
    /* 基类/父链沿用目标；源对象归零字段 */
#if XGUI_CUSTOM_TITLEBAR_ON
    /* 控件树不可随值拷贝：标题条为借用槽位，两侧置空、不转移借用指针
     * （创建方保留条控件所有权；目标旧条已随上方 deinit 解挂归还）。 */
    self->m_titleBarWidget = NULL;
    other->m_titleBarWidget = NULL;
#endif /* XGUI_CUSTOM_TITLEBAR_ON */
    XMemset((char*)other + sizeof(XObject), 0, sizeof(XWidget) - sizeof(XObject));
    /* 上面的整体清零不能破坏嵌入式 XClass 对象的析构前提。移动后的
       源控件不再拥有资源，但仍必须能被 XClassDelete 安全销毁。 */
    XFont_init(&other->m_font);
    XIcon_init(&other->m_icon);
    other->m_windowFlags = 0;
    /* [2026-11-01 顶层表登记补齐] move 的语义是「状态整体转移到目标」：
       源控件的 m_isWindow 已被目标接管（上方 `self->m_isWindow =
       other->m_isWindow`），源控件归零后不再是顶层窗 ⇒ 必须把顶层表
       的登记也一并转移，否则：① 目标成为顶层窗却不在表里（调色板广播
       / widgetAt 漏掉它）；② 源控件的旧登记项仍指向它 → 其析构时虽已
       跳过注销（m_isWindow 已归零），表里仍留悬垂指针（顶层表遍历即
       踩 UAF —— 与「move 后源控件析构不注销」同源，见析构路径无条件
       注销的注释）。 */
#if XAPPLICATION_ON && XGUIAPPLICATION_ON
    if (wasWindow) {
        /* 源退出顶层表（其 m_isWindow 已被清零，注销入口按指针查表摘除） */
        XApplication_unregisterTopLevelWidget(other);
        /* 目标接管顶层身份：按目标自身状态登记（其 m_isWindow 此刻已
           等于源的值）。 */
        if (self->m_isWindow)
            XApplication_registerTopLevelWidget(self);
    }
#endif
}

/** @brief 控件事件总入口（EXObject_Event 重载槽，按事件类型分派）。 */
static bool VXWidget_event(XWidget* self, XEvent* event)
{
    XEventType type;
    if (!self || !event) return false;
    type = XEvent_type(event);
    /* QWidget::event 丢弃禁用控件的数位板、触摸、鼠标、键盘、滚轮及
     * 上下文菜单输入；返回 false 让上层派发器按现有传播规则继续处理。 */
    if (!XWidget_isEnabled(self)) {
        switch (type) {
        case XEVENT_TYPE_TABLET_PRESS:
        case XEVENT_TYPE_TABLET_RELEASE:
        case XEVENT_TYPE_TABLET_MOVE:
        case XEVENT_TYPE_MOUSE_BUTTON_PRESS:
        case XEVENT_TYPE_MOUSE_BUTTON_RELEASE:
        case XEVENT_TYPE_MOUSE_BUTTON_DBL_CLICK:
        case XEVENT_TYPE_MOUSE_MOVE:
        case XEVENT_TYPE_TOUCH_BEGIN:
        case XEVENT_TYPE_TOUCH_UPDATE:
        case XEVENT_TYPE_TOUCH_END:
        case XEVENT_TYPE_TOUCH_CANCEL:
        case XEVENT_TYPE_TOUCH_DRAG:
        case XEVENT_TYPE_WHEEL:
        case XEVENT_TYPE_KEY_PRESS:
        case XEVENT_TYPE_KEY_RELEASE:
        case XEVENT_TYPE_CONTEXT_MENU:
            return false;
        default:
            break;
        }
    }
    switch (type) {
    case XEVENT_TYPE_DYNAMIC_PROPERTY_CHANGE:
    {
        /* [2026-11-24 X2 收口] 运行期转发（对标 Qt 6.8 qwidget.cpp:9405-9406
         * QWidget::event 的 DynamicPropertyChange 分支：`if (windowHandle()
         * && !qstrncmp(propName, "_q_platform_", 12))
         * windowHandle()->setProperty(propName, property(propName));`）。
         * 建窗期由 xwidget_forwardPlatformPropertiesOnCreate 一次铺齐，本分支
         * 覆盖「已建窗后又改/删平台属性」的场景；非平台前缀不转发（区分度
         * 与 Qt 同）。Qt 在该分支末尾 Q_FALLTHROUGH 到 QObject::event ⇒
         * 本实现同样回退 XObject 默认 Event 并返回其结果（不能用 break：
         * switch 之后没有 return，会落到函数尾 → 返回未定义值）。 */
        const char* propName =
            XDynamicPropertyChangeEvent_propertyName(event);
        if (propName && xwidget_isPlatformPropertyName(propName) &&
            self->m_windowHandle)
            xwidget_forwardPlatformProperty(self,
                                            (XWindow*)self->m_windowHandle,
                                            propName);
        return XClass_Parent(XObject, EXObject_Event,
                             bool(*)(XObject*, XEvent*))((XObject*)self, event);
    }
    case XEVENT_TYPE_PAINT:
        XWidget_paintEvent_base(self, event);
        return true;
    case XEVENT_TYPE_RESIZE:
        XWidget_resizeEvent_base(self, event);
        /* 框架装饰顶层收口：任何来源的顶层几何变化（WM 拖边框/xdotool
         * windowsize 的 ConfigureNotify→XWidget_applyWindowGeometry、
         * 程序化 setGeometry→XWidget_recomputeGeometry、装饰自身拖拽
         * 改尺寸）都经本 RESIZE 唯一漏斗，槽派发之后同帧重钉标题条到
         * (0,0,新宽,条高) 并触发条重绘。m_isWindow 守卫：子控件 resize
         * 热路径单位测试即短路；条为子控件（m_isWindow=0），钉条触发
         * 的子级 RESIZE 再入本漏斗即被守卫短路，不递归；装饰层只许钉
         * 条，严禁对顶层反向 setGeometry（syncWindowGeometry→平台
         * ConfigureNotify 回环递归）。 */
        if (self->m_isWindow)
            XWindowDecoration_syncBarGeometry(self);
        return true;
    case XEVENT_TYPE_MOVE:
        XWidget_moveEvent_base(self, event);
        return true;
    case XEVENT_TYPE_CLOSE:
        XWidget_closeEvent_base(self, event);
        return true;
    case XEVENT_TYPE_FOCUS_IN:
        XWidget_focusInEvent_base(self, event);
        return true;
    case XEVENT_TYPE_FOCUS_OUT:
        XWidget_focusOutEvent_base(self, event);
        return true;
    case XEVENT_TYPE_ENTER:
        XWidget_attrSet(&self->m_attributes, XWidgetAttribute_UnderMouse,
                        true);
        XWidget_enterEvent_base(self, event);
        /* 悬停 → 工具提示链（对标 Qt：QEvent::Enter 触发 tooltip 计时，
         * 到期后 QToolTip::showText 弹出）。本实现无计时器，直接在进入
         * 时按控件的 toolTip + toolTipDuration 弹出（hover → XToolTip_
         * showText 链路此前零生产调用点）。 */
        {
            const XString* tip = XWidget_toolTip(self);
            if (tip && XString_size(tip) > 0) {
                XPoint global;
                XPoint origin;
                XRect anchor;
                origin.x = 0;
                origin.y = 0;
                global = XWidget_mapToGlobal(self, &origin);
                /* 锚定区域（设计口径 2026-11-07）：把控件全局区域经
                 * rect 传入，XToolTip 据此把提示定在控件上方（不再按
                 * 控件原点/鼠标点落位覆盖控件本身）；x/y 仍传全局原点，
                 * 兼容无 rect 的退化路径。 */
                anchor.x = global.x;
                anchor.y = global.y;
                anchor.width = XWidget_width(self);
                anchor.height = XWidget_height(self);
                XToolTip_showText(global.x, global.y, tip, (XWidget*)self,
                                  &anchor, XWidget_toolTipDuration(self));
            }
        }
        /* 悬停状态翻转触发重绘（对标 Qt hover 样式刷新）。对标 Qt
         * polish 的 WA_Hover 收口：仅声明悬停外观（XWidgetAttribute_
         * Hover，按钮族/输入族等样式 State_MouseOver 消费方）的控件
         * 才标脏——悬停合成器每次指针跨子控件边界都派发 ENTER/LEAVE，
         * 普通容器/对话框/无悬停样式的控件不得因此整体标脏（纯鼠标
         * 移动扫过消息框曾引发成片重绘闪烁）。 */
        if (XWidget_attrTest(&self->m_attributes, XWidgetAttribute_Hover))
            XWidget_update(self);
        return true;
    case XEVENT_TYPE_LEAVE:
        XWidget_attrSet(&self->m_attributes, XWidgetAttribute_UnderMouse,
                        false);
        XWidget_leaveEvent_base(self, event);
        if (XWidget_attrTest(&self->m_attributes, XWidgetAttribute_Hover))
            XWidget_update(self);
        return true;
    case XEVENT_TYPE_KEY_PRESS:
        XWidget_keyPressEvent_base(self, event);
        /* 对标 QWidget::event 的 Tab 焦点遍历：控件未处理的 Tab/
         * Shift+Tab（Backtab）交窗口级 focusNextPrevChild 移动焦点并
         * 消费。不以接收控件自身 focusPolicy 为门槛——Qt 中 Tab 遍历
         * 由所在顶层窗口决定去向（qwidget.cpp:6816 focusNextPrevChild
         * 沿父链上交），候选资格只看候选控件自身的 TabFocus 位；初始
         * 无任何焦点控件时由窗口级回退起点启动遍历（问题 #3）。
         * 派发顺序保持「keyPressEvent 优先、未接受才遍历」：编辑器
         * （XItemDelegate）与富文本链接导航在 keyPressEvent 消费 Tab
         * 提交/锚点移动，等价 Qt 的 focusNextPrevChild 重载/事件过滤器
         * 拦截位，先遍历会抢走其按键。 */
        if (!XEvent_isAccepted(event)) {
            XKeyEvent* ke = (XKeyEvent*)event;
            int key = (int)ke->m_key;
            int mods = (int)ke->m_modifiers;
            if ((key == (int)XKey_Tab || key == (int)XKey_Backtab) &&
                (mods & ~(int)XKeyboardModifier_ShiftModifier) == 0) {
                bool next = (key == (int)XKey_Tab) ==
                            ((mods & (int)XKeyboardModifier_ShiftModifier) == 0);
                /* 【批3 fix-verify#13 2026-11-06】Tab 键入口经虚表分派
                 * （Qt QWidget::event 的 focusNextPrevChild 是 virtual，
                 * qwidget.cpp:6816-6821 同口径）：此前直呼静态
                 * xwidget_focusNextPrevChild，子类覆写槽在 Tab 键路径
                 * 永不触发（契约断裂）。 */
                if (XWidget_focusNextPrevChild_base(self, next)) {
                    XEvent_accept(event);
                    return true;
                }
            }
        }
        /* 对标 QWidget::event 的 Shift+F1 帮助入口（qwidget.cpp:9029-9036）：
         * `!k->isAccepted() && (modifiers & Shift) && key == Key_F1` ⇒ 展示
         * 焦点控件的帮助文本并接受。框架的 XShortcut 不携带修饰位（§B12），
         * Qt 帮助动作的快捷键无法经既有快捷键表进入；本框架按台账 §B13
         * 验收①的口径把 Shift+F1 定义为**进入帮助模式**（随后点击控件
         * 显示浮层文本，Esc/点击别处关闭——由 XWhatsThis 的模式过滤器
         * 接管）。 */
        if (!XEvent_isAccepted(event)) {
            XKeyEvent* ke = (XKeyEvent*)event;
            if ((int)ke->m_key == (int)XKey_F1 &&
                ((int)ke->m_modifiers & (int)XKeyboardModifier_ShiftModifier) != 0 &&
                !XWhatsThis_inWhatsThisMode()) {
                XWhatsThis_enterWhatsThisMode();
                XEvent_accept(event);
                return true;
            }
        }
        /* 对标 QWidget::event：键盘虚槽返回后保留事件接受状态，由上层
           派发（XWidget_dispatchKeyEvent）按 accept/ignore 决定是否沿
           父链上抛。此前无条件 return true 抹平接受状态，ignore 的
           按键被当作已消费，父链传播无从发起（复扫 P1-1）。 */
        return XEvent_isAccepted(event);
    case XEVENT_TYPE_KEY_RELEASE:
        XWidget_keyReleaseEvent_base(self, event);
        /* 同 KEY_PRESS：保留接受状态供父链传播判定（复扫 P1-1）。 */
        return XEvent_isAccepted(event);
    case XEVENT_TYPE_INPUT_METHOD:
        XWidget_inputMethodEvent_base(self, event);
        return true;
    case XEVENT_TYPE_WHATS_THIS:
    case XEVENT_TYPE_QUERY_WHATS_THIS:
        /* 对标 QWidget::event 的 WhatsThis/QueryWhatsThis 分支
         * （qwidget.cpp:9332-9341）：控件自身 whatsThis 非空则
         * showText / 保持接受，为空则 ignore（QApplication::notify
         * 对帮助事件沿父链上抛，qapplication.cpp:2962-2986）。 */
        return XWhatsThis_handleWidgetEvent(self, event);
    case XEVENT_TYPE_CONTEXT_MENU:
        /* 对标 Qt 6.8（qwidget.cpp:9150-9173）：按 contextMenuPolicy 分派
         *   Prevent  → 抑制（不派发 contextMenuEvent）
         *   Default  → 走 contextMenuEvent 虚槽
         *   Custom   → 发射 customContextMenuRequested 信号
         *   Actions  → 用控件动作列表构造上下文菜单（无动作时回落
         *               default 分支忽略事件）
         *   其他     → 忽略事件
         * 此前 X 侧 m_contextMenuPolicy 只有存储、上下文菜单事件路径从不
         * 读该策略 → 四个策略全部不生效；customContextMenuRequested
         * 发射器存在却全仓零发射点。 */
        switch (self->m_contextMenuPolicy) {
        case XWidgetContextMenuPolicy_PreventContextMenu:
            break;
        case XWidgetContextMenuPolicy_DefaultContextMenu:
            XWidget_contextMenuEvent_base(self, event);
            break;
        case XWidgetContextMenuPolicy_CustomContextMenu:
            {
                XPoint local;
                const XContextMenuEvent* ctx = (const XContextMenuEvent*)event;
                local.x = ctx->m_position.x;
                local.y = ctx->m_position.y;
                XWidget_customContextMenuRequested_signal(self, &local);
            }
            break;
        case XWidgetContextMenuPolicy_ActionsContextMenu:
            if (self->m_actions && XVector_size(self->m_actions) > 0) {
                /* 动作菜单：交由菜单系统按动作列表弹出（XMenu 走既有
                 * 动作挂接路径）。此处派发信号由应用层消费（保持与 Qt
                 * 的 exec 语义等价的最小实现：菜单构造由应用负责）。 */
                XPoint local;
                const XContextMenuEvent* ctx = (const XContextMenuEvent*)event;
                local.x = ctx->m_position.x;
                local.y = ctx->m_position.y;
                XWidget_customContextMenuRequested_signal(self, &local);
            } else {
                XEvent_ignore(event);
            }
            break;
        default:
            XEvent_ignore(event);
            break;
        }
        return true;
    case XEVENT_TYPE_DRAG_ENTER:
        XWidget_dragEnterEvent_base(self, event);
        return true;
    case XEVENT_TYPE_DRAG_MOVE:
        XWidget_dragMoveEvent_base(self, event);
        return true;
    case XEVENT_TYPE_DRAG_LEAVE:
        XWidget_dragLeaveEvent_base(self, event);
        return true;
    case XEVENT_TYPE_DROP:
        XWidget_dropEvent_base(self, event);
        return true;
    case XEVENT_TYPE_MOUSE_BUTTON_PRESS:
        XWidget_mousePressEvent_base(self, event);
        return true;
    case XEVENT_TYPE_MOUSE_BUTTON_RELEASE:
        XWidget_mouseReleaseEvent_base(self, event);
        return true;
    case XEVENT_TYPE_MOUSE_BUTTON_DBL_CLICK:
        XWidget_mouseDoubleClickEvent_base(self, event);
        return true;
    case XEVENT_TYPE_MOUSE_MOVE:
        XWidget_mouseMoveEvent_base(self, event);
        return true;
    case XEVENT_TYPE_WHEEL:
        XWidget_wheelEvent_base(self, event);
        return true;
    case XEVENT_TYPE_TOUCH_BEGIN:
    case XEVENT_TYPE_TOUCH_UPDATE:
    case XEVENT_TYPE_TOUCH_END:
    case XEVENT_TYPE_TOUCH_CANCEL:
        /* 对标 QWidget::event 的 TouchBegin/Update/End → touchEvent 虚函数
           分派；accept 状态由槽设置，默认忽略以沿父链传播。 */
        XWidget_touchEvent_base(self, event);
        return true;
    case XEVENT_TYPE_TOUCH_DRAG:
        /* 触摸手势（XGui 扩展：单击/双击/长按通知 + 按住拖动判定）→
         * touchDragEvent 虚槽分派；accept 状态由槽设置（接受=控件认领
         * 该手势），默认忽略以沿父链传播——保留接受状态供父链传播判定。 */
        XWidget_touchDragEvent_base(self, event);
        return XEvent_isAccepted(event);
    case XEVENT_TYPE_GESTURE:
        /* 手势事件（对标 QWidget::event 的 QEvent::Gesture）：手势识别器
         * 识别成功后经事件循环投递，载荷 XGestureEvent（点按/长按/平移/
         * 缩放/轻扫/旋转/双击/甩动 + 手势状态序列）→ gestureEvent 虚槽
         * 分派；默认忽略→沿父链传播（未被消费的手势可上抛给父控件）。 */
        XWidget_gestureEvent_base(self, event);
        return XEvent_isAccepted(event);
    case XEVENT_TYPE_TABLET_PRESS:
    case XEVENT_TYPE_TABLET_RELEASE:
    case XEVENT_TYPE_TABLET_MOVE:
        /* 对标 QWidget::event 的 TabletPress/Release/Move → tabletEvent
           虚函数分派。 */
        XWidget_tabletEvent_base(self, event);
        return true;
    case XEVENT_TYPE_SHOW:
        XWidget_showEvent_base(self, event);
        return true;
    case XEVENT_TYPE_HIDE:
        XWidget_hideEvent_base(self, event);
        return true;
    case XEVENT_TYPE_LAYOUT_REQUEST:
        /* [LayoutRequest 2026-10-20 对齐 QLayout::widgetEvent（qlayout.cpp:
         * 548-551）] 布局失效收口/子控件显隐联动向**布局宿主**投递本事件，
         * 宿主可见时 activate 自身布局（整树失效+重解算+几何写回）；
         * 隐藏宿主跳过（Qt 同口径），待其 show 分支沿父链激活兜底。
         * [enabled 拦截 2026-10-31 对齐 qlayout.cpp:523 `if (!d->enabled
         * && type != ChildRemoved) return;`]：禁用布局不响应
         * LayoutRequest（Resize 路径由 XLayout_activate 的 enabled 早退
         * 同口径拦截）。 */
#if XLAYOUT_ON
        if (self->m_layout) {
            /* Qt QLayout::widgetEvent：宿主可见才 activate，隐藏即跳过
             * （不上抛——隐藏宿主的重排等其 show 分支兜底）。 */
            if (self->m_layout->m_enabled && XWidget_isVisible(self))
                XLayout_activate(self->m_layout);
        } else if (!self->m_isWindow && XWidget_parentWidget(self)) {
            /* [无布局父链上抛 2026-10-31 对标 QAbstractScrollAreaFilter →
             * viewportEvent 默认段（qabstractscrollarea.cpp:1061-1063）]
             * 滚动区族的内容提示变化（标签文本增长等）由此沿「视口(无布局) →
             * 滚动区事件槽」链到达重排版入口（QScrollArea::event →
             * updateScrollBars）。顶层（m_isWindow）不上抛（Qt
             * updateGeometry_helper 的 isWindow 门同口径）。 */
            XWidget_sendEvent(XWidget_parentWidget(self), event);
            return true;
        }
#endif
        return true;
    case XEVENT_TYPE_LOCALE_CHANGE:
    case XEVENT_TYPE_LANGUAGE_CHANGE:
    case XEVENT_TYPE_LAYOUT_DIRECTION_CHANGE:
    case XEVENT_TYPE_STYLE_CHANGE:
    case XEVENT_TYPE_FONT_CHANGE:
    case XEVENT_TYPE_ENABLED_CHANGE:
    case XEVENT_TYPE_WINDOW_STATE_CHANGE:
    case XEVENT_TYPE_CONTENTS_RECT_CHANGE:
    /* 【批2 new-code#4 2026-11-06】changeEvent 路由补五类：五个新事件
     * 派发点（setWindowTitle_2/windowIconText/setModified/
     * setMouseTracking/setTabletTracking，各派发点自述「应用层经
     * changeEvent 感知」，对标 Qt QEvent::WindowTitleChange/
     * IconTextChange/ModifiedChange/MouseTrackingChange/
     * TabletTrackingChange 均走 changeEvent 虚槽）此前落 default 走
     * XObject 基类——changeEvent 虚槽永收不到，派发点契约断裂。 */
    case XEVENT_TYPE_WINDOW_TITLE_CHANGE:
    case XEVENT_TYPE_ICON_TEXT_CHANGE:
    case XEVENT_TYPE_MODIFIED_CHANGE:
    case XEVENT_TYPE_MOUSE_TRACKING_CHANGE:
    case XEVENT_TYPE_TABLET_TRACKING_CHANGE:
    /* PaletteChange 同样走 changeEvent（Qt QWidget::event 的
     * `case QEvent::PaletteChange: changeEvent(e); break;`）。此前
     * XEVENT_TYPE_PALETTE_CHANGE 没有路由分支，setPalette 也不派发事件，
     * XLabel::changeEvent 的 PaletteChange 分支（下发文本控制器调色板）
     * 是死代码；现由 XWidget_setPalette 经 XWidget_sendEvent 派发。 */
    case XEVENT_TYPE_PALETTE_CHANGE:
        XWidget_changeEvent_base(self, event);
        return true;
    case XEVENT_TYPE_SHORTCUT_OVERRIDE:
        /* 对标 QLineEdit::event 的 ShortcutOverride 分支
         * （qlineedit.cpp:1451）：询问事件由认识它的文本编辑控件定夺——
         * 行编辑族转交控制器 processShortcutOverrideEvent（XLineControl.c，
         * Qt 条件全集：复制/撤销族、可打印及编辑键），多行编辑族转交
         * XTextControl_processEvent（其 ShortcutOverride 分支）；其余
         * 控件不识别该事件 → 保持忽略，快捷键照常激活。 */
#if XLINEEDIT_ON && XLINECONTROL_ON
        {
            XLineControl* overrideControl =
                xwidget_shortcutOverrideLineControl(self);
            if (overrideControl) {
                XLineControl_processShortcutOverrideEvent(
                    overrideControl, (XKeyEvent*)event);
                return XEvent_isAccepted(event);
            }
        }
#endif /* XLINEEDIT_ON && XLINECONTROL_ON */
#if XTEXTCONTROL_ON && XPLAINTEXTEDIT_ON
        xwidget_shortcutOverrideDelegate(self, (XKeyEvent*)event);
#endif /* XTEXTCONTROL_ON && XPLAINTEXTEDIT_ON */
        return XEvent_isAccepted(event);
    case XEVENT_TYPE_HOVER_ENTER:
    case XEVENT_TYPE_HOVER_LEAVE:
    case XEVENT_TYPE_HOVER_MOVE:
        /* 悬停事件在接收控件**终结**，不上抛父对象。
         * Qt 6.8 的悬停派发本身就是「按链逐控件、各用自局部坐标」
         * （qapplication.cpp:2086-2120 / :2788-2806），父控件的悬停
         * 更新由派发方另发一条带父局部坐标的 Hover 事件；
         * 而本框架的 XCoreApplication notify 对 event() 返回 false 的
         * 事件会沿父对象继续派发（XCoreApplication.c:1010-1012，Qt 的
         * notify 无此行为）。若悬停事件落 default 分支，它会带着**子控件
         * 局部坐标**冒泡到 WA_Hover 父控件（组合框/微调框会拿行编辑的
         * 局部坐标去命中，真实实测：一次 HoverLeave 被父链重复处理）。
         * 故此处以「已识别」收口（返回 true，不再上抛）；父链的悬停
         * 数据由 XWidget_dispatchHoverMove 与悬停合成器按各自局部坐标
         * 独立投递。 */
        return true;
    default:
        /* 未识别事件回退 XObject 默认 Event 实现（对标 QWidget::event 尾部）。 */
        return XClass_Parent(XObject, EXObject_Event,
                             bool(*)(XObject*, XEvent*))((XObject*)self, event);
    }
}

/* ==================== 属性与窗口标志 ==================== */

void XWidget_setAttribute(XWidget* self, XWidgetAttribute attribute, bool on)
{
    if (!self) return;
    XWidget_attrSet(&self->m_attributes, attribute, on);
    /* [遮挡裁剪 2026-10-31] 不透明度缓存失效（对标 Qt 在 setAttribute 里
       调 updateIsOpaque 的分布）：OpaquePaintEvent / PaintOnScreen /
       NoSystemBackground 三个属性都参与判定，一律置脏重算。 */
    if (attribute == XWidgetAttribute_OpaquePaintEvent ||
        attribute == XWidgetAttribute_PaintOnScreen ||
        attribute == XWidgetAttribute_NoSystemBackground)
        xwidget_updateIsOpaque(self);
    /* 这些属性在 QWidget 中同时驱动对应的便捷查询接口；保持字段与
     * 位集一致，避免通过 setAttribute() 设置后读到旧状态。 */
    switch (attribute) {
    case XWidgetAttribute_MouseTracking:
        self->m_mouseTracking = on ? 1 : 0;
        break;
    case XWidgetAttribute_TabletTracking:
        self->m_tabletTracking = on ? 1 : 0;
        break;
    case XWidgetAttribute_AcceptDrops:
        self->m_acceptDrops = on ? 1 : 0;
        break;
    case XWidgetAttribute_UpdatesDisabled:
        self->m_updatesEnabled = on ? 0 : 1;
        break;
    case XWidgetAttribute_Disabled:
        /* 对标 Qt 6.8（qwidget.cpp:3389-3391 setEnabled_helper）：
         * WA_Disabled 与 m_enabled 便捷字段同源同步（setFocus 闸与
         * Tab 候选都读 m_enabled，双源不得失同步）。 */
        self->m_enabled = on ? 0 : 1;
        break;
    case XWidgetAttribute_ForceDisabled:
        /* 【批4 fix-verify#10 2026-11-06】ForceDisabled 分支**不写**
         * m_enabled：Qt 中 WA_ForceDisabled 置位完全惰性——setter
         * 只 `setAttribute(WA_ForceDisabled,!enable)` 后由
         * setEnabled_helper 消费（qwidget.cpp:3381-3412，父链判据
         * 与显式请求分离）；清 ForceDisabled 位本身不改生效禁用态，
         * 父链仍禁用的控件不得因清位把 m_enabled 翻回 1（此前
         * 一刀切 `m_enabled = on?0:1` 让 setFocus 闸/Tab 候选误判）。
         * 原注释所引 qwidget.cpp:1076-1084 系属性枚举区，引用失据，
         * 修正为 3381-3412。 */
        break;
    case XWidgetAttribute_ShowModal:
        /* 【批4 missed#3 2026-11-06】ShowModal 反向联动（对标 Qt
         * qwidget.cpp:2825-2826 setWindowModality 正向同步两属性位）：
         * 直接 setAttribute(WA_ShowModal) 时同步 m_windowModality，
         * 否则 isModal()/isWindowModal()（8536/8625 实读）双源
         * 不一致——isWindowModal 的 ShowModal 兜底分支与
         * isModal 的字段读值给出相反答案。清位归 NonModal。 */
        self->m_windowModality = on ? XWindowModality_ApplicationModal
                                    : XWindowModality_NonModal;
        break;
    case XWidgetAttribute_TranslucentBackground:
        /* 【批4 missed#3 2026-11-06】TranslucentBackground→
         * NoSystemBackground 级联（Qt WA_TranslucentBackground 隐含
         * 不绘制系统背景）：置位时级联置 NoSystemBackground 并重算
         * 不透明判定（该位参与 xwidget_updateIsOpaque 的三位集合，
         * 上方 if 只对直接设置的属性生效，级联路径须补调）。 */
        if (on) {
            XWidget_attrSet(&self->m_attributes,
                            XWidgetAttribute_NoSystemBackground, true);
            xwidget_updateIsOpaque(self);
        }
        break;
    default:
        break;
    }
}

bool XWidget_testAttribute(const XWidget* self, XWidgetAttribute attribute)
{
    return self ? XWidget_attrTest(&self->m_attributes, attribute) : false;
}

bool XWidget_isWindow(const XWidget* self)
{
    return self ? (self->m_isWindow != 0) : false;
}

bool XWidget_isTopLevel(const XWidget* self)
{
    /* isTopLevel() 是 Qt 中 isWindow() 的历史兼容拼写。 */
    return XWidget_isWindow(self);
}

XWindowType XWidget_windowType(const XWidget* self)
{
    if (!self) return XWindowType_Widget;
    return (XWindowType)(self->m_windowFlags & 0xffu);
}

XWidgetFlags XWidget_windowFlags(const XWidget* self)
{
    return self ? self->m_windowFlags : 0;
}

void XWidget_setWindowFlags(XWidget* self, XWidgetFlags flags)
{
    bool wasWindow;
    if (!self) return;
    wasWindow = self->m_isWindow != 0;
    self->m_windowFlags = flags;
    /* 对标 Qt：Qt::Popup 即窗口（isWindow() 为真）——有父弹层同样以
     * 自身窗口承载后备存储，见 XWidget_init 内同规则注释。 */
    self->m_isWindow = (!(XObject_parent((XObject*)self)) ||
                        (flags & (XWidgetFlags)XWindowType_Window) ||
                        (flags & (XWidgetFlags)XWindowType_Popup)) ? 1 : 0;
    /* [遮挡裁剪 2026-10-31] isWindow 参与不透明派生（窗口且 Window 角色色
       不透明 ⇒ 不透明）：改窗口身份让缓存重算。 */
    xwidget_updateIsOpaque(self);
    /* 从顶层降级为子控件时释放其桥接窗口；setWindowFlags 可在控件自身
       事件/信号发射帧内被调用，窗口结构体延迟回收（defer=true），
       同步删 UAF（对标 Qt deleteLater 语义）。 */
    if (wasWindow && !self->m_isWindow) XWidget_destroyWindow(self, true);
#if XWIDGET_ON && XWINDOW_ON && XSTYLE_ON && XWINDOWEVENT_ON
    /* 活窗动态改 flags：同步到桥接窗口（X11 侧更新 _MOTIF_WM_HINTS/
     * _NET_WM_STATE）并重算窗口装饰保留边距——FramelessWindowHint 等
     * 提示位即时生效（对标 Qt setWindowFlags 的窗口语义刷新）。 */
    if (self->m_isWindow && self->m_windowHandle) {
        /* CSD 抑制位预置：必须先于下方 XWindow_setFlags 刷新平台 hints
         * （X11 侧按该位把 FramelessWindowHint 折入 _MOTIF_WM_HINTS 组
         * 装），动态改 flags 后抑制状态即时生效；本块尾部
         * XWindowDecoration_syncWindow 随后兜底重算保留边距。
         * [2026-10-17 抑制位竞态根修] 判定用 activeForFlags（新 flags）：
         * 此刻窗口侧 m_flags 仍旧值，activeFor 读到陈旧 Frameless 位
         * 会把「恢复边框」误判为不装饰 → hints 按 DECOR_ALL 下发，
         * 强制 CSD 下系统标题栏出现且 syncWindow 的事后纠偏不重写
         * hints 即永不恢复（DDE 实测；kwin 时序侥幸不显）。 */
        XWindow_setCsdFrameSuppressed(
            (XWindow*)self->m_windowHandle,
            XWindowDecoration_activeForFlags(self, (XWindowFlags)flags));
        XWindow_setFlags((XWindow*)self->m_windowHandle,
                         (XWindowFlags)flags);
        XWindowDecoration_syncWindow(self);
        XWindowDecoration_notifyAppearanceChanged(self);
    }
#endif
#if XAPPLICATION_ON && XGUIAPPLICATION_ON
    if (!wasWindow && self->m_isWindow)
        XApplication_registerTopLevelWidget(self);
    else if (wasWindow && !self->m_isWindow)
        XApplication_unregisterTopLevelWidget(self);
#endif
#if XWINDOW_ON && XACCESSIBLE_ON
    XPlatformAccessibility_notifyWidget(XAccessibleEvent_StateChanged, self);
#endif
}

void XWidget_overrideWindowFlags(XWidget* self, XWidgetFlags flags)
{
    if (!self) return;
    self->m_windowFlags = flags;
}

void XWidget_setWindowFlag(XWidget* self, XWidgetFlags flag, bool on)
{
    XWidgetFlags flags;
    if (!self) return;
    flags = self->m_windowFlags;
    if (on)
        flags |= flag;
    else
        flags &= ~flag;
    XWidget_setWindowFlags(self, flags);
}

/* ==================== 几何体系 ==================== */

int XWidget_x(const XWidget* self)
{ return self ? self->m_windowRect.x : 0; }

int XWidget_y(const XWidget* self)
{ return self ? self->m_windowRect.y : 0; }

XPoint XWidget_pos(const XWidget* self)
{
    XPoint out;
    if (!self) { XPoint_init(&out, 0, 0); return out; }
    XPoint_init(&out, self->m_windowRect.x, self->m_windowRect.y);
    return out;
}

int XWidget_width(const XWidget* self)
{ return self ? self->m_windowRect.width : 0; }

int XWidget_height(const XWidget* self)
{ return self ? self->m_windowRect.height : 0; }

XSize XWidget_size(const XWidget* self)
{
    XSize out;
    if (!self) { XSize_init(&out, 0, 0); return out; }
    XSize_init(&out, self->m_windowRect.width, self->m_windowRect.height);
    return out;
}

XRect XWidget_rect(const XWidget* self)
{
    XRect out;
    if (!self) { XRect_init(&out, 0, 0, 0, 0); return out; }
    /* 对标 Qt 6.8 QWidget::rect()（qwidget.h:890-891）：恒为控件**全幅**
     * 矩形、原点恒在 (0,0)，与内容边距无关。此前本实现直返
     * m_contentsRect（已按边距扣减），与头注释「返回客户区矩形
     * 0,0,w,h」自相矛盾，也使含 contentsMargins 的控件（XFrame 等）
     * 刷新不到边距带、残留旧像素。内容矩形由 XWidget_contentsRect
     * 提供（保持 Qt contentsRect 语义不变）。 */
    XRect_init(&out, 0, 0, self->m_windowRect.width, self->m_windowRect.height);
    return out;
}

XRect XWidget_contentsRect(const XWidget* self)
{
    XRect out;
    if (!self) { XRect_init(&out, 0, 0, 0, 0); return out; }
    out = self->m_contentsRect;
    return out;
}

XMargins XWidget_contentsMargins(const XWidget* self)
{
    XMargins out;
    if (!self) { XMargins_init(&out, 0, 0, 0, 0); return out; }
    out = self->m_contentsMargins;
    return out;
}

void XWidget_setContentsMargins(XWidget* self, int left, int top,
                                int right, int bottom)
{
    if (!self) return;
    if (self->m_contentsMargins.left == left &&
        self->m_contentsMargins.top == top &&
        self->m_contentsMargins.right == right &&
        self->m_contentsMargins.bottom == bottom)
        return;
    XMargins_init(&self->m_contentsMargins, left, top, right, bottom);
    XWidget_updateContentsRect(self);
    /* 对标 Qt 6.8（qwidget.cpp:7664-7683）：改内容边距会派发 Resize
     * 事件与 QEvent::ContentsRectChange——应用层据此感知客户区变化。
     * 本实现此前只重算内容矩形 + updateGeometry + update，两类事件
     * 全仓无发送点（XEVENT_TYPE_CONTENTS_RECT_CHANGE 已定义却是死分支）。
     * 【批5 fix-verify#8 2026-11-06】Resize 分支按 Qt
     * updateContentsRect（qwidget.cpp:7672-7679）包可见性闸：
     * 可见才派发、载荷用 crect.size()（内容矩形尺寸，此前误用
     * m_windowRect 全幅尺寸）；不可见时置 WA_PendingResizeEvent 等价
     * 位挂起，show 路径兑现（7968-7971 补派后清位）。
     * ContentsRectChange 事件按 Qt 7681 在闸外无条件派发。 */
    if (XWidget_isVisible(self)) {
        XSize size;
        XSize_init(&size, self->m_contentsRect.width,
                   self->m_contentsRect.height);
        {
            XResizeEvent event;
            XResizeEvent_init(&event, XEVENT_TYPE_RESIZE, &size, &size);
            XWidget_sendEvent(self, (XEvent*)&event);
            XClassDeinit(&event);
        }
    } else {
        XWidget_setAttribute(self, XWidgetAttribute_PendingResizeEvent,
                             true);
    }
    {
        XEvent event;
        XEvent_init(&event, XEVENT_TYPE_CONTENTS_RECT_CHANGE);
        XWidget_changeEvent_base(self, &event);
    }
    XWidget_updateGeometry(self);
    XWidget_update(self);
}

void XWidget_setContentsMargins_2(XWidget* self, const XMargins* margins)
{
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;
    if (!self) return;
    if (margins) {
        left = margins->left;
        top = margins->top;
        right = margins->right;
        bottom = margins->bottom;
    }
    XWidget_setContentsMargins(self, left, top, right, bottom);
}

void XWidget_unsetContentsMargins(XWidget* self)
{
    if (!self) return;
    if (self->m_contentsMargins.left == 0 && self->m_contentsMargins.top == 0 &&
        self->m_contentsMargins.right == 0 && self->m_contentsMargins.bottom == 0)
        return;
    XMargins_init(&self->m_contentsMargins, 0, 0, 0, 0);
    XWidget_updateContentsRect(self);
    XWidget_updateGeometry(self);
    XWidget_update(self);
}

XRect XWidget_geometry(const XWidget* self)
{
    XRect out;
    if (!self) { XRect_init(&out, 0, 0, 0, 0); return out; }
    out = self->m_windowRect;
    return out;
}

XRect XWidget_frameGeometry(const XWidget* self)
{
    XRect out;
    /* 无系统装饰的嵌入式语义：frameGeometry == geometry。 */
    if (!self) { XRect_init(&out, 0, 0, 0, 0); return out; }
    out = self->m_windowRect;
    return out;
}

XSize XWidget_frameSize(const XWidget* self)
{
    XSize out;
    XRect g = XWidget_frameGeometry(self);
    XSize_init(&out, g.width, g.height);
    return out;
}

/* 【冗余 API 清理 2026-11-11】framePos 已删除（Qt 6.8 无此入口，且仅为
 * frameGeometry 左上角投影；零调用）。 */

XRect XWidget_normalGeometry(const XWidget* self)
{
    XRect out;
    if (!self) { XRect_init(&out, 0, 0, 0, 0); return out; }
    /* 对标 Qt 6.8 QWidget::normalGeometry（qwidget.cpp:3693-3699）三分支：
     *   ① 非窗口 → 返回空矩形（QRect()）；Qt 语义是"窗口性"门控——普通
     *      子控件没有"正常态几何"概念，本实现此前对非窗口直返记忆值，
     *      与 Qt 相反；
     *   ② 未最大化/未全屏 → 返回当前 geometry()；
     *   ③ 否则 → 返回进入特殊态前保存的 normalGeometry。
     * 记忆值失效问题（m_normalGeometry 全程无清除点）由
     * XWidget_setGeometry 的失效动作（behavior_diff#14）一并解决。 */
    if (!self->m_isWindow) {
        XRect_init(&out, 0, 0, 0, 0);
        return out;
    }
    if (!XWidget_isMaximized(self) && !XWidget_isFullScreen(self)) {
        out = self->m_windowRect;
        return out;
    }
    out = self->m_normalGeometry;
    return out;
}

/** @brief 根据窗口几何与内容边距刷新内容矩形（对标 Qt QWidgetPrivate::setContentsRect 后的 crect 语义）。 */
static void XWidget_updateContentsRect(XWidget* self)
{
    int width, height;
    if (!self) return;
    width = self->m_windowRect.width - self->m_contentsMargins.left -
            self->m_contentsMargins.right;
    height = self->m_windowRect.height - self->m_contentsMargins.top -
             self->m_contentsMargins.bottom;
    if (width < 0) width = 0;
    if (height < 0) height = 0;
    self->m_contentsRect.x = self->m_contentsMargins.left;
    self->m_contentsRect.y = self->m_contentsMargins.top;
    self->m_contentsRect.width = width;
    self->m_contentsRect.height = height;
}

/** @brief 几何字段刷新：位置/尺寸变化时派发 MOVE/RESIZE 事件并同步客户区。 */
static void XWidget_recomputeGeometry(XWidget* self, const XRect* oldRect)
{
    XRect old;
    bool posChanged;
    bool sizeChanged;
    if (!self) return;
    old = oldRect ? *oldRect : self->m_windowRect;
    posChanged = (old.x != self->m_windowRect.x) ||
                 (old.y != self->m_windowRect.y);
    sizeChanged = (old.width != self->m_windowRect.width) ||
                  (old.height != self->m_windowRect.height);
    if (!posChanged && !sizeChanged) return;
    XWidget_updateContentsRect(self);
    if (posChanged) {
        XEvent event;
        XEvent_init(&event, XEVENT_TYPE_MOVE);
        XWidget_sendEvent(self, &event);
    }
    if (sizeChanged) {
        XResizeEvent event;
        XSize size;
        XSize oldSize;
        XSize_init(&size, self->m_windowRect.width, self->m_windowRect.height);
        XSize_init(&oldSize, old.width, old.height);
#if XLAYOUT_ON
        /* [Qt 对齐 2026-10-18] 布局激活先于 RESIZE 事件派发（对标
           QWidget::event(QEvent::Resize) 先 layout->activate() 再进
           resizeEvent 虚槽）：原先激活排在 sendEvent 之后，子类
           resizeEvent 处理器（demo 导航/页内排布）读到的是激活前的
           陈旧子几何，同步跟随全部扑空、只能等 ~1fps 帧泵兜底=最大化
           后内容延迟 1~2s 才跟随（10-18 真机实证）。activate 幂等，
           派发后不再重复调用。 */
        if (self->m_layout)
            XLayout_activate(self->m_layout);
#endif /* XLAYOUT_ON */
        XResizeEvent_init(&event, XEVENT_TYPE_RESIZE, &size, &oldSize);
        XWidget_sendEvent(self, (XEvent*)&event);
        XClassDeinit(&event);
    }
    /* 新旧矩形一并失效（对标 Qt setGeometry_sys 的双失效语义）：
       控件移动/缩放后，旧位置像素由父层背景重绘，不再留下残影。
       此前只发事件不失效旧区域——按钮重排后旧位置文字长期残留。
       【生效可见门控 2026-10-11】隐藏（含父链传播隐藏）控件的几何变化
       不产生脏区：隐藏页每步 setGeometry 的大矩形并入顶层脏区会把整窗
       拖成全窗重绘（昆仑通态 A33 分割条拖拽单步 28ms 卡顿大头）。
       显示路径已有完整失效兜底：显式 show 走 setVisible 的双向
       XWidget_update；父级传播显示的子树区域 ⊆ 页根 update 矩形。 */
    if (self->m_visible) {
        XWidget* parent = XWidget_parentWidget(self);
        if (parent) {
            XRect dirty = XRect_united(&old, &self->m_windowRect);
            /* 经 addDirtyRegion 联动父链与兄弟交叠保留层。 */
            XWidget_updateRect(parent, &dirty);
            /* [几何变化自失效 2026-10-26] 控件内容按**新**几何排版，
               必须按新几何标脏控件自身：仅靠父控件的 old∪new 失效不
               足——该失效经 addDirtyRegion 会被父控件客户区裁剪，且父
               客户区此刻可能仍是旧几何，控件的新位置/新尺寸就落在脏区
               之外；控件 paint 的裁剪矩形（控件矩形 ∩ 顶层脏区）因此
               停留在早期的窄几何，文本被裁成一字宽（真机 2026-10-26：
               对话框页说明列文字只剩首字「非」，控件实宽 396 而裁剪
               宽 12；切走再切回整页重绘后即完整）。Qt 语义同款：resize
               后控件自身重绘。 */
            XWidget_updateRect(self, &self->m_windowRect);
        } else if (sizeChanged) {
            /* [顶层防残影 2026-10-17] 顶层（parent==NULL）此前直接跳过
             * 失效——CSD 标题栏/状态栏/HUD 等顶层绘制物的旧位置像素没
             * 有任何失效者，拖边 resize 的跳帧步与整窗重绘之间一旦出现
             * 「几何已变而无整窗覆盖」间隙，旧像素永留（DDE 拖边阶梯
             * 残影实证）。对标 Qt qwidgetrepaintmanager resize 双保险
             * （新 rect+父窗口旧 expose 区都标脏），顶层自失效 旧∪新。
             * 仅 resize 补：move 保持免重绘直提优化（拖移性能路径）。 */
            XRect dirty = XRect_united(&old, &self->m_windowRect);
            XWidget_updateRect(self, &dirty);
        }
    }
}

/** @brief 若为顶层且桥接窗口存在，同步平台窗口几何。 */
static void XWidget_syncWindowGeometry(XWidget* self)
{
    if (!self) return;
    if (self->m_isWindow && self->m_windowHandle) {
        XWindow_setGeometry((XWindow*)self->m_windowHandle,
                            self->m_windowRect.x, self->m_windowRect.y,
                            self->m_windowRect.width, self->m_windowRect.height);
    }
}

void XWidget_setGeometry(XWidget* self, int x, int y, int w, int h)
{
    int minW, minH, maxW, maxH;
    XRect old;
    if (!self) return;
    minW = self->m_minimumSize.width;
    minH = self->m_minimumSize.height;
    maxW = self->m_maximumSize.width;
    maxH = self->m_maximumSize.height;
    w = XWidget_clampSize(w, minW, maxW);
    h = XWidget_clampSize(h, minH, maxH);
    /* Qt::setGeometry() 明确置位两类历史状态，即使新旧矩形相同。 */
    XWidget_attrSet(&self->m_attributes, XWidgetAttribute_Resized, true);
    XWidget_attrSet(&self->m_attributes, XWidgetAttribute_Moved, true);
    if (x == self->m_windowRect.x && y == self->m_windowRect.y &&
        w == self->m_windowRect.width && h == self->m_windowRect.height)
        return;
    old = self->m_windowRect;
    self->m_windowRect.x = x;
    self->m_windowRect.y = y;
    self->m_windowRect.width = w;
    self->m_windowRect.height = h;
    /* 对标 Qt 6.8（qwidget.cpp:7283-7289）：几何真变化时，窗口逻辑上
     * 解除最大化/全屏；normalGeometry 记忆失效**仅窗口**。
     * 【批4 fix-verify#16 2026-11-06】清位提到 isWindow 门之外（Qt
     * 清 window_state 位在 `if (!data.in_set_window_state)` 内、
     * normalGeometry 失效在 `if (q->isWindow())` 内，两者不同门）；
     * 并补等价 in_set_window_state 闸——setWindowState→平台回写→
     * setGeometry 重入链（XWindow_setWindowStates 的平台落地可同步
     * 回调 ConfigureNotify→applyWindowGeometry/几何链）不得把刚设置
     * 的 Maximized/FullScreen 位反向清掉。
     * 【Minimized 为何不清 2026-11-08】Qt 此处只清 WindowMaximized|
     * WindowFullScreen（qwidget.cpp:7284）：最小化是窗口系统的瞬态，
     * 改几何不等于还原（最小化窗也可被程序改几何）。本实现保持同口径，
     * 不在此清 Minimized；平台还原清位由 XWindow_reportWindowStateChanged
     * → XWidget_syncWindowStateFromPlatform 负责（2026-11-08 镜像回写），
     * 应用侧还原走 showNormal/setWindowState。 */
    if (!g_xwidgetInSetWindowState) {
        self->m_windowState &= ~(XWindowStates)(XWindowState_Maximized |
                                                XWindowState_FullScreen);
        if (self->m_isWindow)
            XRect_init(&self->m_normalGeometry, 0, 0, -1, -1);
    }
    XWidget_recomputeGeometry(self, &old);
    XWidget_syncWindowGeometry(self);
#if XWINDOW_ON && XACCESSIBLE_ON
    XPlatformAccessibility_notifyWidget(XAccessibleEvent_LocationChanged, self);
#endif
}

void XWidget_setGeometryRect(XWidget* self, const XRect* rect)
{
    if (!self || !rect) return;
    XWidget_setGeometry(self, rect->x, rect->y, rect->width, rect->height);
}

/** @brief XWidget_updateGeometry 的实现核（对标 Qt 6.8
 *  QWidgetPrivate::updateGeometry_helper，qwidget.cpp:10506-10520 原样移植）。
 * @details 逐条对应关系：
 *          ① `widgetItem->invalidateSizeCache()`：XGui 的 XWidgetItem 不缓存
 *             度量（XLayoutItem_sizeHint_base 直读控件），无对应缓存可清，
 *             等价空操作；
 *          ② isHidden 守卫（qwidget.cpp:10513 三合取）：显式隐藏且未保留
 *             隐藏尺寸（retainSizeWhenHidden 的隐藏控件仍占布局空间，提示
 *             变化仍需通知）且 retain 策略位未在本次 setSizePolicy 中刚翻转
 *             → **真 no-op**（Qt 文档原话："For explicitly hidden widgets,
 *             updateGeometry() is a no-op. The layout system will be
 *             notified as soon as the widget is shown."）。布局欠账由
 *             XWidget_setVisible 的 show 分支补齐（wasHidden → 失效父布局
 *             + 自身激活 + 沿可见父链激活，对标 qwidget.cpp:8335-8361；
 *             Qt 的 show 路径在**清 Hidden 位之后**调 helper(true)，守卫
 *             自然放行，XGui 同构故无需 forceUpdate 参与守卫判断）；
 *          ②b 定尺外门（qwidget.cpp:10514）：forceUpdate 或控件非定尺
 *             （minw!=maxw || minh!=maxh，含从未设约束的默认态）才通知；
 *             定尺控件（min==max 两轴）的提示变化对布局无意义——布局按
 *             显式 min/max 钳位，Qt 对其跳过通知。setMinimumSize/
 *             setMaximumSize 按 Qt 口径传「改后是否定尺」作 forceUpdate
 *             （qwidget.cpp:3984/4043），setFixedSize 经 min/max 路径自动
 *             获得同口径；
 *          ③ 父通知两分支（qwidget.cpp:10515-10518）：父挂布局 → invalidate
 *             （激活交给 invalidate 收口的门控 LayoutRequest 与消费端可见性
 *             闸）；父无布局且父可见 → post LayoutRequest。跨控件祖先缓存
 *             的一致性由 XLayout 失效收口的向上传播承担（VXLayout_invalidate，
 *             对标 Qt「布局无缓存、activate 全量重测」不变量）；
 *          ④ **纯异步**（2026-10-31 定稿，移除曾有的同步激活扩展）：本函数
 *             不激活任何布局——几何经 invalidate→门控 LayoutRequest→消费端
 *             （VXWidget_event，宿主可见性闸）→activate 的事件链在下一拍
 *             落地，与 Qt 完全同口径。需要当拍几何的调用方（如 XDialog 的
 *             CSD 避让收尾）显式调 XLayout_activate（应用层显式 activate，
 *             对标 QLayout::activate() 公开用法）；窗口态控件自身布局的
 *             重算由 show 分支（qwidget.cpp:8349 同步激活，Qt 自有）与
 *             resize 路径（widgetEvent Resize→activate，Qt 自有）承接。
 * @param  self 目标控件；不可为 NULL。
 * @param  forceUpdate Qt 语义：绕过定尺外门（show 补偿/定尺重设路径）。 */
static void xwidget_updateGeometry_helper(XWidget* self, bool forceUpdate)
{
    XWidget* parent;
    if (!self) return;
#if XLAYOUT_ON
    /* ② 三合取隐藏守卫（qwidget.cpp:10513）。 */
    if (!self->m_isWindow &&
        XWidget_testAttribute(self, XWidgetAttribute_WState_Hidden) &&
        !XWidgetSizePolicy_retainSizeWhenHidden(&self->m_sizePolicy) &&
        !XWidget_testAttribute(self,
                               XWidgetAttribute_RetainSizeWhenHiddenChanged))
        return;
    /* ②b 定尺外门（qwidget.cpp:10514）：定尺控件提示变化不通知父布局。 */
    if (!forceUpdate &&
        self->m_minimumSize.width == self->m_maximumSize.width &&
        self->m_minimumSize.height == self->m_maximumSize.height)
        return;
    /* ③ 父通知两分支（qwidget.cpp:10515-10518）。 */
    parent = XWidget_parentWidget(self);
    if (parent && parent->m_layout)
        XLayout_invalidate(parent->m_layout);
    else if (parent && XWidget_isVisible(parent))
        XWidget_postLayoutRequest(parent);
#else
    (void)forceUpdate;
#endif /* XLAYOUT_ON */
}

void XWidget_updateGeometry(XWidget* self)
{
    xwidget_updateGeometry_helper(self, false);
}

void XWidget_move(XWidget* self, int x, int y)
{
    bool resized;
    if (!self) return;
    resized = XWidget_testAttribute(self, XWidgetAttribute_Resized);
    XWidget_setGeometry(self, x, y, self->m_windowRect.width,
                        self->m_windowRect.height);
    /* move() 只置 WA_Moved；setGeometry 的共享实现产生的新增
     * WA_Resized 状态在尺寸未变时恢复。 */
    if (!resized)
        XWidget_attrSet(&self->m_attributes, XWidgetAttribute_Resized, false);
}

void XWidget_move_2(XWidget* self, const XPoint* pos)
{
    if (!self || !pos) return;
    XWidget_move(self, pos->x, pos->y);
}

void XWidget_resize(XWidget* self, int w, int h)
{
    bool moved;
    if (!self) return;
    moved = XWidget_testAttribute(self, XWidgetAttribute_Moved);
    XWidget_setGeometry(self, self->m_windowRect.x, self->m_windowRect.y, w, h);
    /* resize() 只置 WA_Resized；保留此前已经置位的 WA_Moved。 */
    if (!moved)
        XWidget_attrSet(&self->m_attributes, XWidgetAttribute_Moved, false);
}

void XWidget_resizeSize(XWidget* self, const XSize* size)
{
    if (!self || !size) return;
    XWidget_resize(self, size->width, size->height);
}

void XWidget_setFixedSize(XWidget* self, int w, int h)
{
    XSize oldMinimum;
    XSize oldMaximum;
    int fixedW;
    int fixedH;
    bool changed;
    if (!self) return;
    oldMinimum = self->m_minimumSize;
    oldMaximum = self->m_maximumSize;
    XWidget_setMinimumSize(self, w, h);
    XWidget_setMaximumSize(self, w, h);
    fixedW = XWidget_clampSize(w, 0, XWIDGET_MAX_SIZE);
    fixedH = XWidget_clampSize(h, 0, XWIDGET_MAX_SIZE);
    changed = oldMinimum.width != self->m_minimumSize.width ||
              oldMinimum.height != self->m_minimumSize.height ||
              oldMaximum.width != self->m_maximumSize.width ||
              oldMaximum.height != self->m_maximumSize.height;
    if (changed && (fixedW != XWIDGET_MAX_SIZE || fixedH != XWIDGET_MAX_SIZE))
        XWidget_resize(self, fixedW, fixedH);
}

void XWidget_setFixedSizeSize(XWidget* self, const XSize* size)
{
    if (!self || !size) return;
    XWidget_setFixedSize(self, size->width, size->height);
}

void XWidget_setFixedWidth(XWidget* self, int width)
{
    if (!self) return;
    XWidget_setMinimumWidth(self, width);
    XWidget_setMaximumWidth(self, width);
}

void XWidget_setFixedHeight(XWidget* self, int height)
{
    if (!self) return;
    XWidget_setMinimumHeight(self, height);
    XWidget_setMaximumHeight(self, height);
}

void XWidget_adjustSize(XWidget* self)
{
    XSize hint;
    XRect children;
    if (!self) return;
    /* 【批4 fix-verify#14 2026-11-06】对标 Qt 6.8
     * QWidget::adjustSize（qwidget.cpp:8792-8795 入口
     * `ensurePolished()` 先于 adjustedSize 计算）：sizeHint 依赖
     * polish 后的样式/字体（XFrame.c:462 POLISH 分支重算边框宽度
     * 参与尺寸提示）——此前 XWidget_ensurePolished 零生产调用点
     * （仅定义 + 自递归），POLISH 链生产不可达。幂等（m_polished
     * 位），重复调用零开销。 */
    XWidget_ensurePolished(self);
    hint = XWidget_sizeHint_base(self);
    if (!XSize_isValid(&hint)) {
        /* QWidgetPrivate::adjustedSize() falls back to childrenRect when
         * sizeHint() is invalid; an empty child union leaves the size alone. */
        children = XWidget_childrenRect(self);
        if (children.width == 0 && children.height == 0) return;
        hint.width = children.width + 2 * children.x;
        hint.height = children.height + 2 * children.y;
    }
    /* 对标 Qt 6.8（qwidget.cpp:8739-8760 adjustedSize）：hfw/expanding
     * 托底整段包在 `if (q->isWindow())` 门内——非窗口控件不加托底，只用
     * sizeHint 直接定尺寸。此前本实现把整段挂在 `if (self->m_layout)`
     * 上：任何带布局的非窗口控件可被托大到 200x100，无布局控件两规则
     * 完全不生效。门内两分支：① 有布局——hfw 按布局
     * totalHeightForWidth 重算（`layout->hasHeightForWidth()` 分支）；
     * ② 无布局——补 Qt else 分支的 sizePolicy 回退
     * （`sizePolicy().hasHeightForWidth()` → heightForWidth）。
     * expanding 托底——两轴策略可扩展时最小 200x100
     * （`qMax(s.width(), 200)` / `qMax(s.height(), 100)`）。屏幕 2/3
     * 夹取维持 §四 screen 专项豁免，不在本条。 */
#if XLAYOUT_ON
    if (self->m_isWindow) {
        if (self->m_layout) {
            if (XWidget_hasHeightForWidth(self))
                hint.height = XLayout_totalHeightForWidth(self->m_layout,
                                                          hint.width);
        } else {
            /* 无布局回退（Qt else 分支，qwidget.cpp:8748-8751）。 */
            const XWidgetSizePolicy sp = XWidget_sizePolicy(self);
            if (sp.m_hasHeightForWidth)
                hint.height = XWidget_heightForWidth(self, hint.width);
        }
        if (XWidget_sizePolicy(self).m_horizontalPolicy ==
                XWidgetSizePolicy_ExpandingBase ||
            XWidget_sizePolicy(self).m_horizontalPolicy ==
                XWidgetSizePolicy_MinimumExpanding ||
            XWidget_sizePolicy(self).m_horizontalPolicy ==
                XWidgetSizePolicy_Expanding) {
            if (hint.width < 200) hint.width = 200;
        }
        if (XWidget_sizePolicy(self).m_verticalPolicy ==
                XWidgetSizePolicy_ExpandingBase ||
            XWidget_sizePolicy(self).m_verticalPolicy ==
                XWidgetSizePolicy_MinimumExpanding ||
            XWidget_sizePolicy(self).m_verticalPolicy ==
                XWidgetSizePolicy_Expanding) {
            if (hint.height < 100) hint.height = 100;
        }
    }
#endif /* XLAYOUT_ON */
    /* 对标 Qt 6.8（qwidget.cpp:8798-8799）：resize 之前显式激活布局。 */
#if XLAYOUT_ON
    if (self->m_layout)
        XLayout_activate(self->m_layout);
#endif /* XLAYOUT_ON */
    XWidget_resize(self, hint.width, hint.height);
}

/* ==================== 窗口几何序列化（对标 QWidget::saveGeometry/restoreGeometry） ==================== */

#if XByteArray_ON

/**
 * @brief      从序列化文本游标处解析一个带符号十进制字段。
 * @details    跳过前导空格/制表符后接受可选正负号与十进制数字；数值溢出
 *             int、无数字或数字后紧跟其他字符（如 "12ab"）一律按损坏数据
 *             处理返回 false。解析后游标停在字段末尾（不含分隔空白）。
 * @param      data 序列化缓冲区首地址。
 * @param      length 缓冲区字节长度。
 * @param      cursor 入参/出参：当前解析游标（字节偏移）。
 * @param      out 解析成功时写回字段值。
 * @return     解析成功返回 true；损坏数据返回 false。
 */
static bool xwg_parseField(const char* data, int length, int* cursor, int* out)
{
    int64_t value = 0;
    bool negative = false;
    bool hasDigit = false;
    int i;
    if (!data || !cursor || !out) return false;
    i = *cursor;
    while (i < length && (data[i] == ' ' || data[i] == '\t')) ++i;
    if (i < length && (data[i] == '-' || data[i] == '+')) {
        negative = (data[i] == '-');
        ++i;
    }
    while (i < length && data[i] >= '0' && data[i] <= '9') {
        value = value * 10 + (data[i] - '0');
        if (value > 2147483647) return false; /* 超出 int 范围按损坏数据拒绝 */
        hasDigit = true;
        ++i;
    }
    if (!hasDigit) return false;
    /* 数值后必须是分隔空白或串尾，防止 "12ab" 被部分解析。 */
    if (i < length && data[i] != ' ' && data[i] != '\t' &&
        data[i] != '\r' && data[i] != '\n')
        return false;
    *out = (int)(negative ? -value : value);
    *cursor = i;
    return true;
}

XByteArray* XWidget_saveGeometry(const XWidget* self)
{
    XByteArray* out;
    XRect frame;
    XRect normal;
    char buf[160];
    if (!self || !self->m_isWindow)
        return NULL; /* 仅顶层窗口有效（Qt 同样把窗口几何保存在顶层上）。 */
    out = XByteArray_create();
    if (!out) return NULL;
    /* 顶层控件 frameGeometry == geometry（仓库既有语义），故直接保存
       m_windowRect；normalGeometry 在未进入特殊状态时回退当前几何。 */
    frame = self->m_windowRect;
    normal = XWidget_normalGeometry(self);
    /* 序列化格式沿用仓库惯例（XByteArray 承载，参照 XSplitter_saveState
       ——后者已对齐 Qt QDataStream 字节流；本处仍为文本格式）：魔数
       "XWG1" + 9 个空格分隔的十进制字段——
       [0..3] 当前 frameGeometry x/y/w/h；[4..7] 正常态几何 x/y/w/h；
       [8] 窗口状态标志（仅 Maximized|FullScreen，对标 Qt savedState，
       最小化是瞬态不保存）。x/y 允许负值，故用带符号十进制而非定宽数字。 */
    XSnprintf(buf, sizeof(buf),
              "XWG1 %d %d %d %d %d %d %d %d %u",
              frame.x, frame.y, frame.width, frame.height,
              normal.x, normal.y, normal.width, normal.height,
              (unsigned)(self->m_windowState &
                         (XWindowStates)(XWindowState_Maximized |
                                         XWindowState_FullScreen)));
    XByteArray_append_utf8(out, buf);
    return out;
}

bool XWidget_restoreGeometry(XWidget* self, const XByteArray* geometry)
{
    static const char magic[] = "XWG1";
    const char* data;
    int64_t length;
    int fields[9];
    int cursor;
    int i;
    XRect frame;
    XRect normal;
    unsigned savedState;
    if (!self || !geometry) return false;
    if (!self->m_isWindow)
        return false; /* 仅顶层窗口有效；非顶层返回失败。 */
    data = (const char*)XByteArray_constData(geometry);
    length = XByteArray_size_base((const XContainer*)geometry);
    if (!data || length < (int64_t)(sizeof(magic) - 1)) return false;
    if (XStrncmp(data, magic, sizeof(magic) - 1) != 0)
        return false; /* 魔数/版本不符按损坏数据拒绝。 */
    cursor = (int)(sizeof(magic) - 1);
    for (i = 0; i < 9; ++i) {
        if (!xwg_parseField(data, (int)length, &cursor, &fields[i]))
            return false;
    }
    /* 尾部只允许空白；截断或追加垃圾数据一律拒绝。 */
    while (cursor < (int)length &&
           (data[cursor] == ' ' || data[cursor] == '\t' ||
            data[cursor] == '\r' || data[cursor] == '\n'))
        ++cursor;
    if (cursor != (int)length) return false;
    savedState = (unsigned)fields[8];
    /* 只接受 Maximized|FullScreen 组合（保存侧就不会写入其他位）。 */
    if ((savedState & ~((unsigned)XWindowState_Maximized |
                        (unsigned)XWindowState_FullScreen)) != 0)
        return false;
    /* 尺寸必须为正且交给 setGeometry 按最小/最大约束钳位；x/y 允许任意值。
     * 对标 Qt 6.8（qwidget.cpp:7487 起）：Qt 对宽/高为 0 的几何并不直接
     * 判损坏——走正常恢复路径（setGeometry 的钳位/恢复逻辑）。本实现
     * 此前一律 false（对 0 尺寸直接拒绝），口径偏严。 */
    if (fields[2] < 0 || fields[3] < 0 || fields[6] < 0 || fields[7] < 0)
        return false;
    XRect_init(&frame, fields[0], fields[1], fields[2], fields[3]);
    XRect_init(&normal, fields[4], fields[5], fields[6], fields[7]);
    /* 对标 Qt 6.8（qwidget.cpp:7572-7595）的恢复次序——**几何先、状态
       后**（Qt 原注释：set geometry before setting the window state to
       make sure the window is maximized to the right screen）：
         · 恢复为最大化/全屏态：先 setGeometry(保存的 normalGeometry)
           （置为正常态几何），再 setWindowState(叠加 savedState 的
           Maximized/FullScreen 位)，最后写回 normalGeometry；
         · 恢复为普通态：先 setWindowState(清掉 Maximized/FullScreen 位)，
           再 setGeometry(保存的当前几何)。
       本实现此前「先状态后几何」，与本轮 behavior_diff#14（setGeometry
       解除最大化并失效 normalGeometry）叠加后 → 恢复出的最大化态被随后的
       setGeometry 立即清掉，往返断言失败。
       【不清 Minimized（2026-11-08 复审收口）】合并基准只清
       Maximized|FullScreen，与 HEAD/既有注释一致：最小化是瞬态，恢复几何
       不等于还原（restoreGeometry 在最小化窗上把窗口意外还原属公共 API
       行为变化，且无测试覆盖）。「最小化位残留导致闸早退」由镜像回写
       路径解决（XWidget_syncWindowStateFromPlatform 在平台还原事件里清位），
       与本函数无关。 */
    if (savedState & ((unsigned)XWindowState_Maximized |
                      (unsigned)XWindowState_FullScreen)) {
        /* 最大化/全屏：几何先落为正常态几何，再叠加状态位。 */
        XWidget_setGeometry(self, normal.x, normal.y, normal.width,
                            normal.height);
        {
            XWindowStates merged =
                (XWindowStates)((self->m_windowState &
                                 ~(XWindowStates)(XWindowState_Maximized |
                                                  XWindowState_FullScreen)) |
                                (XWindowStates)savedState);
            XWidget_setWindowState(self, merged);
        }
        self->m_normalGeometry = normal;
    } else {
        /* 普通态：先清状态位，再落当前几何。 */
        {
            XWindowStates merged =
                (XWindowStates)((self->m_windowState &
                                 ~(XWindowStates)(XWindowState_Maximized |
                                                  XWindowState_FullScreen)) |
                                (XWindowStates)savedState);
            XWidget_setWindowState(self, merged);
        }
        XWidget_setGeometry(self, frame.x, frame.y, frame.width, frame.height);
        self->m_normalGeometry = normal;
    }
    return true;
}

#endif /* XByteArray_ON */

/* ==================== 尺寸约束 ==================== */

XSize XWidget_minimumSize(const XWidget* self)
{
    XSize out;
    if (!self) { XSize_init(&out, 0, 0); return out; }
    out = self->m_minimumSize;
    return out;
}

void XWidget_setMinimumSize(XWidget* self, int w, int h)
{
    xwidget_setMinimumSize_impl(self, w, h, true);
}

void XWidget_setMinimumSizeQuiet(XWidget* self, int w, int h)
{
    xwidget_setMinimumSize_impl(self, w, h, false);
}

/**
 * @brief 设置最小尺寸约束的内核（notifyParent=是否通知父布局重排）。
 * @details [2026-11-11 布局自激活锁根修·约束回写]
 *          notifyParent=false 用于「布局解算过程中的约束回写」：
 *          XLayout_activate 的 SetMinimumSize / SetFixedSize /
 *          SetMinAndMaxSize 分支会把布局算出的合计最小尺寸回写宿主控件。
 *          若该回写通知父布局，则：回写 → invalidate(父布局) → 父布局
 *          重算 → 又回写 → …，且这条通知**绕过了** activate 尾部那道
 *          「合计提示真变了才通知父级」的闸（板端 2026-11-01 根修所加）
 *          ⇒ 闭环重建。
 *          [现场实证 2026-11-11] HSF 客户端历史页：act=1500/3 秒、
 *          skip=0、inval=10 万/3 秒、solveAvg=1.9ms ⇒ 布局解算吃满
 *          CPU ⇒ 事件循环没空处理 socket 事件 ⇒ 服务端一直在推但界面
 *          冻结在最后一帧，表现为「数据全挂了」。
 *          [与 Qt 的一致性] Qt 6.8 QWidget::setMinimumSize →
 *          updateGeometry() 只给宿主发 LayoutRequest，**不** invalidate
 *          父布局；父级重排的通知在 Qt 里由 QLayout::activate 尾部统一
 *          负责（qlayout.cpp:1063 `mw->updateGeometry()`）。
 */
static void xwidget_setMinimumSize_impl(XWidget* self, int w, int h,
                                        bool notifyParent)
{
    int minW, minH;
    bool resized;
    if (!self) return;
    /* Qt 使用 QWIDGETSIZE_MAX 表示未设置的最小尺寸。 */
    if (w == XWIDGET_MAX_SIZE) w = 0;
    if (h == XWIDGET_MAX_SIZE) h = 0;
    minW = XWidget_clampSize(w, 0, XWIDGET_MAX_SIZE);
    minH = XWidget_clampSize(h, 0, XWIDGET_MAX_SIZE);
    if (self->m_minimumSize.width == minW &&
        self->m_minimumSize.height == minH)
        return;
    self->m_minimumSize.width = minW;
    self->m_minimumSize.height = minH;
#if XWINDOW_ON
    if (self->m_isWindow && self->m_windowHandle) {
        XWindow_setMinimumSize((XWindow*)self->m_windowHandle,
                               &self->m_minimumSize);
    }
#endif /* XWINDOW_ON */
    if (self->m_windowRect.width < minW || self->m_windowRect.height < minH) {
        /* [约束归布局 2026-10-17] 布局托管控件（自身或父级挂布局）不
         * 自动 grow：尺寸分配是父布局的职权（对标 Qt——QWidget::
         * setMinimumSize 只存储约束，几何经 updateGeometry 由父布局
         * 重排决定）。此前自动 resize 与布局分配打架：布局激活的
         * SetDefault 回写把布局合计最小尺寸强加宿主（横停靠时
         * midHost 被撑到 692>606 分配值），状态栏被顶出窗口、导航
         * 条盖住状态栏（DDE 拖边目验实证）。无布局控件保留 grow
         * 便利（独立控件无分配者）。 */
        XWidget* layParent = XWidget_parentWidget(self);
        bool managed = self->m_layout != NULL ||
                       (layParent && layParent->m_layout != NULL);
        if (!managed) {
            resized = XWidget_testAttribute(self, XWidgetAttribute_Resized);
            XWidget_resize(self,
                           self->m_windowRect.width < minW ? minW : self->m_windowRect.width,
                           self->m_windowRect.height < minH ? minH : self->m_windowRect.height);
            XWidget_attrSet(&self->m_attributes, XWidgetAttribute_Resized, resized);
        }
    }
    /* [度量缓存 2026-10-17] 尺寸约束变化触发所在布局失效+重排（对标 Qt
     * setMinimumSize→updateGeometrySize→layout invalidate）：约束参与
     * 布局度量（min/max 参与 collectGeom 钳位），不通知则布局幂等早退
     * 跳过重分布——demo_navUpdatePanel「先 activate 后 setMin/Max 再
     * activate」的二次激活即被早退吞掉，下停靠导航条错位实证。
     * [定尺外门 2026-10-31 对齐 qwidget.cpp:3984] forceUpdate=「改后是否
     * 定尺」：定尺控件（min==max 两轴）按 Qt 口径强制通知，非定尺控件
     * 走 helper 的外门常规放行。
     * [静默路径 2026-11-11 布局自激活锁根修] notifyParent=false 时
     * **不通知父布局**：布局解算过程中的约束回写若通知父布局，会绕过
     * activate 尾部「合计提示真变了才通知父级」的闸 ⇒ 闭环重建
     * （现场：客户端历史页 inval=10 万/3 秒、skip=0、CPU 吃满 ⇒ 界面
     * 冻结在最后一帧，表现为「数据全挂了」）。父级通知由 activate
     * 尾部统一负责。 */
    if (notifyParent) {
        xwidget_updateGeometry_helper(
            self, self->m_minimumSize.width == self->m_maximumSize.width &&
                  self->m_minimumSize.height == self->m_maximumSize.height);
    }
}

void XWidget_setMinimumSizeSize(XWidget* self, const XSize* size)
{
    if (!self || !size) return;
    XWidget_setMinimumSize(self, size->width, size->height);
}

int XWidget_minimumWidth(const XWidget* self)
{ return XWidget_minimumSize(self).width; }

int XWidget_minimumHeight(const XWidget* self)
{ return XWidget_minimumSize(self).height; }

void XWidget_setMinimumWidth(XWidget* self, int w)
{ if (self) XWidget_setMinimumSize(self, w, self->m_minimumSize.height); }

void XWidget_setMinimumHeight(XWidget* self, int h)
{ if (self) XWidget_setMinimumSize(self, self->m_minimumSize.width, h); }

XSize XWidget_maximumSize(const XWidget* self)
{
    XSize out;
    if (!self) { XSize_init(&out, XWIDGET_MAX_SIZE, XWIDGET_MAX_SIZE); return out; }
    out = self->m_maximumSize;
    return out;
}

void XWidget_setMaximumSize(XWidget* self, int w, int h)
{
    xwidget_setMaximumSize_impl(self, w, h, true);
}

void XWidget_setMaximumSizeQuiet(XWidget* self, int w, int h)
{
    xwidget_setMaximumSize_impl(self, w, h, false);
}

/**
 * @brief 设置最大尺寸约束的内核（notifyParent=是否通知父布局重排）。
 * @details [2026-11-11 布局自激活锁根修·约束回写] 同
 *          @ref xwidget_setMinimumSize_impl：布局解算过程中的约束回写
 *          **不通知父布局**，父级通知由 XLayout_activate 尾部统一负责。
 */
static void xwidget_setMaximumSize_impl(XWidget* self, int w, int h,
                                        bool notifyParent)
{
    int maxW, maxH;
    bool resized;
    if (!self) return;
    maxW = XWidget_clampSize(w, 0, XWIDGET_MAX_SIZE);
    maxH = XWidget_clampSize(h, 0, XWIDGET_MAX_SIZE);
    if (self->m_maximumSize.width == maxW &&
        self->m_maximumSize.height == maxH)
        return;
    self->m_maximumSize.width = maxW;
    self->m_maximumSize.height = maxH;
#if XWINDOW_ON
    if (self->m_isWindow && self->m_windowHandle) {
        XWindow_setMaximumSize((XWindow*)self->m_windowHandle,
                               &self->m_maximumSize);
    }
#endif /* XWINDOW_ON */
    if (self->m_windowRect.width > maxW || self->m_windowRect.height > maxH) {
        /* [约束归布局 2026-10-17] 同 setMinimumSize：托管控件 shrink
         * 也归父布局重排决定，不在此同步强改几何。 */
        XWidget* layParent = XWidget_parentWidget(self);
        bool managed = self->m_layout != NULL ||
                       (layParent && layParent->m_layout != NULL);
        if (!managed) {
            resized = XWidget_testAttribute(self, XWidgetAttribute_Resized);
            XWidget_resize(self,
                           self->m_windowRect.width > maxW ? maxW : self->m_windowRect.width,
                           self->m_windowRect.height > maxH ? maxH : self->m_windowRect.height);
            XWidget_attrSet(&self->m_attributes, XWidgetAttribute_Resized, resized);
        }
    }
    /* [度量缓存 2026-10-17] 同 setMinimumSize：约束变化通知布局重排。
     * [定尺外门 2026-10-31] forceUpdate=「改后是否定尺」（qwidget.cpp:4043）。
     * [静默路径 2026-11-11] notifyParent=false ⇒ 不通知父布局（布局解算
     * 过程中的约束回写专用；父级通知由 activate 尾部统一负责）。 */
    if (notifyParent) {
        xwidget_updateGeometry_helper(
            self, self->m_minimumSize.width == self->m_maximumSize.width &&
                  self->m_minimumSize.height == self->m_maximumSize.height);
    }
}

void XWidget_setMaximumSizeSize(XWidget* self, const XSize* size)
{
    if (!self || !size) return;
    XWidget_setMaximumSize(self, size->width, size->height);
}

int XWidget_maximumWidth(const XWidget* self)
{ return XWidget_maximumSize(self).width; }

int XWidget_maximumHeight(const XWidget* self)
{ return XWidget_maximumSize(self).height; }

void XWidget_setMaximumWidth(XWidget* self, int w)
{ if (self) XWidget_setMaximumSize(self, w, self->m_maximumSize.height); }

void XWidget_setMaximumHeight(XWidget* self, int h)
{ if (self) XWidget_setMaximumSize(self, self->m_maximumSize.width, h); }

XSize XWidget_baseSize(const XWidget* self)
{
    XSize out;
    /* 对标 Qt 6.8（qwidget.cpp:3896-3901）：baseSize 默认 (0,0)，
     * "未设置" 与 "设置为 0" 同义。此前本实现用 (-1,-1) 表达未设置，
     * 与 Qt 口径不一致（跨端移植代码会误判）。 */
    if (!self) { XSize_init(&out, 0, 0); return out; }
    out = self->m_baseSize;
    return out;
}

void XWidget_setBaseSize(XWidget* self, int w, int h)
{
    if (!self) return;
    self->m_baseSize.width = w;
    self->m_baseSize.height = h;
    /* 对标 Qt 6.8（qwidget.cpp:4083-4090 → 3937-3957）：baseSize 经
     * setConstraints_sys 送进平台窗口的 size hints。本实现此前只写本地
     * 字段，平台侧 XWindow_setBaseSize（XWindow.h:872）全仓零调用 →
     * 两个值完全惰性、平台接口是死代码。此处补转发（窗口控件）。 */
#if XWINDOW_ON
    if (self->m_isWindow && self->m_windowHandle) {
        XSize size;
        XSize_init(&size, w, h);
        XWindow_setBaseSize((XWindow*)self->m_windowHandle, &size);
    }
#endif /* XWINDOW_ON */
}

void XWidget_setBaseSizeSize(XWidget* self, const XSize* size)
{
    if (!self || !size) return;
    XWidget_setBaseSize(self, size->width, size->height);
}

XSize XWidget_sizeIncrement(const XWidget* self)
{
    XSize out;
    if (!self) { XSize_init(&out, 0, 0); return out; }
    out = self->m_sizeIncrement;
    return out;
}

void XWidget_setSizeIncrement(XWidget* self, int w, int h)
{
    if (!self) return;
    self->m_sizeIncrement.width = w;
    self->m_sizeIncrement.height = h;
    /* 对标 Qt 6.8（qwidget.cpp:4083-4090 → 3937-3957）：sizeIncrement
     * 与 baseSize 同路送进平台窗口 size hints；平台侧
     * XWindow_setSizeIncrement（XWindow.h:879）此前同为死代码。 */
#if XWINDOW_ON
    if (self->m_isWindow && self->m_windowHandle) {
        XSize size;
        XSize_init(&size, w, h);
        XWindow_setSizeIncrement((XWindow*)self->m_windowHandle, &size);
    }
#endif /* XWINDOW_ON */
}

void XWidget_setSizeIncrementSize(XWidget* self, const XSize* size)
{
    if (!self || !size) return;
    XWidget_setSizeIncrement(self, size->width, size->height);
}

/** @brief SizeHint 基类默认实现（`VX*` 槽体，注册于虚表默认槽；
 *         对标 QWidget::sizeHint 基类行为）：有布局取布局合计提示，
 *         否则读 m_sizeHint 缓存（既有控件的推送式写法由此保持兼容）。
 *         内容驱动的控件覆盖本槽实时计算。按《api命名风格》约束：
 *         业务逻辑只放 `VX*` 槽体；对外唯一入口是分派
 *         `XWidget_sizeHint_base`；子类槽内回落父类实现用
 *         `XClass_Parent(XWidget, EXWidget_SizeHint, ...)`（2026-11-12
 *         命名契约整改：原 `_base` 误装业务实现、无后缀
 *         `XWidget_sizeHint` 与之构成同义双入口，均已按契约收敛）。 */
static XSize VXWidget_sizeHint(const XWidget* self)
{
    XSize out;
    if (!self) { XSize_init(&out, -1, -1); return out; }
#if XLAYOUT_ON
    if (self->m_layout)
        return XLayout_totalSizeHint(self->m_layout);
#endif /* XLAYOUT_ON */
    out = self->m_sizeHint;
    return out;
}

/** @brief 查询尺寸提示（虚函数**调度入口**，对标 QWidget::sizeHint）：
 *         只查虚表分派（EXWidget_SizeHint 槽；基类默认槽为
 *         VXWidget_sizeHint，子类可经 XVTABLE_OVERLOAD_DEFAULT 覆盖），
 *         不含业务逻辑——《api命名风格》`*_base` 契约。子类覆盖槽内
 *         需回落基类值用 `XClass_Parent(XWidget, EXWidget_SizeHint,
 *         XSize (*)(const XWidget*))(self)`，不得调本函数（经自身虚表
 *         再入 → 无限递归）。
 * @param  self 目标控件；可为 NULL。
 * @return 尺寸提示；空指针/无槽位返回 (-1,-1)。 */
XSize XWidget_sizeHint_base(const XWidget* self)
{
    XSize out;
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), ""))
    {
        XSize_init(&out, -1, -1);
        return out;
    }
    return XClassGetVirtualFunc(self, EXWidget_SizeHint,
                                XSize (*)(const XWidget*))(self);
}

/** @brief MinimumSizeHint 基类默认实现（`VX*` 槽体；命名契约同上）。 */
static XSize VXWidget_minimumSizeHint(const XWidget* self)
{
    XSize out;
    if (!self) { XSize_init(&out, -1, -1); return out; }
#if XLAYOUT_ON
    if (self->m_layout)
        return XLayout_totalMinimumSize(self->m_layout);
#endif /* XLAYOUT_ON */
    out = self->m_minimumSizeHint;
    return out;
}

/** @brief 查询最小尺寸提示（虚函数**调度入口**，对标
 *         QWidget::minimumSizeHint；`*_base` 契约同上）。
 * @param  self 目标控件；可为 NULL。
 * @return 最小尺寸提示；空指针/无槽位返回 (-1,-1)。 */
XSize XWidget_minimumSizeHint_base(const XWidget* self)
{
    XSize out;
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), ""))
    {
        XSize_init(&out, -1, -1);
        return out;
    }
    return XClassGetVirtualFunc(self, EXWidget_MinimumSizeHint,
                                XSize (*)(const XWidget*))(self);
}

/* [2026-11-13 合并补实现] 非虚快捷入口（XWidget.h 声明）：直转 base。
 * 远端 qt-align 施工的 XLayout.c qSmartMinSize 调用它们，而 push 时
 * XWidget.h/XWidget.c 未同步带上 ⇒ 拉取方编译报隐式声明。 */
XSize XWidget_sizeHint(const XWidget* self)
{
    return XWidget_sizeHint_base(self);
}

XSize XWidget_minimumSizeHint(const XWidget* self)
{
    return XWidget_minimumSizeHint_base(self);
}

void XWidget_setSizeHint(XWidget* self, const XSize* hint)
{
    if (!self || !hint) return;
    self->m_sizeHint = *hint;
}

void XWidget_setMinimumSizeHint(XWidget* self, const XSize* hint)
{
    if (!self || !hint) return;
    if (self->m_minimumSizeHint.width == hint->width &&
        self->m_minimumSizeHint.height == hint->height)
        return;
    self->m_minimumSizeHint = *hint;
    /* [度量缓存 2026-10-17] 尺寸提示变化通知布局失效重排（对标 Qt
     * QWidget::setMinimumSizeHint→updateGeometry）。 */
    XWidget_updateGeometry(self);
}

void XWidget_setMinimumSizeHintQuiet(XWidget* self, const XSize* hint)
{
    if (!self || !hint) return;
    /* [静默写 2026-11-11 布局自激活锁根修]
     * **不通知父布局**的最小尺寸提示写入，专供「sizeHint 查询路径」使用。
     *
     * [为什么需要] sizeHint()/minimumSizeHint() 是**查询**语义：Qt 6.8
     * 的 QDateTimeEdit::sizeHint()（qdatetimeedit.cpp）只写自己的
     * d->cachedSizeHint / d->cachedMinimumSizeHint 缓存，**绝不**调
     * updateGeometry。框架原先的 XWidget_setMinimumSizeHint 会在值不等时
     * 调 XWidget_updateGeometry → 通知父布局失效重排 ⇒ 若该写入发生在
     * sizeHint 虚槽内，就形成「算提示 → 写提示 → 父布局重排 → 再算提示」
     * 的**跨事件自维持循环**（布局自激活锁）。
     *
     * [现场实证 2026-11-11] HSF 客户端主线程 100% 空转（3s 烧 4.2s
     * UserModeTime、KernelModeTime 零增长），cdb 栈稳定停在
     *   XLayout_activate → XBoxLayout_setGeometry → collectGeom →
     *   XWidget_minimumSizeHint → xdatetimeedit_updateSizeHint →
     *   XLineEdit_sizeHint → xlineedit_displayWidth
     * ⇒ 事件循环没空处理 socket 事件 ⇒ 服务端推送帧到了网卡没人取 ⇒
     * **界面冻结在最后一帧、看起来像「数据全挂了」**（服务端其实一直
     * 在推，实测 3s 收 102 帧）。同一根因也见于板端 CPU 100% 那次
     * （AGENTS.md「布局自激活锁＝板端 CPU 真根因」），只是触发点不同。
     *
     * [契约] 调用方负责在**内容真变化**时另行通知父布局（本框架用
     * XWidget_updateGeometry），查询路径只留静默写。
     */
    self->m_minimumSizeHint = *hint;
}

int XWidget_heightForWidth(const XWidget* self, int width)
{
    int height;
    XSize hint;
    if (!self) return -1;
#if XLAYOUT_ON
    if (self->m_layout &&
        XLayoutItem_hasHeightForWidth_base((const XLayoutItem*)self->m_layout))
        return XLayout_totalHeightForWidth(self->m_layout, width);
#endif /* XLAYOUT_ON */
    if (!XWidget_hasHeightForWidth(self))
        return -1;
    if (self->m_heightForWidthHandler)
        height = self->m_heightForWidthHandler((XWidget*)self, width,
                                               self->m_heightForWidthUserData);
    else {
        hint = self->m_sizeHint;
        height = hint.height;
    }
    if (height < 0) return -1;
    if (height > self->m_maximumSize.height) height = self->m_maximumSize.height;
    if (height < self->m_minimumSize.height) height = self->m_minimumSize.height;
    return height;
}

bool XWidget_hasHeightForWidth(const XWidget* self)
{
    if (!self) return false;
#if XLAYOUT_ON
    if (self->m_layout)
        return XLayoutItem_hasHeightForWidth_base(
            (const XLayoutItem*)self->m_layout);
#endif /* XLAYOUT_ON */
    return self->m_heightForWidthHandler != NULL ||
           XWidgetSizePolicy_hasHeightForWidth(&self->m_sizePolicy);
}

void XWidget_setHeightForWidthHandler(XWidget* self,
                                      XWidgetHeightForWidthHandler handler,
                                      void* userData)
{
    if (!self) return;
    self->m_heightForWidthHandler = handler;
    self->m_heightForWidthUserData = userData;
}

XWidgetSizePolicy XWidget_sizePolicy(const XWidget* self)
{
    return self ? self->m_sizePolicy : XWidgetSizePolicy_create();
}

void XWidget_setSizePolicy(XWidget* self,
                           XWidgetSizePolicyPolicy horizontal,
                           XWidgetSizePolicyPolicy vertical)
{
    XWidgetSizePolicy fresh;
    if (!self) return;
    /* [Qt 对齐 2026-12-10 两参重载＝构造全新策略后整体委托（收口原
     * 登记偏差「只改两轴」）] qwidget.h:908-909：两参重载的内联实现
     * `setSizePolicy(QSizePolicy(hor, ver))` —— 先构造**全新**策略
     * （qsizepolicy.h:62-65：Bits{0,0,hor,ver,DefaultType,0,0,0}，即
     * stretch=0/hfw=false/wfh=false/retainSizeWhenHidden=false 全字段
     * 复位、controlType=DefaultType），再委托单参重载（qwidget.cpp:
     * 10380-10385：先置 WA_WState_OwnSizePolicy，再按 operator==
     * 整字比较同值早退）。故已带 stretch/hfw/retain 的控件调两参
     * 重载时，**即使两轴不变**整体策略也不等 -> 不早退、字段复位并
     * updateGeometry。XFrame::setFrameStyle 的 OwnSizePolicy 接管闸
     * 不受影响（setSizePolicyFull 同样置位）。旧实现只改两轴保留
     * 其余字段、两轴相等即早退（原登记偏差，见 Src/XGui/Widget/
     * README.md:91），现改为等价 QSizePolicy(h,v) 构造后走
     * setSizePolicyFull（整体重建 + 全字段早退 + retain 翻转期间置
     * RetainSizeWhenHiddenChanged 放行位），与 Qt 两参重载同构；
     * 需要「只调两轴、保留其余字段」的旧口径时先取
     * XWidget_sizePolicy、改两轴后再走 XWidget_setSizePolicyFull。 */
    fresh = XWidgetSizePolicy_create_ex(horizontal, vertical,
                                        XWidgetSizePolicyControl_DefaultType);
    XWidget_setSizePolicyFull(self, &fresh);
}

void XWidget_setSizePolicyFull(XWidget* self, const XWidgetSizePolicy* policy)
{
    bool retainChanged;
    if (!self || !policy) return;
    XWidget_setAttribute(self, XWidgetAttribute_WState_OwnSizePolicy, true);
    /* [Qt 对齐 2026-11-22] 完整策略同值早退（qwidget.cpp:10383-10385：
     * `setAttribute(Qt::WA_WState_OwnSizePolicy); if (policy ==
     * d->size_policy) return;`）。QSizePolicy::operator== 逐字段比较
     * （horizontal/vertical policy、controlType、两轴 stretch、
     * hasHeightForWidth/hasWidthForHeight、retainSizeWhenHidden），
     * XWidgetSizePolicy_isEqual 为同口径实现。 */
    if (XWidgetSizePolicy_isEqual(&self->m_sizePolicy, policy)) return;
    /* [Qt 对齐 2026-10-31 retainSizeWhenHiddenChanged 口径（qwidget.cpp:
     * 10379-10392）]：retain 位翻转期间置内部标志，让**隐藏**控件的
     * updateGeometry 三合取守卫（isHidden && !retain && !retainChanged）
     * 放行——隐藏但保留尺寸语义刚变化的控件仍占布局空间，必须通知；
     * updateGeometry 返回后即清位（Qt 同样调用后立即清）。 */
    retainChanged =
        XWidgetSizePolicy_retainSizeWhenHidden(&self->m_sizePolicy) !=
        XWidgetSizePolicy_retainSizeWhenHidden(policy);
    if (retainChanged)
        XWidget_setAttribute(self,
                             XWidgetAttribute_RetainSizeWhenHiddenChanged,
                             true);
    self->m_sizePolicy = *policy;
    XWidget_updateGeometry(self);
    if (retainChanged)
        XWidget_setAttribute(self,
                             XWidgetAttribute_RetainSizeWhenHiddenChanged,
                             false);
}

/* ==================== 控件树与命中测试 ==================== */

XWidget* XWidget_parentWidget(const XWidget* self)
{
    XObject* parent;
    if (!self) return NULL;
    /* 根因防护（批次七方向 b 的收口）：绕过控件 API 直接
       XObject_setParent((XObject*)widget, 非控件) 后，父链上的
       m_parent 不是 XWidget 布局；此处盲转会按 XWidget* 读
       m_layout/m_visible 等越界字段（悬挂风险）。读前校验
       m_is_widget，非控件父一律视同无父控件返回 NULL；正常路径
       （XWidget_init/XWidget_setParent 已归一化）行为零变化。 */
    parent = XObject_parent((XObject*)self);
    return (parent && parent->m_is_widget) ? (XWidget*)parent : NULL;
}

void XWidget_setParent(XWidget* self, XWidget* parent, XWidgetFlags flags)
{
    XWidget* oldParent;
    bool parentChanged;
    bool wasWindow;
    if (!self) return;
    /* 根因防护（同 XWidget_init）：创建后重挂父也必须校验 m_is_widget，
       否则裸 XWindow 等非控件对象经此挂父后，父链遍历仍会把非控件
       结构体按 XWidget* 解引用（越界读 m_layout/m_visible 等）。 */
    if (parent && !((const XObject*)parent)->m_is_widget)
        parent = NULL;
    /* QWidget 禁止把控件设置为自身或其后代；C 接口采用安全返回，
     * 避免破坏 XObject 的父子链。 */
    if (self == parent) return;
    oldParent = XWidget_parentWidget(self);
    parentChanged = oldParent != parent;
    if (parentChanged) {
        /* 对标 Qt 6.8 `QWidget::setParent`（qwidget.cpp:10694-10740 原文）：
         *   if (wasCreated) { if (!testAttribute(WA_WState_Hidden)) hide();
         *                     setAttribute(WA_WState_ExplicitShowHide, false); }
         * 本机 Qt 6.8.0 + offscreen 实测：
         *   - 可见子件换挂到**可见**新父 → isVisible()=0 且 isHidden()=1，
         *     必须再 show() 才重新可见；
         *   - 从未 show 的子件换挂到可见父 → 仍不可见。
         * 即「换父后保持不可见、须显式 show」，不是「挂到可见父就自动恢复」。
         * 此前注释声称会按 showChildren 恢复，与 Qt 实测相反，已订正。 */
        if (self->m_visible)
            XWidget_setVisible(self, false);
    }
    wasWindow = (self->m_isWindow != 0);
    self->m_windowFlags = flags;
    if (!parent && !(flags & (XWidgetFlags)XWindowType_Window))
        self->m_windowFlags |= (XWidgetFlags)XWindowType_Window;
    /* 对标 Qt：Qt::Popup 即窗口（见 XWidget_init 同规则注释）。 */
    self->m_isWindow = (!parent ||
                        (flags & (XWidgetFlags)XWindowType_Window) ||
                        (flags & (XWidgetFlags)XWindowType_Popup)) ? 1 : 0;
    /* 从顶层降级为子控件时释放其桥接窗口；setParent 可在控件自身
       事件/信号发射帧内被调用（父级处理器内重挂父即在其自身派发栈上
       删窗口），窗口结构体延迟回收（defer=true），同步删 UAF（对标
       Qt deleteLater 语义）。 */
    if (wasWindow && !self->m_isWindow)
        XWidget_destroyWindow(self, true);
#if XAPPLICATION_ON && XGUIAPPLICATION_ON
    if (wasWindow && !self->m_isWindow)
        XApplication_unregisterTopLevelWidget(self);
    else if (!wasWindow && self->m_isWindow)
    {
        /* [顶层化建窗 2026-10-31] 脱靠转顶层（parent==NULL）时桥接窗口
         * 尚未创建（建窗惰性，XWidget_createWindow），而顶层窗口登记取
         * 的是**当时的窗口对象** ⇒ 登记进表的是建窗前的旧窗口（或 NULL）：
         *   ①present 用陈旧窗口落板（真机铁证：present 轨迹
         *     fbOrigin=(632,140) 恒为停靠旧位，而控件句柄几何已同步到
         *     新位）⇒ 旧位每帧被重画 ⇒ 拖动残影；
         *   ②句柄缺失使「腾空区还原」等按句柄取源的路径整段早退
         *     （真机：restoreExposeStrips 从未被调用）。
         * 修法：**先建窗并同步几何，再登记顶层窗口**——登记必须拿到
         * 当前句柄。对标 Qt：QWidget 转窗口时 native window 随之创建、
         * 几何立即生效（qwidget.cpp setParent_sys → createWindow +
         * setGeometry_sys）。 */
        if (!self->m_windowHandle)
            XWidget_createWindow(self);
        if (self->m_windowHandle)
            XWidget_syncWindowGeometry(self);
        XApplication_registerTopLevelWidget(self);
    }
#endif
    /* [批3 new-code#11 2026-11-06] 旧顶层捕获随跨窗门一并删除：
     * Qt 判据仅 `newParent && isAncestorOf(focusWidget()) &&
     * !(f & Qt::Window)`（qwidget.cpp:10775-10776），**不含**
     * oldTop != newTop ——同窗口内重挂持焦子树同样清焦（子链折进新
     * 父的焦点链，旧链失配）。此前 X 多出的跨窗门让同窗重挂保留焦
     * 点；旧顶层变量（行为#88 取旧值注释）随之无用途，删除。 */
    XObject_setParent((XObject*)self, parent ? (XObject*)parent : NULL);
    if (parentChanged && parent) {
        /* 对标 Qt QWidgetPrivate::setParent_sys（qwidget.cpp:10925-11035，
         * 全程不写 data.crect）：换父后位置与尺寸完整保留。原「移到
         * (0,0)」系误标（Qt 源码/文档均无此行为），曾把 wrapTabPage
         * 重挂的滚动条几何打回原点（第一轮 #47 根因）。本修复曾在
         * stash pop 合并中被远端批次覆盖丢失，此次重新摘除。 */
    }
    /* 对标 Qt 6.8（qwidget.cpp:10826-10831）：换父后按**新父**的
     * isEnabled()/updatesEnabled() **双向**传播
     * （setEnabled_helper(parent?parent->isEnabled():true) /
     * setUpdatesEnabled_helper(parent?parent->updatesEnabled():true)；
     * 非窗口控件；尊重 ForceDisabled/ForceUpdatesDisabled）。
     * 【批3 fix-verify#5 2026-11-06】此前本函数只有「父禁用→子禁用」
     * 单向分支：从禁用父换挂使能父的控件永久滞留禁用/冻结（Qt helper
     * 双向传播被漏掉）。补 else 分支走公开入口（递归核自带父守卫、
     * 属性位与子树传播，见 qwidget.cpp:1818-1841 对位实现），子自身
     * 显式 ForceDisabled 时保持显式禁用。 */
    if (parent && !self->m_isWindow) {
        bool parentEnabled = XWidget_isEnabled(parent);
        bool parentUpdates = XWidget_updatesEnabled(parent);
        if (!parentEnabled) {
            if (!XWidget_attrTest(&self->m_attributes,
                                  XWidgetAttribute_ForceDisabled)) {
                self->m_enabled = 0;
                XWidget_attrSet(&self->m_attributes,
                                XWidgetAttribute_Disabled, true);
            }
        } else if (!XWidget_attrTest(&self->m_attributes,
                                     XWidgetAttribute_ForceDisabled)) {
            /* 父使能：从禁用父换挂后恢复（Qt setEnabled_helper(true)
             * 同款，向子树传播；同值早退使无变化路径零开销）。 */
            XWidget_setEnabled(self, true);
        }
        if (!parentUpdates) {
            if (!XWidget_attrTest(&self->m_attributes,
                                  XWidgetAttribute_UpdatesDisabled)) {
                self->m_updatesEnabled = 0;
            }
        } else if (!XWidget_attrTest(&self->m_attributes,
                                     XWidgetAttribute_UpdatesDisabled)) {
            /* 父解冻：从冻结父换挂后恢复（Qt
             * setUpdatesEnabled_helper(true) 同款，递归到孙控件）。 */
            XWidget_setUpdatesEnabled(self, true);
        }
    }
    /* 对标 Qt 6.8（qwidget.cpp:10775-10776）：焦点控件若是**被移动控件
     * 的后代**，换父时显式 clearFocus（新父焦点链重排）。判据仅
     * newParent && isAncestorOf(focusWidget()) && !(f & Qt::Window)
     * ——【批3 new-code#11 2026-11-06】去掉 oldTop != newTop 跨窗门，
     * 同窗口内重挂持焦子树也清焦；保留 isAncestor 与「self 未变窗口」
     * （!self->m_isWindow）条件。 */
    if (g_focusWidget && parentChanged && parent && !self->m_isWindow &&
        XWidget_isAncestor(self, g_focusWidget))
        XWidget_clearFocusBase(g_focusWidget, XFocusReason_Other);
    /* 父链变化后重算生效可见状态。 */
    {
        bool newVisible = self->m_explicitShow;
        XWidget* p = (XWidget*)XObject_parent((XObject*)self);
        /* [自动可见 2026-10-29] 对标 Qt QWidget::setParent：换到可见父后
         * 自动可见（除非被显式隐藏过——Qt 的 WA_WState_ExplicitShowHide
         * 对位本框架的 WState_Hidden 显式位）。 */
        if (!self->m_isWindow && p && p->m_visible &&
            !XWidget_attrTest(&self->m_attributes,
                              XWidgetAttribute_WState_Hidden))
            self->m_explicitShow = 1;
        newVisible = self->m_explicitShow;
        if (!self->m_isWindow) {
            if (p && !p->m_visible) newVisible = false;
        }
        self->m_visible = newVisible ? 1 : 0;
    }
#if XAPPLICATION_ON && XGUIAPPLICATION_ON
    if (self->m_isWindow)
        XApplication_registerTopLevelWidget(self);
#endif
#if XWINDOW_ON && XACCESSIBLE_ON
    XPlatformAccessibility_notifyWidget(XAccessibleEvent_StateChanged, self);
#endif
    /* 【批3 missed#5 2026-11-06】真实换父收尾直发 ParentChange：Qt
     * 对一切真实换父必发（qwidget.cpp:10845
     * `QCoreApplication::sendEvent(this, &e)`，e=QEvent::ParentChange）。
     * XObject_setParent 内两处 PARENT_ABOUT_TO_CHANGE/PARENT_CHANGE
     * 发送被 m_receive_parent_events 标志门控，而该标志全仓只有
     * XObject.h:57 声明 + XObject.c:365/394 读取、零写点（恒 0）→
     * 发送不可达，XFrame.c:456 的 ParentChange 消费分支（重算边框
     * 宽度）成死分支。按定裁收敛在控件侧直发（不动 XObject 标志，
     * 避免影响非控件对象）；XWidget_sendEvent 走控件虚表 →
     * VXFrame_event 恢复消费。 */
    if (parentChanged) {
        XEvent event;
        XEvent_init(&event, XEVENT_TYPE_PARENT_CHANGE);
        XWidget_sendEvent(self, &event);
    }
}

void XWidget_setParent_2(XWidget* self, XWidget* parent)
{
    XWidgetFlags flags;
    if (!self) return;
    /* QWidget::setParent(QWidget*) 对同一父控件直接返回。 */
    if (XWidget_parentWidget(self) == parent) return;
    /* QWidget::setParent(QWidget*) 传递 windowFlags() 去除
     * Qt::WindowType_Mask；否则顶层控件重新挂接后仍会被识别为窗口。 */
    flags = self->m_windowFlags & (XWidgetFlags)~0xffu;
    XWidget_setParent(self, parent, flags);
}

XWidget* XWidget_childAt(const XWidget* self, const XPoint* point)
{
    const XVector* children;
    size_t n;
    size_t i;
    if (!self || !point) return NULL;
    if (self->m_mask.count > 0 && self->m_mask.rects &&
        !XWidget_testAttribute(self, XWidgetAttribute_MouseNoMask) &&
        !XRegion_contains(&self->m_mask, point->x, point->y))
        return NULL;
    children = XObject_children((XObject*)self);
    n = children ? XVector_size_base((const XContainer*)children) : 0;
    /* 逆序命中：后入栈的子控件绘制在上层（对标 Qt 子控件 Z 序）。 */
    for (i = n; i > 0; --i) {
        XObject* child = *(XObject**)XVector_at_base(children, (int64_t)(i - 1));
        XWidget* widget;
        XPoint local;
        XWidget* deep;
        if (!child || !child->m_is_widget) continue;
        widget = (XWidget*)child;
        /* 对标 Qt 6.8 QWidgetPrivate::childAtRecursiveHelper：只跳过
         * isHidden()（显式隐藏位 WA_WState_Hidden）与窗口型子控件，
         * 不要求生效可见（isVisible 含父链）——父窗口未 show 时命中
         * 测试仍按几何进行，事件投递路径（可见窗口内）等价。
         * 窗口型子控件（XMenu/XComboPopupView 等 Popup 子窗口）有
         * 自己的原生窗口与派发链，几何在弹出前停留在预置位
         * (0,0,640,480)：不跳过时窗口内命中测试被其吞掉——
         * XMainWindow 菜单栏点击实测被覆盖其上的隐藏 menuFile/
         * menuHelp 命中，文件菜单永远弹不出（问题 #34）。
         * 【透明控件跳过 2026-11-05】对标 Qt（qwidget.cpp:10491）：跳过
         * WA_TransparentForMouseEvents 的控件——此前 X 只在事件派发层
         * 跳过并上抛父控件，childAt 仍返回它 → 点击落到透明控件而不是
         * 其下方兄弟。 */
        if (widget->m_isWindow ||
            XWidget_testAttribute(widget, XWidgetAttribute_WState_Hidden) ||
            XWidget_testAttribute(widget,
                                  XWidgetAttribute_TransparentForMouseEvents))
            continue;
        /* [命中坐标系再修 2026-10-19] m_windowRect 为**父相对矩形**
         * （XWidget.h:565 契约；绘制链按父系逐层平移即证）。上一版
         * 「窗口绝对系根修」（同日早前）把父相对矩形当窗口系用：
         * containment 与递归传参都不做层间换算——嵌套偏移（导航面板=
         * 中段分割器内两级 (0,0)/(0,30) + 内容区 (0,68) 一级）下命中
         * 点逐层错位，XTEST 实测导航钮/内容区按钮/从站页全部落空、
         * 按下冒泡到窗口根（XGuiWindowDemo 目验失败项①根因；探针实
         * 证：点击窗内 (70,180) 命中真实窗位 y≈269 的分组标签）。修=
         * containment 仍用当前系点对子矩形（同系无错），递归前把点
         * 平移进子坐标系（parent相对语义下的标准 childAt）。原「从站
         * 页滚动内容 XTableWidget 双击不命中」若仍复现，属滚动内容
         * m_windowRect 未随滚动偏移维护的独立几何问题，不应以全局坐
         * 标系错配为代价绕行。 */
        if (!XRect_contains(&widget->m_windowRect, point->x, point->y)) continue;
        {
            XPoint childPoint;
            childPoint.x = point->x - widget->m_windowRect.x;
            childPoint.y = point->y - widget->m_windowRect.y;
            deep = XWidget_childAt(widget, &childPoint);
        }
        if (deep) return deep;
        /* 【遮罩排除 vs 无子命中 2026-11-05】deep==NULL 有两种成因：
         *   ① 子控件自身有遮罩且该点不在遮罩内（子控件拒绝命中）；
         *   ② 子控件确实没有命中任何后代（点落在子控件自身空白处）。
         * 此前两者不可区分，一律返回子控件 → 违反 XWidget.h:1146-1147
         * 自述的「区域外的点不命中该控件及后代」，且与 Qt 行为相反
         * （qwidget.cpp:10501-10502：遮罩排除时 continue 试下一个兄弟）。
         * 判据：子控件有遮罩且该点不在其遮罩内 → continue（试下一兄弟）；
         * 否则返回子控件本体。 */
        if (widget->m_mask.count > 0 && widget->m_mask.rects &&
            !XWidget_testAttribute(widget, XWidgetAttribute_MouseNoMask)) {
            XPoint childPoint;
            childPoint.x = point->x - widget->m_windowRect.x;
            childPoint.y = point->y - widget->m_windowRect.y;
            if (!XRegion_contains(&widget->m_mask, childPoint.x,
                                  childPoint.y))
                continue;
        }
        return widget;
    }
    return NULL;
}

XWidget* XWidget_childAt_2(const XWidget* self, int x, int y)
{
    XPoint point;
    XPoint_init(&point, x, y);
    return XWidget_childAt(self, &point);
}

XWidget* XWidget_childAtGlobal(const XWidget* self, const XPoint* globalPoint)
{
    XPoint local;
    if (!self || !globalPoint) return NULL;
    local = XWidget_mapFromGlobal(self, globalPoint);
    return XWidget_childAt(self, &local);
}


/* ==================== 遮罩（对标 QWidget::mask/setMask/clearMask） ==================== */

XRegion XWidget_mask(const XWidget* self)
{
    XRegion out;
    XRegion_init(&out);
    if (self)
        XRegion_copy(&self->m_mask, &out);
    return out;
}

const XRegion* XWidget_mask_const(const XWidget* self)
{
    /* 只读借用版：直接返回控件内部遮罩区域的 const 指针（零拷贝）。
     * 调用方不得释放/修改；setMask/setMask_2/clearMask 后指针失效。 */
    if (!self) return NULL;
    return &self->m_mask;
}

bool XWidget_hasMask(const XWidget* self)
{
    return self && self->m_mask.count > 0;
}

void XWidget_setMask(XWidget* self, const XRegion* region)
{
    bool nowEmpty;
    bool wasEmpty;
    XRegion oldMask;
    if (!self) return;
    wasEmpty = self->m_mask.count <= 0;
    nowEmpty = (!region || region->count <= 0);
    /* 保留旧遮罩快照：用于算「让出」的新露区域（父级需重画）。 */
    XRegion_init(&oldMask);
    XRegion_copy(&self->m_mask, &oldMask);
    if (!nowEmpty)
        XRegion_copy(region, &self->m_mask);
    else
        XRegion_clear(&self->m_mask);
    /* 空态变化或两次均为非空（可能内容不同）都触发刷新并同步原生窗口。 */
    if ((wasEmpty != nowEmpty) || (!wasEmpty && !nowEmpty)) {
        if (self->m_isWindow && self->m_windowHandle)
            XWindow_setMask((XWindow*)self->m_windowHandle,
                            nowEmpty ? NULL : &self->m_mask);
        XWidget_update(self);
        /* 对标 Qt 6.8（qwidget.cpp:13144-13152）：遮罩缩小后把「让出」的
         * 新露区域并入**父控件**的 update（此前只失效自身 → 父上残留旧
         * 像素，是可见视觉缺陷）。非窗口控件按 (rect() - newMask) 折算到
         * 父坐标（加 m_windowRect.x/y）。 */
        if (!self->m_isWindow) {
            XWidget* parent = XWidget_parentWidget(self);
            if (parent) {
                XRegion exposed;
                XRect full;
                XRegion_init(&exposed);
                XRect_init(&full, 0, 0, self->m_windowRect.width,
                           self->m_windowRect.height);
                XRegion_addRect(&exposed, &full);
                if (nowEmpty) {
                    /* 遮罩被清除 → 整块区域让出。 */
                } else {
                    XRegion masked;
                    XRegion_init(&masked);
                    XRegion_copy(&self->m_mask, &masked);
                    XRegion_subtracted(&exposed, &masked, &exposed);
                    XRegion_deinit(&masked);
                }
                if (exposed.count > 0) {
                    int i;
                    for (i = 0; i < exposed.count; ++i) {
                        XRect r = exposed.rects[i];
                        r.x += self->m_windowRect.x;
                        r.y += self->m_windowRect.y;
                        XWidget_updateRect(parent, &r);
                    }
                }
                XRegion_deinit(&exposed);
            }
        }
    }
    XRegion_deinit(&oldMask);
}

void XWidget_clearMask(XWidget* self)
{
    if (!self) return;
    XWidget_setMask(self, NULL);
}

void XWidget_setMask_2(XWidget* self, const XBitmap* bitmap)
{
    XRegion region;
    XImage image;
    int width;
    int height;
    int y;
    bool hasImage = false;
    if (!self) return;
    /* 对标 Qt 6.8（qwidget.cpp:13193）：setMask(const QBitmap&) ≡
     * setMask(QRegion(bitmap))，QRegion(bitmap) 由位图中**置位像素**
     * （color1）逐像素构成（qregion.cpp:3851-3858）。位图为空（NULL 或
     * 零尺寸）时等价清除遮罩。 */
    if (!bitmap) {
        XWidget_setMask(self, NULL);
        return;
    }
    width = XPixmap_width((const XPixmap*)bitmap);
    height = XPixmap_height((const XPixmap*)bitmap);
    if (width <= 0 || height <= 0) {
        XWidget_setMask(self, NULL);
        return;
    }
    XRegion_init(&region);
    XImage_init(&image);
    {
        XPixmap_toImage((const XPixmap*)bitmap, &image);
        hasImage = !XImage_isNull(&image);
    }
    if (hasImage) {
        for (y = 0; y < height; ++y) {
            const uint8_t* line = XImage_constScanLine(&image, y);
            int x;
            if (!line) continue;
            for (x = 0; x < width; ++x) {
                bool on = false;
                if (XImage_format(&image) == XImageFormat_MonoLSB) {
                    on = (line[x >> 3] & (1u << (x & 7))) != 0;
                } else if (XImage_format(&image) == XImageFormat_Mono) {
                    on = (line[x >> 3] & (0x80u >> (x & 7))) != 0;
                } else {
                    /* 非单色格式：按像素非零判为置位（与 Qt 的
                     * QRegion(bitmap) 只接受单色位图的差异在此收口）。 */
                    uint32_t px = XImage_pixel(&image, x, y);
                    on = (px & 0x00FFFFFFu) != 0;
                }
                if (!on) continue;
                {
                    XRect r;
                    XRect_init(&r, x, y, 1, 1);
                    XRegion_addRect(&region, &r);
                }
            }
        }
    }
    XClassDeinit(&image);
    XWidget_setMask(self, &region);
    XRegion_deinit(&region);
}

/* ==================== Z 序（对标 QWidget::raise/lower/stackUnder） ==================== */

/** @brief 返回 children 列表中 target 控件（XWidget）的索引；找不到或非控件返回 -1。 */
static int64_t XWidget_widgetVectorIndex(const XVector* children,
                                         const XWidget* target)
{
    size_t n;
    size_t i;
    if (!children || !target) return -1;
    n = XVector_size_base((const XContainer*)children);
    for (i = 0; i < n; ++i) {
        XObject* child = *(XObject**)XVector_at_base(children, (int64_t)i);
        if (child && child->m_is_widget && (XWidget*)child == target)
            return (int64_t)i;
    }
    return -1;
}

/** @brief 返回 children 列表中第一个 XWidget 子控件的索引；无则返回 -1。 */
static int64_t XWidget_firstWidgetVectorIndex(const XVector* children)
{
    size_t n;
    size_t i;
    if (!children) return -1;
    n = XVector_size_base((const XContainer*)children);
    for (i = 0; i < n; ++i) {
        XObject* child = *(XObject**)XVector_at_base(children, (int64_t)i);
        if (child && child->m_is_widget) return (int64_t)i;
    }
    return -1;
}

/** @brief 返回 children 列表中最后一个 XWidget 子控件的索引；无则返回 -1。 */
static int64_t XWidget_lastWidgetVectorIndex(const XVector* children)
{
    size_t n;
    size_t i;
    if (!children) return -1;
    n = XVector_size_base((const XContainer*)children);
    for (i = n; i > 0; --i) {
        XObject* child = *(XObject**)XVector_at_base(children, (int64_t)(i - 1));
        if (child && child->m_is_widget) return (int64_t)(i - 1);
    }
    return -1;
}

/** @brief 顶层控件 Z 序变更：请求原生窗口提升/降低并发送事件。 */
static void XWidget_emitZOrderChange(XWidget* self)
{
    XEvent event;
    if (!self) return;
    XEvent_init(&event, XEVENT_TYPE_Z_ORDER_CHANGE);
    /* 经 sendEvent 派发（先跑事件过滤器）：Qt 的 raise/lower/stackUnder
     * 同样走 QCoreApplication::sendEvent(QEvent::ZOrderChange)，
     * QFocusFrame::eventFilter 靠它把自己重新压在目标之下（非 above 路径
     * `stackUnder(d->widget)`，qfocusframe.cpp:275-279）。 */
    XWidget_sendEvent(self, &event);
}

void XWidget_raise(XWidget* self)
{
    const XVector* children;
    XWidget* parent;
    int64_t from;
    int64_t last;
    if (!self) return;
    if (self->m_isWindow) {
#if XWINDOW_ON
        if (self->m_windowHandle)
            XWindow_raise((XWindow*)self->m_windowHandle);
#endif /* XWINDOW_ON */
        XWidget_emitZOrderChange(self);
        return;
    }
    parent = XWidget_parentWidget(self);
    if (!parent) return;
    children = XObject_children((XObject*)parent);
    from = XWidget_widgetVectorIndex(children, self);
    last = XWidget_lastWidgetVectorIndex(children);
    if (from < 0 || last < 0 || from == last) return;
    XVector_move((XVector*)children, from, last);
    XWidget_updateRect(parent, &self->m_windowRect);
    XWidget_emitZOrderChange(self);
}

void XWidget_lower(XWidget* self)
{
    const XVector* children;
    XWidget* parent;
    int64_t from;
    int64_t first;
    if (!self) return;
    if (self->m_isWindow) {
#if XWINDOW_ON
        if (self->m_windowHandle)
            XWindow_lower((XWindow*)self->m_windowHandle);
#endif /* XWINDOW_ON */
        XWidget_emitZOrderChange(self);
        return;
    }
    parent = XWidget_parentWidget(self);
    if (!parent) return;
    children = XObject_children((XObject*)parent);
    from = XWidget_widgetVectorIndex(children, self);
    first = XWidget_firstWidgetVectorIndex(children);
    if (from < 0 || first < 0 || from == first) return;
    XVector_move((XVector*)children, from, first);
    XWidget_updateRect(parent, &self->m_windowRect);
    XWidget_emitZOrderChange(self);
}

void XWidget_stackUnder(XWidget* self, XWidget* other)
{
    const XVector* children;
    XWidget* parent;
    int64_t from;
    int64_t to;
    if (!self || !other || self == other) return;
    if (self->m_isWindow || other->m_isWindow) return;
    parent = XWidget_parentWidget(self);
    if (!parent || XWidget_parentWidget(other) != parent) return;
    children = XObject_children((XObject*)parent);
    from = XWidget_widgetVectorIndex(children, self);
    to = XWidget_widgetVectorIndex(children, other);
    if (from < 0 || to < 0) return;
    /* 对齐 QWidget::stackUnder：目标在其上方时，把 self 插到目标之前。 */
    if (from < to)
        --to;
    if (from == to) return;
    XVector_move((XVector*)children, from, to);
    XWidget_updateRect(parent, &self->m_windowRect);
    XWidget_emitZOrderChange(self);
}

XRect XWidget_childrenRect(const XWidget* self)
{
    const XVector* children;
    XRect out;
    size_t n;
    size_t i;
    bool first = true;
    XRect_init(&out, 0, 0, 0, 0);
    if (!self) return out;
    children = XObject_children((XObject*)self);
    n = children ? XVector_size_base((const XContainer*)children) : 0;
    for (i = 0; i < n; ++i) {
        XObject* child = *(XObject**)XVector_at_base(children, (int64_t)i);
        XWidget* widget;
        if (!child || !child->m_is_widget) continue;
        widget = (XWidget*)child;
        /* 对标 Qt 6.8（qwidget.cpp:3721 isHidden）：childrenRect 只统计
         * **未显式隐藏**的子控件——父隐藏但自身未显式隐藏的子控件在 Qt
         * 仍计入。本实现此前用"生效可见性"（含父链）→ 父隐藏时整批子控件
         * 被排除，与 Qt 相反。 */
        if (widget->m_isWindow ||
            XWidget_testAttribute(widget, XWidgetAttribute_WState_Hidden))
            continue;
        if (first) {
            out = widget->m_windowRect;
            first = false;
        } else {
            out = XRect_united(&out, &widget->m_windowRect);
        }
    }
    return out;
}

XRegion XWidget_childrenRegion(const XWidget* self)
{
    const XVector* children;
    XRegion out;
    size_t n;
    size_t i;
    XRegion_init(&out);
    if (!self) return out;
    children = XObject_children((XObject*)self);
    n = children ? XVector_size_base((const XContainer*)children) : 0;
    for (i = 0; i < n; ++i) {
        XObject* child = *(XObject**)XVector_at_base(children, (int64_t)i);
        XWidget* widget;
        if (!child || !child->m_is_widget) continue;
        widget = (XWidget*)child;
        /* 同 childrenRect：按显式隐藏位过滤（对标 Qt isHidden 口径）。 */
        if (widget->m_isWindow ||
            XWidget_testAttribute(widget, XWidgetAttribute_WState_Hidden))
            continue;
        XRegion_addRect(&out, &widget->m_windowRect);
    }
    return out;
}

const XRegion* XWidget_childrenRegion_const(const XWidget* self)
{
    XWidget* widget = (XWidget*)self;
    const XVector* children;
    size_t n;
    size_t i;
    if (!self) return NULL;
    /* 只读借用版：结果写入控件内部缓存后返回其 const 指针（零拷贝给
     * 调用方，避免调用方每次 malloc + free）。缓存由控件拥有，调用方
     * 不得释放/修改；下一次调用本接口即被覆写。 */
    XRegion_clear(&widget->m_childrenRegionCache);
    children = XObject_children((XObject*)widget);
    n = children ? XVector_size_base((const XContainer*)children) : 0;
    for (i = 0; i < n; ++i) {
        XObject* child = *(XObject**)XVector_at_base(children, (int64_t)i);
        XWidget* w;
        if (!child || !child->m_is_widget) continue;
        w = (XWidget*)child;
        /* 同 childrenRect：按显式隐藏位过滤（对标 Qt isHidden 口径）。 */
        if (w->m_isWindow ||
            XWidget_testAttribute(w, XWidgetAttribute_WState_Hidden))
            continue;
        XRegion_addRect(&widget->m_childrenRegionCache, &w->m_windowRect);
    }
    return &widget->m_childrenRegionCache;
}

bool XWidget_isAncestorOf(const XWidget* self, const XWidget* child)
{
    return XWidget_isAncestor(self, child);
}

XWidget* XWidget_window(const XWidget* self)
{
    return XWidget_topLevel(self);
}

XWidget* XWidget_nativeParentWidget(const XWidget* self)
{
    XWidget* parent;
    if (!self) return NULL;
    /* 同 parentWidget 防护：非控件父视同无父，不做控件级上溯。 */
    parent = XWidget_parentWidget(self);
    while (parent && !parent->m_windowHandle)
        parent = XWidget_parentWidget(parent);
    return parent;
}

XWidget* XWidget_topLevelWidget(const XWidget* self)
{
    return XWidget_topLevel(self);
}

XScreen* XWidget_screen(const XWidget* self)
{
#if XSCREEN_ON
    XWidget* top;
    if (!self) return NULL;
    /* ① 控件级显式归属（QWidgetPrivate::associatedScreen）。 */
    if (self->m_associatedScreen) return self->m_associatedScreen;
    /* ② 顶层控件的显式归属；③ 顶层桥接窗口的屏幕（含平台上报）。 */
    top = self->m_isWindow ? (XWidget*)self : XWidget_topLevel(self);
    if (top) {
        if (top->m_associatedScreen) return top->m_associatedScreen;
#if XWINDOW_ON
        if (top->m_windowHandle) {
            XScreen* byWindow = XWindow_screen((const XWindow*)top->m_windowHandle);
            if (byWindow) return byWindow;
        }
#endif /* XWINDOW_ON */
    }
    /* ④ 主屏幕回落（Qt 6.8 `QWidget::screen()` 末段同样回落
     * QGuiApplication::primaryScreen()）。 */
    return XScreen_primaryScreen();
#else
    (void)self;
    return NULL;
#endif /* XSCREEN_ON */
}

void XWidget_setScreen(XWidget* self, XScreen* screen)
{
    if (!self) return;
    self->m_associatedScreen = screen;
#if XSCREEN_ON && XWINDOW_ON
    /* 顶层控件：屏幕归属同步到桥接窗口（窗口系统侧按屏幕做 DPI/几何换算，
     * 两侧不一致会出现「控件问到的屏幕与窗口实际所在屏幕不同」）。 */
    if (self->m_isWindow && self->m_windowHandle)
        XWindow_setScreen((XWindow*)self->m_windowHandle, screen);
#endif
}

XWindow* XWidget_nativeWindow(const XWidget* self)
{
    XWidget* top = XWidget_topLevel(self);
    return top ? (XWindow*)top->m_windowHandle : NULL;
}

XWindowId XWidget_winId(const XWidget* self)
{
    XWindow* window = XWidget_nativeWindow(self);
    if (!window) return 0;
    /* 对标 Qt QWidget::winId()：返回原生窗口 id（必要时建窗）。
     * XWindow_winId 在窗口未创建时惰性建柄，与 Qt 的强制建窗语义一致。 */
    return XWindow_winId(window);
}

XWindowId XWidget_effectiveWinId(const XWidget* self)
{
    XWindow* window = XWidget_nativeWindow(self);
    if (!window) return 0;
    /* 只读变体：窗口未创建时返回 0，不产生建窗副作用。 */
    return XWindow_winIdIfCreated(window);
}

void XWidget_createWinId(XWidget* self)
{
    XWidget* top;
    XWindow* window;
    if (!self) return;
    /* 对标 Qt QWidget::createWinId（qwidget.cpp:2461 → QWidgetPrivate::
       createWinId，:2390-2460）：确保控件被窗口系统认识（拿到窗口系统
       标识）。Qt 侧对 alien 子控件会把它变成 native 子窗口；X 架构
       **一棵树只有一个原生窗口**（子控件画在顶层的后备存储里，平台层
       没有「子控件自有原生窗口」这层抽象）⇒ 子控件只能确保其**所在
       顶层**的原生窗口存在（其自有标识仍为 0，见 XWidget_internalWinId）。 */
    top = self->m_isWindow ? self : XWidget_topLevel(self);
    if (!top) return;
    if (!top->m_windowHandle) {
        /* 顶层：建桥接窗口（与显示/绘制路径同一入口，不另起一套建窗逻辑）。 */
        (void)XWidget_createWindow(top);
    }
    window = (XWindow*)top->m_windowHandle;
    if (!window) return;
    /* 建原生句柄：平台后端创建真实窗口（posix = X11 Window id、
       win32 = HWND）；无平台后端时框架回落自增虚拟 WId（XWindow 层既有
       降级口径，见 XWindow.c:973）。 */
    (void)XWindow_winId(window);
}

XWindowId XWidget_internalWinId(const XWidget* self)
{
    XWindow* window;
    if (!self) return 0;
    /* 对标 Qt QWidget::internalWinId（qwidget.h:220 行内实现
       `return data->winid;`）：返回控件**自有**的窗口系统标识，未创建
       时为 0。X 架构下只有顶层控件拥有自有原生窗口 ⇒ 子控件恒返回 0
       （与 Qt 的 alien 子控件 data->winid==0 同构；平台层无「子控件
       自有原生窗口」抽象，属平台层缺口，见缺口台账）。 */
    if (!self->m_isWindow) return 0;
    window = (XWindow*)self->m_windowHandle;
    if (!window) return 0;
    /* 只读：窗口未建柄时返回 0，不产生建窗副作用（对标 Qt 语义）。 */
    return XWindow_winIdIfCreated(window);
}

XWindow* XWidget_windowHandle(const XWidget* self)
{
    return XWidget_nativeWindow(self);
}

/* ==================== 坐标映射 ==================== */

/**
 * @brief      取顶层控件的窗口内容有效旋转角（纯读；无窗口句柄或未建窗
 *             时按 0 处理，映射逐位不变）。
 */
static int xwidget_windowRotation(const XWidget* top)
{
    const XWidget* t = top;
    if (!t || !t->m_windowHandle) return 0;
    return XWindow_contentRotationDegrees((XWindow*)t->m_windowHandle);
}

XPoint XWidget_mapToGlobal(const XWidget* self, const XPoint* local)
{
    XPoint out;
    XWidget* top;
    XPoint_init(&out, 0, 0);
    if (!self || !local) return out;
    {
        XPoint offset = XWidget_accumulateOffset(self);
        out.x = local->x + offset.x;
        out.y = local->y + offset.y;
    }
    top = XWidget_topLevel(self);
    if (top) {
        /* 内容旋转（2026-10-18）：窗口局部 → 设备窗口局部（正变换 R）
           → 加窗口原点。全局坐标口径 = 设备全局（物理）坐标；原点不随
           旋转变，只在偏移链插一步。rot==0 时 R 恒等，逐位不变。 */
        int rot = xwidget_windowRotation(top);
        if (rot != 0) {
            int W = top->m_windowRect.width;
            int H = top->m_windowRect.height;
            XWindow_rotationMapPoint(rot, W, H, out.x, out.y,
                                     &out.x, &out.y);
        }
        if (top->m_windowHandle)
            out = XWindow_mapToGlobal((XWindow*)top->m_windowHandle, &out);
        else {
            out.x += top->m_windowRect.x;
            out.y += top->m_windowRect.y;
        }
    }
    return out;
}

XPoint XWidget_mapFromGlobal(const XWidget* self, const XPoint* global)
{
    XPoint out;
    XWidget* top;
    XPoint_init(&out, 0, 0);
    if (!self || !global) return out;
    out = *global;
    top = XWidget_topLevel(self);
    if (top) {
        int rot;
        if (top->m_windowHandle)
            out = XWindow_mapFromGlobal((XWindow*)top->m_windowHandle, &out);
        else {
            out.x -= top->m_windowRect.x;
            out.y -= top->m_windowRect.y;
        }
        /* 减原点之后是**设备窗口局部**，再施加 R⁻¹ 回逻辑局部。 */
        rot = xwidget_windowRotation(top);
        if (rot != 0) {
            int W = top->m_windowRect.width;
            int H = top->m_windowRect.height;
            XWindow_rotationUnmapPoint(rot, W, H, out.x, out.y,
                                       &out.x, &out.y);
        }
    }
    {
        XPoint offset = XWidget_accumulateOffset(self);
        out.x -= offset.x;
        out.y -= offset.y;
    }
    return out;
}

/**
 * @brief      跨顶层窗口换算坐标（2026-10-18 新增，保护接口）。
 * @details    跨顶层改道处**不得**用 mapToGlobal→mapFromGlobal 复合往返：
 *             两个窗口的旋转角不同时，往返会把起点窗的旋转信息抵消两次
 *             （mapToGlobal 做 R_from，mapFromGlobal 又对 to 窗做 R⁻¹_to，
 *             中间还隔了原点加减），旋转信息彻底失真。本函数一步到位：
 *               R_fromTop(L) → -origin_from → +origin_to → R⁻¹_toTop
 *             ——全程在设备全局坐标域走，两个角的差恰好被正确处理一次。
 * @param      fromTop        源顶层控件；可为 NULL（退化为纯偏移换算）。
 * @param      toTop          目标顶层控件；可为 NULL。
 * @param      fromLocalLogical 源控件本地**逻辑**坐标。
 * @return     目标控件本地逻辑坐标；入参非法返回 (0,0)。
 */
XPoint XWidget_mapAcrossTopLevel(XWidget* fromTop, XWidget* toTop,
                                 const XPoint* fromLocalLogical)
{
    XPoint out;
    XPoint_init(&out, 0, 0);
    if (!fromLocalLogical) return out;
    out = *fromLocalLogical;
    if (fromTop) {
        int rot;
        XPoint acc = XWidget_accumulateOffset(fromTop);
        out.x += acc.x;
        out.y += acc.y;
        rot = xwidget_windowRotation(fromTop);
        if (rot != 0) {
            int W = fromTop->m_windowRect.width;
            int H = fromTop->m_windowRect.height;
            XWindow_rotationMapPoint(rot, W, H, out.x, out.y, &out.x, &out.y);
        }
        out.x -= fromTop->m_windowRect.x;
        out.y -= fromTop->m_windowRect.y;
    }
    if (toTop) {
        int rot;
        out.x += toTop->m_windowRect.x;
        out.y += toTop->m_windowRect.y;
        rot = xwidget_windowRotation(toTop);
        if (rot != 0) {
            int W = toTop->m_windowRect.width;
            int H = toTop->m_windowRect.height;
            XWindow_rotationUnmapPoint(rot, W, H, out.x, out.y, &out.x, &out.y);
        }
        {
            XPoint acc = XWidget_accumulateOffset(toTop);
            out.x -= acc.x;
            out.y -= acc.y;
        }
    }
    return out;
}

/* ==================== 内容旋转转发（2026-10-18 新增） ==================== */

/**
 * @brief 整帧脏闩（单次消费）：flushBackingStore 下一次取帧区域时按**整窗**
 *        矩形（含 CSD 标题栏条带）而非 m_contentsRect。
 * @details 换角（尤其 0↔180，几何不变、footprint 不变、无 Expose）后旧角
 *          像素仍留在后备图上，必须强制整帧重画。桌面 FULL 分支会丢弃传入
 *          region 重置为 m_contentsRect（该矩形已被 m_contentsMargins 扣掉
 *          标题栏条带），只靠 XWidget_updateRect 入脏无法覆盖条带；DIRECT/
 *          PARTIAL 分支则需在 XRegion_copy 之上叠加本闩。
 */
static XWidget* g_xwidgetForceFullFrameFor = NULL;

bool XWidget_setContentRotation(XWidget* self, int deg)
{
    XWidget* top;
    XWindow* handle;
    bool accepted;
    if (!self) return false;
    top = XWidget_topLevel(self);
    if (!top || !(handle = (XWindow*)top->m_windowHandle)) return false;
    accepted = XWindow_setContentRotation(handle, deg);
    if (!accepted) return false;
    /* 置闩 + 入脏（含标题栏条带的整窗矩形），下一帧 PAINT 自然消费。
       归零（deg=0）同样置闩：回 0° 后的旧角残留与换角对称存在。
       ⚠ 脏区与闩矩形必须用**窗口局部坐标** (0,0,w,h)：flush 的 whole 域
       是局部的（m_contentsRect 亦为局部），而 m_windowRect 携带窗口全局
       位置（实测 x=40,y=40）——误用它会让 PAINT 区域整体右下偏移 40px，
       左/上 40 条带（CSD 标题栏）永远画不到（目验 ⑤⑥ 的顶部残留根因）。
       【目验修 2026-10-18】闩必须**按窗口归属**：全局单闩会被换角窗口
       之外的任何一次 flush（同屏另一顶层窗口，例如刚关掉的方向下拉
       弹层）顺手消费掉，真正的主窗整帧帧永远等不到闩 → 标题栏/边距
       条带留旧角内容且持久不重绘（目验 ⑥：0°→180°→0° 后顶部 26 行
       与左侧条带残留，+2.5s/+6.0s 采样一致）。只在闩归属窗口自己的
       flush 里消费，其余窗口的 flush 不动闩。
       【同角重复调用也置闩 2026-10-18 目验补】换角+改几何的序列里，
       几何引发的局部重绘可能以**布局过渡态**的子控件位置落笔（实测
       0→90：chrome 被以中间布局位置画进缓冲 y≈90 处并持久留屏，后续
       小区域重绘不再覆盖该区域）。调用方在 setGeometry 之后再次调用
       本函数（同角），即可拿到布局稳定后的整帧，抹平过渡态残迹。 */
    g_xwidgetForceFullFrameFor = top;
    {
        XRect fullLocal;
        XRect_init(&fullLocal, 0, 0, top->m_windowRect.width,
                   top->m_windowRect.height);
        XWidget_updateRect(top, &fullLocal);
    }
    return true;
}

int XWidget_contentRotationDegrees(const XWidget* self)
{
    XWidget* top;
    if (!self) return 0;
    top = XWidget_topLevel(self);
    if (!top || !top->m_windowHandle) return 0;
    return XWindow_contentRotationDegrees((XWindow*)top->m_windowHandle);
}

XPoint XWidget_mapToParent(const XWidget* self, const XPoint* local)
{
    XPoint out;
    XPoint_init(&out, 0, 0);
    if (!self || !local) return out;
    /* 无父控件时 Qt 定义为 mapToGlobal。 */
    if (!XObject_parent((XObject*)self))
        return XWidget_mapToGlobal(self, local);
    /* QWidget 使用 geometry/crect 的 topLeft()；本项目对应的父坐标
     * 原点是 m_windowRect，而 m_contentsRect 只表示客户区内边距。 */
    out.x = local->x + self->m_windowRect.x;
    out.y = local->y + self->m_windowRect.y;
    return out;
}

XPoint XWidget_mapFromParent(const XWidget* self, const XPoint* parent)
{
    XPoint out;
    XPoint_init(&out, 0, 0);
    if (!self || !parent) return out;
    /* 无父控件时 Qt 定义为 mapFromGlobal。 */
    if (!XObject_parent((XObject*)self))
        return XWidget_mapFromGlobal(self, parent);
    out.x = parent->x - self->m_windowRect.x;
    out.y = parent->y - self->m_windowRect.y;
    return out;
}

XPoint XWidget_mapTo(const XWidget* self, const XWidget* target, const XPoint* local)
{
    XPoint global;
    if (!self || !local) { XPoint_init(&global, 0, 0); return global; }
    global = XWidget_mapToGlobal(self, local);
    if (target)
        return XWidget_mapFromGlobal(target, &global);
    return global;
}

XPoint XWidget_mapFrom(const XWidget* self, const XWidget* source, const XPoint* local)
{
    XPoint global;
    if (!self || !source || !local) {
        XPoint_init(&global, 0, 0);
        return global;
    }
    global = XWidget_mapToGlobal(source, local);
    return XWidget_mapFromGlobal(self, &global);
}

/* ==================== 可见性与窗口状态（对标 QWidget） ==================== */

bool XWidget_isVisible(const XWidget* self)
{
    return XWidget_effectiveVisible(self);
}

bool XWidget_isHidden(const XWidget* self)
{
    /* 对标 Qt 6.8（qwidget.h：isHidden()==testAttribute(WA_WState_Hidden)）：
     * “隐藏”指显式隐藏位，与“从未显式 show”解耦——新建子控件（父未
     * 显示）不算隐藏，随父链首次 show 自动显示。构造期置位规则见
     * XWidget_init（顶层=Hidden、有父=不 Hidden），hide()/show() 经
     * XWidget_setExplicitVisibleRecursive 翻转同一属性位。 */
    return self ? XWidget_testAttribute(self, XWidgetAttribute_WState_Hidden)
                : false;
}

bool XWidget_isVisibleTo(const XWidget* self, const XWidget* ancestor)
{
    const XWidget* w;
    if (!self) return false;
    if (!ancestor)
        return XWidget_isVisible(self);
    /* Qt 6.8 的实现不会验证 ancestor 是否确为祖先，也不会检查
     * ancestor 自身的显式隐藏状态：循环只检查 self 到 ancestor
     * 之前的父链，遇到窗口或父链末端即返回当前节点的 isHidden 结果。
     * isHidden 读显式隐藏位（WA_WState_Hidden），见 XWidget_isHidden。 */
    w = self;
    /* 【二轮对齐 2026-11-06】经 XWidget_parentWidget 取父（与
     * XWidget_topLevel 同口径）：绕过控件 API 挂非控件父时，裸
     * XObject_parent 上溯会按 XWidget* 解引用非控件结构体（越界读
     * m_isWindow/WState_Hidden）。Qt 父链遍历一律经 parentWidget()
     * （qwidget.cpp:8692-8703 isVisibleTo 同口径）。 */
    while (w &&
           !XWidget_testAttribute(w, XWidgetAttribute_WState_Hidden) &&
           !w->m_isWindow) {
        XWidget* pw = XWidget_parentWidget(w);
        if (!pw || pw == ancestor)
            break;
        w = pw;
    }
    return w && !XWidget_testAttribute(w, XWidgetAttribute_WState_Hidden);
}

/** @brief 显隐逻辑实现核（SetVisible 虚槽默认实现调用；不做虚表分派）。 */
static void XWidget_setVisibleImpl(XWidget* self, bool visible)
{
    bool wasVisible;
    bool wasHidden;
    if (!self) return;
    if (self->m_inShow) return;
    /* 【同值早退实验 2026-11-24 A/B】复刻 Qt qwidget.cpp:8300-8301——
     * 显式状态未变即返回（WState_Hidden=true=显式隐藏，:1156 写入口
     * ⇒ 已隐藏再求隐、已显示再求显 ⇒ 可观察无操作）。首轮 A/B 曾把
     * 极性写成 ==，吞掉「隐藏后重新 show」——滚动条显隐全红，已订正。 */
    if (XWidget_testAttribute(self, XWidgetAttribute_ExplicitShowHide) &&
        XWidget_testAttribute(self, XWidgetAttribute_WState_Hidden) != visible)
        return;
    /* 【显式显隐位 2026-11-05】置 WA_WState_ExplicitShowHide 等价位：
     * 记录"setVisible 已被显式调用过"。 */
    XWidget_attrSet(&self->m_attributes, XWidgetAttribute_ExplicitShowHide,
                    true);
    wasVisible = self->m_visible != 0;
    /* 【批4 fix-verify#14 2026-11-06】首显路径接入 polish（对标 Qt
     * 6.8 QWidgetPrivate::show_helper，qwidget.cpp:7943
     * `q->ensurePolished()` 在 createRecursively 之后、布局激活之前）：
     * XFrame.c:462 的 POLISH 消费分支（重算边框宽度）此前生产不可达
     * ——XWidget_ensurePolished 全仓零生产调用点（仅定义 + 自递归）。
     * 幂等（m_polished 位），已 polish 控件零开销。 */
    if (visible && !wasVisible)
        XWidget_ensurePolished(self);
    /* 对标 Qt setVisible 的 WA_WState_Hidden 快照（qwidget.cpp:8343）：
       show 分支用它判定「此前显式隐藏」→ 需通知父布局重排。 */
    wasHidden = XWidget_testAttribute(self, XWidgetAttribute_WState_Hidden);
    if (self->m_isWindow) {
        /* 顶层控件：惰性创建桥接窗口后再映射/取消映射。 */
        if (visible && !self->m_windowHandle) {
            /* 对标 Qt 首显定位：未 move 过的顶层窗口不落默认 (0,0)，
             * 否则原生框架（标题栏）顶出屏幕外（见辅助函数注释）。 */
            xwidget_adjustPositionOnFirstShow(self);
            XWidget_createWindow(self);
        }
        /* QWidget 首次映射前必须有一帧完整的初始内容。此前子控件构造时
         * 留下的局部 update 不能代替首帧：双缓冲 DIRECT 模式会正确保留
         * 它们，却只提交那些局部矩形，导致新 X11 窗口的其余像素未定义。
         * 此处仅在从隐藏转为可见时合并根客户区；随后仍由正常事件循环
         * 异步提交，后续高频 update 保持局部刷新。 */
        if (visible && !wasVisible)
            xwidget_invalidateOwnArea(self);
        if (self->m_windowHandle && !self->m_inShow) {
            self->m_inShow = 1;
            XWindow_setVisible((XWindow*)self->m_windowHandle, visible);
            self->m_inShow = 0;
        }
    }
    XWidget_setExplicitVisibleRecursive(self, visible, self->m_isWindow);
#if XAPPLICATION_ON && XGUIAPPLICATION_ON && XWINDOW_ON
    /* [2026-12-10 顶层隐藏即查最后窗口·✕ 关闭进程滞留根修] 对标 Qt
       QWidgetPrivate::close_helper 的「WA_QuitOnClose 门控 +
       emitLastWindowClosed」时机——顶层可见→隐藏（CSD 标题栏 ✕ 的
       XWidget_close **只是隐藏**，从不销毁窗口）且该窗口带 QuitOnClose
       属性（窗口缺省置位，见 init；清位的窗口关闭不牵动退出），就检查
       「是否还有可见顶层」。本框架此前的检查只在
       XGuiApplication_removeWindow（销毁/注销路径）⇒ close 隐藏路径
       永不到达 ⇒ 事件循环空跑、进程滞留（ValveCycleGui 点 ✕ 后主窗
       隐藏、main 线程停在 XEventLoop_exec 实测）。transient parent 非空
       的瞬态窗（弹层/对话框）不算「主窗关闭」，跳过（Qt 同口径）。 */
    if (self->m_isWindow && !visible && wasVisible && self->m_windowHandle &&
        !XWindow_transientParent((XWindow*)self->m_windowHandle) &&
        XWidget_testAttribute(self, XWidgetAttribute_QuitOnClose))
        XGuiApplication_notifyLastWindowClosedIfLast();
#endif /* XAPPLICATION_ON && XGUIAPPLICATION_ON && XWINDOW_ON */
    /* 【WindowModal 在册表 2026-11-24】窗形态生效可见性翻转时维护
     * （对标 Qt modalWindowList）；同值早退不经过此处——模态在可见
     * 期间改档走 XWidget_setWindowModality 的独立维护路径。 */
    if (self->m_isWindow) {
        if (XWidget_isVisible(self) &&
            XWidget_windowModality(self) == XWindowModality_WindowModal)
            xwidget_windowModalRegister(self);
        else
            xwidget_windowModalUnregister(self);
    }
    if (!self->m_isWindow && wasVisible != visible) {
        /* 子控件显隐同样驱动顶层脏区合成（对标 Qt show/hide 后的重绘
         * 语义）：parent+flags=0 的子控件形态对话框 show/hide 不标脏时，
         * 脏区合成器只重画已有脏矩形——show 后内容永不出现（"弹不出"）、
         * hide 后残影永不消失。 */
        if (visible) {
            /* show：补画自身整块（对标 Qt 6.8 QWidgetPrivate::show_sys，
             * qwidget.cpp:8123-8145：`postEvent(QUpdateLaterEvent(q->rect()))`
             * + `invalidateBackingStore(q->rect())`）。此刻 self 的生效
             * 可见已翻转，可见性闸自然放行。 */
            XWidget_update(self);
        } else {
            /* ★ hide：作废**父级**上该控件占据的区域（对标 Qt 6.8
             * QWidgetPrivate::hide_sys，qwidget.cpp:8265-8274：非顶层控件
             * 隐藏时作废其在窗口坐标下的原矩形）。
             * 不能再用隐藏控件自身的 update()——此刻它生效不可见，可见性
             * 闸（Qt 同款语义）整条丢弃 ⇒ 残影永不消失。
             * 失效口径与几何变更路径同款（本文件 setGeometry 的
             * `XWidget_updateRect(parent, &self->m_windowRect)`）：
             * m_windowRect 是控件在**父控件坐标**下的矩形。 */
            XWidget* parent = XWidget_parentWidget(self);
            /* [2026-12-09 hide 失效绕遮挡·屏幕键盘收起残留根修] 这一笔
               是「共享表面像素已陈旧」的权威失效（对标 Qt hide_sys 的
               invalidateBackingStore，qwidget.cpp:8274），**必须全额入队**
               ——遮挡扣减的「被遮挡处像素仍归遮挡者、依然有效」假设在此
               不成立：覆盖该矩形的不透明兄弟件（如日志面板）的像素早被
               键盘画没了，共享表面上是键盘旧像素；若仍按常规入队把
               「其它不透明子件覆盖区」扣掉，整笔失效被扣成空 ⇒ 一次
               flush 都不派发 ⇒ 键盘旧像素永久残留（FLUSH4 探针实证：
               hide 后相交 flush = 0）。挂起遮挡（滚动残影修复引入的
               引用计数开关）让本笔擦除失效畅通，只包这一笔。 */
            if (parent && XWidget_isVisible(parent)) {
                XWidget_suspendDirtyOcclusion();
                XWidget_updateRect(parent, &self->m_windowRect);
                XWidget_resumeDirtyOcclusion();
            }
        }
    }
#if XWINDOW_ON && XAPPLICATION_ON
    /* [2026-12-09 桥接顶层 hide 失效宿主区域·屏幕键盘收起残留根修]
       未挂自有原生窗的顶层（子控件形态对话框 / Popup 桥接合成进宿主
       表面的弹层）隐藏时不发生原生 unmap ⇒ 没有 OS expose ⇒ 其在宿主
       表面上占据的旧像素无人作废，永久残留（实锤：屏幕键盘 closePopup
       后 PrintWindow 仍见完整键盘帧，拖窗触发全窗重绘才消失）。本分支
       是子控件 hide「作废父级上自身矩形」的顶层镜像：子控件换父级，
       桥接顶层换「几何上承载本窗的宿主顶层」。宿主判据三件：可见、
       非弹层型、原生窗已挂接（自有表面才能呈现本窗内容），且与本窗
       旧矩形相交（全局逻辑域 m_windowRect 口径）。 */
    if (self->m_isWindow && !visible && wasVisible && self->m_windowHandle &&
        !XWindow_isNativeWindowAttached((XWindow*)self->m_windowHandle))
    {
        XVector* tops = XApplication_topLevelWidgets();
        XWidget* host = NULL;
        if (tops) {
            size_t n = XVector_size_base((const XContainer*)tops);
            size_t i;
            for (i = 0; i < n; ++i) {
                XWidget* w = XVector_At_Base(tops, (int64_t)i, XWidget*);
                XRect a;
                XRect b;
                int ix;
                int iy;
                int ix1;
                int iy1;
                if (!w || w == self) continue;
                if (!XWidget_isWindow(w) || !XWidget_isVisible(w)) continue;
                if (XWidget_windowType(w) == XWindowType_Popup) continue;
                if (!w->m_windowHandle) continue;
                if (!XWindow_isNativeWindowAttached((XWindow*)w->m_windowHandle))
                    continue;
                a = self->m_windowRect;
                b = w->m_windowRect;
                ix = a.x > b.x ? a.x : b.x;
                iy = a.y > b.y ? a.y : b.y;
                ix1 = (a.x + a.width) < (b.x + b.width)
                          ? (a.x + a.width) : (b.x + b.width);
                iy1 = (a.y + a.height) < (b.y + b.height)
                          ? (a.y + a.height) : (b.y + b.height);
                if (ix1 > ix && iy1 > iy) {
                    host = w;
                    break;
                }
            }
            XClassDelete((XClass*)tops);
        }
        if (host) {
            XRect local = self->m_windowRect;
            local.x -= host->m_windowRect.x;
            local.y -= host->m_windowRect.y;
            XWidget_updateRect(host, &local);
        }
    }
#endif /* XWINDOW_ON && XAPPLICATION_ON */
#if XWINDOW_ON && XACCESSIBLE_ON
    XPlatformAccessibility_notifyWidget(XAccessibleEvent_StateChanged, self);
#endif
#if XLAYOUT_ON
    /* [LayoutRequest 2026-10-20 对齐 Qt QWidgetPrivate::setVisible]
     * show 分支（qwidget.cpp:8343-8361）：此前显式隐藏的子控件转显示时
     * 先按 updateGeometry_helper(true) 语义失效父布局，再激活自身布局，
     * 最后沿「可见父链」同步激活各级父布局（in_show 保护防重入）——
     * 首次显示即带正确几何，不等队列事件。hide 分支（qwidget.cpp:
     * 8405-8411）：子控件转隐藏时父有布局则 invalidate（其收口已
     * post LayoutRequest 重排），无布局且父可见直接 post LayoutRequest
     * （无布局容器的子控件显隐同样要驱动窗口重绘）。顶层窗口不走此路
     * （Qt 同样只对非顶层做父布局联动）。 */
    if (!self->m_isWindow) {
        XWidget* parent = XWidget_parentWidget(self);
        if (parent) {
            if (visible) {
                /* [对齐 qwidget.cpp:8335-8340] wasHidden → 清 Hidden 位后
                 * 走 updateGeometry_helper(true)：守卫自然放行（Hidden 已
                 * 清），forceUpdate 绕过定尺外门，父通知走 helper 的两分支
                 * （父挂布局 invalidate / 父无布局且可见 post
                 * LayoutRequest——后者为此前缺失的口径）。本分支位于
                 * setExplicitVisibleRecursive 之后，生效可见已翻转，helper
                 * 的同步激活扩展（宿主可见性闸）按 show 后口径工作。 */
                if (wasHidden)
                    xwidget_updateGeometry_helper(self, true);
                if (self->m_layout) {
                    self->m_inShow = 1;
                    XLayout_activate(self->m_layout);
                    self->m_inShow = 0;
                }
                {
                    /* 对标 qwidget.cpp:8354-8361 沿可见父链激活。 */
                    XWidget* w = parent;
                    while (w && XWidget_isVisible(w) && w->m_layout &&
                           !w->m_inShow) {
                        w->m_inShow = 1;
                        XLayout_activate(w->m_layout);
                        w->m_inShow = 0;
                        if (XWidget_isWindow(w)) break;
                        w = XWidget_parentWidget(w);
                    }
                }
            } else {
                if (parent->m_layout)
                    XLayout_invalidate(parent->m_layout);
                else if (XWidget_isVisible(parent))
                    XWidget_postLayoutRequest(parent);
            }
        }
    }
    /* 自身布局激活：Qt show 分支无条件 layout->activate()（8351），
     * 顶层窗口同样适用（窗口布局在映射前先解算，首帧内容正确）。 */
    if (visible && self->m_layout)
        XLayout_activate(self->m_layout);
#endif /* XLAYOUT_ON */
    /* 【批5 fix-verify#8 2026-11-06】挂起 Resize 兑现（对标 Qt
     * QWidgetPrivate::show_helper，qwidget.cpp:7968-7971）：
     * 隐藏期 setContentsMargins 置 WA_PendingResizeEvent 等价位，
     * show 时以 crect.size() 补派 Resize 后清位——此前不可见控件
     * 的内容矩形变化永久丢失 Resize 通知。 */
    if (visible &&
        XWidget_testAttribute(self, XWidgetAttribute_PendingResizeEvent)) {
        XSize size;
        XResizeEvent event;
        XSize_init(&size, self->m_contentsRect.width,
                   self->m_contentsRect.height);
        XResizeEvent_init(&event, XEVENT_TYPE_RESIZE, &size, &size);
        XWidget_sendEvent(self, (XEvent*)&event);
        XClassDeinit(&event);
        XWidget_setAttribute(self, XWidgetAttribute_PendingResizeEvent,
                             false);
    }
}

/** @brief SetVisible 虚槽默认实现（对标 QWidget::setVisible 的基类实现：
 *         走全部既有显隐逻辑）。 */
static void xwidget_setVisible_default(XWidget* self, bool visible)
{
    XWidget_setVisibleImpl(self, visible);
}

/** @brief SetVisible 虚槽分派入口（对标 public virtual
 *         QWidget::setVisible 的调用形态）。
 * @details 经对象虚表分派到 EXWidget_SetVisible 槽位；未绑定虚表或槽位
 *          为空时回落基类默认实现。show()/hide()/setHidden() 均经本
 *          入口分派，子类覆写即可接管全部显隐路径。 */
void XWidget_setVisible_base(XWidget* self, bool visible)
{
    if (!self) return;
    if (((const XClass*)self)->m_vtable) {
        void (*slot)(XWidget*, bool) =
            XClassGetVirtualFunc((XWidget*)self, EXWidget_SetVisible,
                                 void(*)(XWidget*, bool));
        if (slot) { slot(self, visible); return; }
    }
    xwidget_setVisible_default(self, visible);
}

void XWidget_setVisible(XWidget* self, bool visible)
{
    XWidget_setVisible_base(self, visible);
}

void XWidget_show(XWidget* self)
{
#if XWINDOW_ON && XPLATFORMINTEGRATION_ON
    /* 对标 Qt 6.8（qwidget.cpp:7921-7927）：show() 按**平台默认窗口态**
     * 分流（首次显示时套用平台推荐的初始态，如最大化/全屏）。X 侧已有
     * 对位实现 XPlatformIntegration_defaultWindowState（XPlatformIntegration.
     * h:507）但此前零调用点——接入后行为不变、纯结构对齐。
     * 【批4 fix-verify#17 2026-11-06】默认 FullScreen/Maximized 时改
     * 路由 XWidget_showFullScreen/showMaximized（Qt 分流原文即如此）：
     * 此前只 setWindowState 直落 + setVisible_base，丢失
     * showFullScreen 尾步的 activateWindow（8625-8633 实读）与两个
     * show 入口按位保留其余状态位的语义，窗口内部不一致。 */
    if (self && self->m_isWindow && !self->m_visible) {
        XGuiApplication* app = XGuiApplication_instance();
        if (app && app->m_platformIntegration) {
            XWindowState def = XPlatformIntegration_defaultWindowState(
                app->m_platformIntegration, (XWindowFlags)self->m_windowFlags);
            if (def == XWindowState_FullScreen) {
                XWidget_showFullScreen(self);
                return;
            }
            if (def == XWindowState_Maximized) {
                XWidget_showMaximized(self);
                return;
            }
            if (def != XWindowState_NoState)
                XWidget_setWindowState(self, (XWindowStates)def);
        }
    }
#endif /* XWINDOW_ON && XPLATFORMINTEGRATION_ON */
    XWidget_setVisible_base(self, true);
}

void XWidget_hide(XWidget* self)
{
    XWidget_setVisible_base(self, false);
}

void XWidget_setHidden(XWidget* self, bool hidden)
{
    XWidget_setVisible_base(self, !hidden);
}

/* ==================== 控件级 polish 链（对标 QWidget::ensurePolished） ==================== */

void XWidget_ensurePolished(XWidget* self)
{
    const XVector* children;
    size_t i;
    size_t n;
    if (!self) return;
    /* 对标 Qt 6.8（qwidget.cpp:10209-10235）：已 polish 则直接返回
     * （幂等），随后 ① 向本控件发 Polish 事件；② 递归 polish 子控件
     * （自本控件向下）；③ 向父控件发 ChildPolished 事件。 */
    if (self->m_polished) return;
    self->m_polished = 1;
    {
        XEvent event;
        XEvent_init(&event, XEVENT_TYPE_POLISH);
        XWidget_sendEvent(self, &event);
    }
    children = XObject_children((XObject*)self);
    n = children ? XVector_size_base((const XContainer*)children) : 0;
    for (i = 0; i < n; ++i) {
        XObject* child = *(XObject**)XVector_at_base(children, (int64_t)i);
        if (!child || !child->m_is_widget) continue;
        XWidget_ensurePolished((XWidget*)child);
    }
    {
        XWidget* parent = XWidget_parentWidget(self);
        if (parent) {
            XChildEvent childEvent;
            XEvent_init((XEvent*)&childEvent, XEVENT_TYPE_CHILD_POLISHED);
            childEvent.child = (XObject*)self;
            XWidget_sendEvent(parent, (XEvent*)&childEvent);
        }
    }
}

void XWidget_showNormal(XWidget* self)
{
    if (!self) return;
    /* 对标 Qt 6.8（qwidget.cpp:3086-3088）：showNormal 用**位运算**保留其余
     * 状态位（此前本实现覆盖式写 NoState，丢掉 WindowActive 等位）。 */
    XWidget_setWindowState(
        self, (XWindowStates)(self->m_windowState &
                               ~(XWindowStates)(XWindowState_Minimized |
                                                XWindowState_Maximized |
                                                XWindowState_FullScreen)));
    XWidget_setVisible(self, true);
}

void XWidget_showMinimized(XWidget* self)
{
    bool isMin;
    if (!self) return;
    /* 对标 Qt 6.8（qwidget.cpp:2869-2880）：已最小化且可见 → 早退
     * （不重复跑整条流程）；否则按位运算保留其余状态位。 */
    isMin = XWidget_isMinimized(self);
    if (isMin && XWidget_isVisible(self)) return;
    if (!isMin) {
        XWidget_setWindowState(
            self, (XWindowStates)((self->m_windowState &
                                    ~(XWindowStates)XWindowState_Active) |
                                   (XWindowStates)XWindowState_Minimized));
    }
    XWidget_setVisible(self, true);
}

void XWidget_showMaximized(XWidget* self)
{
    if (!self) return;
    /* 对标 Qt 6.8（qwidget.cpp:3080-3084）：按位运算保留其余状态位。 */
    XWidget_setWindowState(
        self, (XWindowStates)((self->m_windowState &
                                ~(XWindowStates)(XWindowState_Minimized |
                                                 XWindowState_FullScreen)) |
                               (XWindowStates)XWindowState_Maximized));
    XWidget_setVisible(self, true);
}

void XWidget_showFullScreen(XWidget* self)
{
    if (!self) return;
    /* 对标 Qt 6.8（qwidget.cpp:3086-3088 + 3052）：按位运算保留其余状态位；
     * 末尾补 activateWindow（Qt 语义：全屏后请求激活）。 */
    XWidget_setWindowState(
        self, (XWindowStates)((self->m_windowState &
                                ~(XWindowStates)(XWindowState_Minimized |
                                                 XWindowState_Maximized)) |
                               (XWindowStates)XWindowState_FullScreen));
    XWidget_setVisible(self, true);
    XWidget_activateWindow(self);
}

bool XWidget_isMinimized(const XWidget* self)
{
    /* 【镜像语义 2026-11-08】读控件侧镜像（=QWidgetPrivate::window_state
     * 同口径，overrideWindowState 才有效——见 XWidget.h 契约），镜像的
     * **平台回写路径**此前缺失：系统标题栏/任务栏/壳发起的最小化与还原走
     * XPlatformNativeWindow_win32.c 的 WM_SIZE → XWindowSystemInterface_
     * handleWindowStateChanged → XWindow_reportWindowStateChanged
     * （XWindow.c:1657），只落 XWindowPrivate::m_windowStates；控件侧此前
     * 只有本端请求路径写 ⇒ 系统最小化后公共查询恒 false、系统还原后镜像
     * 残留 Minimized（公共查询/saveGeometry 报错误状态）。
     * 现由桥接窗 WINDOW_STATE_CHANGE 分支的
     * XWidget_syncWindowStateFromPlatform()（本文件上方）在派发
     * changeEvent 之前把窗口生效态并回镜像，因此这里读镜像即读到平台
     * 实测结果。**不**在此直读窗口侧：那样 XWidget_overrideWindowState
     * （只写镜像、不向平台请求）会被架空，与 Qt 语义/本仓头文件契约不符。
     * 注意：四处**绘制闸**不用本函数，而用 xwidget_paintSuppressedByMinimize
     * （只认窗口侧）——闸要回答的是「窗口系统会不会显示像素」，纯逻辑
     * 最小化（override 只改镜像）不该冻结仍可见的窗口。
     * 【不设 m_isWindow 闸 2026-11-11】Qt 6.8 的 isMinimized 直接读
     * QWidgetPrivate::window_state（qwidget.cpp），子控件同样生效——
     * 本机探针：普通子控件 setWindowState(WindowMinimized) 后
     * isMinimized()==1；QMdiSubWindow（Qt::SubWindow，isWindow()==0）
     * showMinimized() 后 isMinimized()==1。此前按 m_isWindow 早退，
     * MDI 子窗最小化后公共查询恒 false（XWidget_isMaximized /
     * isFullScreen 同款，一并按 Qt 去掉闸）。 */
    return self && (self->m_windowState & XWindowState_Minimized) != 0;
}

bool XWidget_isMaximized(const XWidget* self)
{
    return self && (self->m_windowState & XWindowState_Maximized) != 0;
}

bool XWidget_isFullScreen(const XWidget* self)
{
    return self && (self->m_windowState & XWindowState_FullScreen) != 0;
}

bool XWidget_isActiveWindow(const XWidget* self)
{
    XWidget* top;
    if (!self) return false;
    top = self->m_isWindow ? (XWidget*)self : XWidget_topLevel(self);
    if (!top) return false;
    if (top->m_windowHandle)
        return XWindow_isActive((XWindow*)top->m_windowHandle);
    return (top->m_windowState & XWindowState_Active) != 0;
}

bool XWidget_isModal(const XWidget* self)
{
    /* 对标 Qt 6.8（qwidget.h:818-819）：isModal() 读**自身**的
     * window_modality（QWidgetPrivate::window_modality），非窗口控件
     * 因默认 NonModal 恒返回 false。此前本实现读顶层窗口的模态 →
     * 模态对话框内的普通子控件在 X 返回 true、Qt 返回 false，会误导
     * 应用逻辑。顶层语义另见 XWidget_isWindowModal。 */
    if (!self) return false;
    return self->m_windowModality != XWindowModality_NonModal;
}

bool XWidget_isWindowModal(const XWidget* self)
{
    XWidget* top;
    if (!self) return false;
    top = self->m_isWindow ? (XWidget*)self : XWidget_topLevel(self);
    if (!top) return false;
    return top->m_windowModality != XWindowModality_NonModal ||
           XWidget_testAttribute(top, XWidgetAttribute_ShowModal);
}

XWindowStates XWidget_windowState(const XWidget* self)
{
    return self ? self->m_windowState : XWindowState_NoState;
}

void XWidget_setWindowState(XWidget* self, XWindowStates state)
{
    XWindowStates old;
    XWindowStates special;
    if (!self) return;
    old = self->m_windowState;
    special = (XWindowStates)(XWindowState_Minimized |
                              XWindowState_Maximized |
                              XWindowState_FullScreen);
    /* 对标 Qt 6.8（qwidget.cpp:2963-2966）：新状态含 Minimized 时清
     * WindowActive 位（最小化的窗口不可能同时是活动窗口）；同值早退
     * （oldstate == newstate 时 Qt 直接返回，不重跑整条流程）。 */
    if (state & (XWindowStates)XWindowState_Minimized)
        state = (XWindowStates)(state & ~(XWindowStates)XWindowState_Active);
    if (old == state) return;
    if ((old & special) == 0 && (state & special) != 0) {
        /* 首次进入最小化/最大化/全屏：保存正常几何（对标 normalGeometry）。 */
        self->m_normalGeometry = self->m_windowRect;
    }
    self->m_windowState = state;
    /* 【批4 fix-verify#16 2026-11-06】防回环闸随窗口态设置期生效：
     * XWindow_setWindowStates 平台落地及后续通知/事件派发期间若同步
     * 回写几何（setGeometry），不得反向清掉刚设置的 Maximized/
     * FullScreen 位（Qt data.in_set_window_state 同款，
     * qwidget.cpp:7283）。 */
    g_xwidgetInSetWindowState = true;
    if (self->m_isWindow && self->m_windowHandle)
        XWindow_setWindowStates((XWindow*)self->m_windowHandle, state);
#if XWIDGET_ON && XWINDOW_ON && XSTYLE_ON && XWINDOWEVENT_ON
    /* 【全屏条带抑制 2026-10-23】状态落地通知装饰层（条显隐+保留边距
     * 重算）：控件侧请求路径的直呼通知——软件路径（fbdev）与无 WM 平台
     * 的本地状态翻转由此达装饰层（有 WM 的回写路径走 windowStateChanged
     * 信号接线；该信号在上方 XWindow_setWindowStates 内已同步发射并经
     * 槽应用过同一翻转，此处直呼经抑制账幂等短路，零重复应用）。
     * 【2026-10-24 收口】同尺寸 RESIZE 回放（全屏翻转的内容区重排踢）
     * 并入 XWindowDecoration_notifyWindowState 尾部——它是「条显隐+边距
     * 翻转已落地」的唯一判定点，WM 回写路径（signal 槽转派）同享此踢，
     * 本函数不再重复回放（否则直呼路径双跑幂等回放）。 */
    XWindowDecoration_notifyWindowState(self);
#endif
#if XWIDGET_ON && XWINDOW_ON && XSTYLE_ON && XWINDOWEVENT_ON
    /* 【WINDOW_STATE_CHANGE 派发 2026-10-25】对标 Qt：窗口状态真变化时向
     * 顶层控件派发 QEvent::WindowStateChange（qwidget.cpp:QWidgetPrivate::
     * hide_helper 同款），应用侧据此重排自绘 chrome——自定义标题条/品牌条/
     * 工具条这类**框架不认识的布局子控件**，此前全屏态下无任何通知可监听，
     * 只能各自读 XWidget_isFullScreen 轮询或干脆不响应（demo 品牌条在全屏
     * 后仍占 40px 顶部条带＝「标题栏还在」的根因）。
     * 位置在本函数尾部：装饰层的条显隐/边距重算与同尺寸 RESIZE 回放均已
     * 落地，changeEvent 内读到的是收敛后的状态（与 Qt「状态先落、事件后
     * 派」一致）。同值重复设置（old==state）不派发——Qt 亦只在真变化时
     * 发 WindowStateChange；showNormal/showMaximized/showFullScreen 三个
     * show 入口都先 setState 再 setVisible，事件因此先于窗口映射，槽内
     * 布局重算在 show 落位后由既有 LAYOUT_REQUEST 兜底。
     * 事件栈区构造：changeEvent 契约只读状态位（XWidget_windowState），
     * 派发返回即析构，无需堆分配。 */
    if (old != state)
    {
        XEvent ev;
        XEvent_init(&ev, XEVENT_TYPE_WINDOW_STATE_CHANGE);
        XWidget_sendEvent(self, &ev);
        XClassDeinit(&ev);
    }
#endif
    /* 【最小化→还原必须补画 2026-11-08】最小化期间三道投递闸 + flush 闸
     * 全部早退，PAINT 被丢弃、脏区只留在 m_dirty；还原后若既不换几何也
     * 没有新的暴露事件，画面会停在最小化前的旧帧（用户可见「还原后画面
     * 不刷新」）。此处以应用侧还原路径（XWidget_showNormal/setWindowState）
     * 与平台回写路径（XWidget_syncWindowStateFromPlatform）两处闭环：
     * 谁能清掉 Minimized 谁负责补一帧整窗。 */
    if ((old & (XWindowStates)XWindowState_Minimized) &&
        (state & (XWindowStates)XWindowState_Minimized) == 0 &&
        self->m_visible && !self->m_deiniting)
        xwidget_invalidateOwnArea(self);
    g_xwidgetInSetWindowState = false;
}

void XWidget_overrideWindowState(XWidget* self, XWindowStates state)
{
    if (!self) return;
    /* 对标 QWidget::overrideWindowState：只覆盖逻辑状态，不请求平台窗口，
     * 也不维护 normalGeometry。当前事件系统没有 isOverride 标志，故不伪造
     * 状态变更事件。
     * [逻辑态 vs 绘制闸 2026-11-08] 本接口只改镜像，**不会**改变窗口系统的
     * 事实态：四处绘制闸读的是窗口侧（xwidget_paintSuppressedByMinimize），
     * 因此 overrideWindowState(Minimized) 不会冻结仍可见的窗口，也不需要
     * 平台事件来「还原」——平台真最小化/还原仍分别由
     * XWindow_reportWindowStateChanged → XWidget_syncWindowStateFromPlatform
     * 与 show 路径驱动。 */
    self->m_windowState = state;
}

XWindowModality XWidget_windowModality(const XWidget* self)
{
    return self ? self->m_windowModality : XWindowModality_NonModal;
}

/** @brief SetWindowModality 虚槽默认实现（对标 QWidget::setWindowModality
 *         的基类实现：存档 + WA_ShowModal/WA_SetWindowModality 属性位 +
 *         平台窗口/WindowModal 在册表维护）。 */
static void xwidget_setWindowModality_default(XWidget* self,
                                              XWindowModality modality)
{
    if (!self) return;
    self->m_windowModality = modality;
    /* 对标 Qt 6.8（qwidget.cpp:2825-2826）：setWindowModality 同步置位
     * WA_ShowModal 与 WA_SetWindowModality 两个属性位。此前本实现只存
     * m_windowModality → 两个属性位全库无置位点，XWidget_isWindowModal
     * 的 ShowModal 兜底分支是永假死代码。 */
    XWidget_attrSet(&self->m_attributes, XWidgetAttribute_ShowModal,
                    modality != XWindowModality_NonModal);
    XWidget_attrSet(&self->m_attributes, XWidgetAttribute_SetWindowModality,
                    true);
    if (self->m_isWindow && self->m_windowHandle)
        XWindow_setModality((XWindow*)self->m_windowHandle, modality);
    /* 【WindowModal 在册表 2026-11-24】可见窗在模态改档时同步维护
     * （显/隐路径由 setVisibleImpl 维护，此补可见期间改档的缺口）。 */
    if (self->m_isWindow && XWidget_isVisible(self)) {
        if (modality == XWindowModality_WindowModal)
            xwidget_windowModalRegister(self);
        else
            xwidget_windowModalUnregister(self);
    }
}

/** @brief setWindowModality 虚槽分派入口（对标 public
 *         QWidget::setWindowModality 的调用形态）。
 * @details 经对象虚表分派到 EXWidget_SetWindowModality 槽位；未绑定虚表
 *          或槽位为空时回落基类默认实现。Qt 6.8 中 QMessageBox 以同名
 *          成员函数遮蔽基类（qmessagebox.cpp:2721-2730，无平台守卫），
 *          C 侧由 XMessageBox 覆写本槽兑现该遮蔽——槽位只在枚举尾部
 *          追加（XWidget.h EXWidget_SetWindowModality），既有槽位序
 *          不变，派生类虚表按宏继承自动获得新槽位。 */
void XWidget_setWindowModality(XWidget* self, XWindowModality modality)
{
    if (!self) return;
    if (((const XClass*)self)->m_vtable) {
        void (*slot)(XWidget*, XWindowModality) =
            XClassGetVirtualFunc((XWidget*)self, EXWidget_SetWindowModality,
                                 void (*)(XWidget*, XWindowModality));
        if (slot) { slot(self, modality); return; }
    }
    xwidget_setWindowModality_default(self, modality);
}

void XWidget_activateWindow(XWidget* self)
{
    XWidget* top;
    if (!self) return;
    top = self->m_isWindow ? (XWidget*)self : XWidget_topLevel(self);
    if (!top) return;
    /* 对标 Qt 6.8（qwidget.cpp:12965-12971）：activateWindow() 只
     * requestActivate，**从不**改 windowState。此前本实现把 Active 位
     * 写进 m_windowState → 污染窗口状态（影响 restoreGeometry 与状态
     * 判定），且让无句柄窗口的 isActiveWindow 在 activateWindow 之后
     * 恒真。平台激活态另有真实来源 XWindow_isActive。 */
    if (top->m_windowHandle)
        XWindow_requestActivate((XWindow*)top->m_windowHandle);
}

bool XWidget_close(XWidget* self)
{
    XCloseEvent event;
    bool accepted;
    if (!self) return true;
    if (self->m_isClosing) return true;
    self->m_isClosing = 1;
    XCloseEvent_init(&event, XEVENT_TYPE_CLOSE);
    XWidget_event_base(self, (XEvent*)&event);
    accepted = XEvent_isAccepted((XEvent*)&event);
    XClassDeinit(&event);
    self->m_isClosing = 0;
    if (accepted)
        XWidget_setVisible(self, false);
    return accepted;
}

/* ==================== 标题/图标/文件路径/透明度（对标 QWidget） ==================== */

const XString* XWidget_windowTitle(const XWidget* self)
{
    XWidget* w = (XWidget*)self;
    if (!self) return NULL;
    /* 对标 Qt 6.8（qwidget.cpp:5997-6003）：未显式设置标题但设置了
     * filePath 时，windowTitle() 派生为「文件名 + "[*]"」
     * （`QFileInfo(filePath).fileName() + "[*]"`）——此前本实现派生
     * 纯文件名（8675-8687 实读），派生串进不了 marker 链，
     * setWindowModified 联动以 m_windowTitle 非空为门，
     * 文件派生标题的「已修改」星号永不出现（批5 fix-verify#7）。
     * 派生串缓存进控件自有字段后按借用指针返回（禁止返回临时
     * XString*）。 */
    if (!w->m_windowTitle &&
        w->m_windowFilePath &&
        XString_size(w->m_windowFilePath) > 0) {
        /* 派生串缓存：同值重复调用必须返回同一借用指针（对标
         * setWindowFilePath 同值早退后缓存不重建）。缓存失效点：
         * setWindowFilePath 值变化、setWindowTitle 赋值、控件析构。 */
        if (w->m_windowTitleDerived) return w->m_windowTitleDerived;
        const char* utf8 = XString_toUtf8(w->m_windowFilePath);
        const char* base = utf8 ? utf8 : "";
        const char* slash = base;
        const char* p;
        size_t nameLen;
        size_t total;
        char* derived;
        for (p = base; *p; ++p) {
            if (*p == '/' || *p == '\\') slash = p + 1;
        }
        nameLen = XStrlen(slash);
        total = nameLen + 3; /* + "[*]" */
        derived = (char*)XMemory_malloc(total + 1, XCLASS_DEFAULT_MEMORY_TYPE);
        if (!derived) return w->m_windowTitleDerived;
        XMemcpy(derived, slash, nameLen);
        XMemcpy(derived + nameLen, "[*]", 3);
        derived[total] = '\0';
        XWidget_freeString(&w->m_windowTitleDerived);
        w->m_windowTitleDerived = XString_create_utf8(derived);
        XMemory_free(derived, XCLASS_DEFAULT_MEMORY_TYPE);
        return w->m_windowTitleDerived;
    }
    return w->m_windowTitle;
}

/** @brief 标题中的 "[*]" 占位符处理（对标 Qt 6.8
 *         qt_setWindowTitle_helperHelper，qwidget.cpp:6017-6052）。
 * @details 【批5 fix-verify#9 + new-code#13 2026-11-06】移植 Qt
 *          段计数算法（qwidget.cpp:6029-6050）：逐段统计连续 "[*]"
 *          出现次数，奇数段只替换**段末**一个占位符（已修改→"*"、
 *          未修改→删除），偶数段保留；最后把 "[*][*]" 还原为
 *          "[*]"（转义语义）。此前 strstr 单次查找单次替换——
 *          "a[*]b[*]c" 第二处与 "[*][*]" 转义全不处理；libc
 *          strstr/strlen/memcpy 违反风格文档 2026-11-03
 *          「string.h 移出白名单」裁定，一并换 XStrstr/XStrlen/
 *          XMemcpy（XStringUtils.h:224/199、XMemory.h:496）。
 * @param      self 目标控件。
 * @param      title 原始标题（借用）。
 * @return     替换后的标题（新分配的 XString*，调用方负责 XClassDelete）；
 *             输入无 "[*]" 时返回 NULL（调用方沿用原标题）。
 */
static XString* xwidget_applyModifiedMarker(XWidget* self, const XString* title)
{
    const char* utf8;
    const char* marker = "[*]";
    const size_t markerLen = 3;
    char* buf;
    size_t len;
    size_t cap;
    size_t index;
    XString* out;
    if (!self || !title) return NULL;
    utf8 = XString_toUtf8(title);
    if (!utf8 || !*utf8) return NULL;
    len = XStrlen(utf8);
    /* 编辑只缩不增（"*" 或空串替代 "[*]"，成对还原亦缩），容量取
     * 原长 + 1 足够；用 XMemory_malloc/XMemory_free 同族分配。 */
    cap = len + 1;
    buf = (char*)XMemory_malloc(cap, XCLASS_DEFAULT_MEMORY_TYPE);
    if (!buf) return NULL;
    XMemcpy(buf, utf8, len + 1);
    index = 0;
    while (index < len) {
        const char* found = XStrstr(buf + index, marker);
        size_t segStart;
        size_t count = 0;
        size_t pos;
        if (!found) break;
        segStart = (size_t)(found - buf);
        pos = segStart;
        /* 统计本段连续 "[*]" 个数（Qt 6029-6033 内层 while）。 */
        while (pos + markerLen <= len &&
               XStrstr(buf + pos, marker) == buf + pos) {
            ++count;
            pos += markerLen;
        }
        if (count % 2) {
            /* 奇数段：替换段末一个占位符（Qt 6035-6044）。 */
            size_t last = pos - markerLen;
            size_t tailLen = len - (last + markerLen);
            if (XWidget_isWindowModified(self)) {
                buf[last] = '*';
                if (tailLen)
                    XMemcpy(buf + last + 1, buf + last + markerLen,
                            tailLen);
                len = last + 1 + tailLen;
            } else {
                if (tailLen)
                    XMemcpy(buf + last, buf + last + markerLen, tailLen);
                len = last + tailLen;
            }
            buf[len] = '\0';
            index = last;
        } else {
            index = pos;
        }
    }
    /* 成对还原：cap.replace("[*][*]", "[*]")（Qt 6050）。 */
    index = 0;
    while (index < len) {
        char* found = (char*)XStrstr(buf + index, "[*][*]");
        size_t at;
        size_t tailLen;
        if (!found) break;
        at = (size_t)(found - buf);
        tailLen = len - (at + markerLen * 2);
        XMemcpy(buf + at, marker, markerLen);
        if (tailLen)
            XMemcpy(buf + at + markerLen, buf + at + markerLen * 2,
                    tailLen);
        len = at + markerLen + tailLen;
        buf[len] = '\0';
        index = at + markerLen;
    }
    out = XString_create_utf8(buf);
    XMemory_free(buf, XCLASS_DEFAULT_MEMORY_TYPE);
    return out;
}

/** @brief 标题落平台统一入口：展开 "[*]" 占位符后写桥接窗口标题。
 * @details 【批5 fix-verify#7 2026-11-06】setWindowTitle /
 *          setWindowFilePath / setWindowModified 三条联动路径统一走本
 *          入口：此前 filePath 派生路径直落 XWindow_setTitle(title)
 *          绕过 marker，且 setWindowModified 以 m_windowTitle 非空
 *          为门——派生标题（windowTitle() 的返回值）进不了 marker 链。
 *          对标 Qt qwidget.cpp:6017-6052 helper + 6037-6044 落平台。 */
static void xwidget_applyTitleToWindow(XWidget* self)
{
    const XString* title;
    XString* marked;
    if (!self || !self->m_isWindow || !self->m_windowHandle) return;
    title = XWidget_windowTitle(self);
    marked = xwidget_applyModifiedMarker(self, title);
    XWindow_setTitle((XWindow*)self->m_windowHandle,
                     marked ? marked : title);
    XWidget_freeString(&marked);
}

/** @brief 图标文本落平台统一入口：展开 "[*]" 占位符后写桥接窗口图标文本。
 * @details 对标 Qt 6.8 QWidgetPrivate::setWindowIconText_helper
 *          （qwidget.cpp:6072-6077）——与标题共用
 *          qt_setWindowTitle_helperHelper 的 "[*]" 展开，再经
 *          setWindowIconText_sys 落平台（xcb 写 _NET_WM_ICON_NAME）。
 *          setWindowIconText 与 setWindowModified 两条联动路径共用本入口
 *          （后者对标 qwidget.cpp:11695-11696 `setWindowIconText_helper(
 *          q->windowIconText())` 的重推）。 */
static void xwidget_applyIconTextToWindow(XWidget* self)
{
    XString* marked;
    if (!self || !self->m_isWindow || !self->m_windowHandle) return;
    marked = xwidget_applyModifiedMarker(self, self->m_windowIconText);
    XWindow_setIconText((XWindow*)self->m_windowHandle,
                        marked ? marked : self->m_windowIconText);
    XWidget_freeString(&marked);
}

void XWidget_setWindowTitle(XWidget* self, const XString* title)
{
    XString* old;
    XString* copy;
    bool changed;
    if (!self) return;
    copy = XWidget_copyString(title);
    old = self->m_windowTitle;
    if (old && copy)
        changed = !XString_equals(old, copy, XChar_CaseSensitive);
    else
        changed = (old != copy); /* 一个为 NULL、一个非 NULL 视为变化。 */
    /* 对标 Qt 6.8（qwidget.cpp:6132-6133）：setWindowTitle 的同值早退
     * 条件是 `windowTitle() == title && !title.isEmpty() && !title.isNull()`
     * ——**仅当新标题非空且非 null 时**才早退；空串/null 标题每次都继续
     * （派发信号 + WindowTitleChange 事件）。
     * 此前本实现把早退完全去掉（同值非空标题也重复发射），与 Qt 不符。 */
    if (!changed && copy && !XString_isEmpty_base((const XContainer*)copy)) {
        /* 同值非空标题 → 与 Qt 一致地早退（不重复发射）。 */
        XWidget_freeString(&copy);
        return;
    }
    self->m_windowTitle = copy;
    XWidget_freeString(&old); /* 替换旧值后释放原字符串，避免 setter 重复赋值泄漏。 */
    XWidget_freeString(&self->m_windowTitleDerived); /* 显式标题优先 → 派生缓存失效 */
    /* 对标 Qt 6.8（qwidget.cpp:6134-6149）：继续路径每次派发
     * windowTitleChanged 信号 + 向控件派发 QEvent::WindowTitleChange。
     * X 侧对应 XEVENT_TYPE_WINDOW_TITLE_CHANGE（XEventType.h:38 已定义
     * 却全库零派发点）。 */
    {
        XEvent event;
        XEvent_init(&event, XEVENT_TYPE_WINDOW_TITLE_CHANGE);
        XWidget_sendEvent(self, &event);
    }
    /* 标题 "[*]" 占位符按当前修改状态落地（对标 Qt qwidget.cpp:6037-6044）。 */
    xwidget_applyTitleToWindow(self);
#if XWIDGET_ON && XWINDOW_ON && XSTYLE_ON && XWINDOWEVENT_ON
    /* 标题变化即刷自绘标题栏条带（桌面由 WM 显示，装饰未激活时零开销）。 */
    XWindowDecoration_notifyAppearanceChanged(self);
#endif
    XWidget_windowTitleChanged_signal(self, self->m_windowTitle);
#if XWINDOW_ON && XACCESSIBLE_ON
    XPlatformAccessibility_notifyWidget(XAccessibleEvent_NameChanged, self);
#endif
}

const XString* XWidget_windowIconText(const XWidget* self)
{
    return self ? self->m_windowIconText : NULL;
}

void XWidget_setWindowIconText(XWidget* self, const XString* text)
{
    XString* old;
    XString* copy;
    if (!self) return;
    copy = XWidget_copyString(text);
    old = self->m_windowIconText;
    /* 同值早退（对标 Qt 6.8 qwidget.cpp:6108-6109 `if (QWidget::
     * windowIconText() == iconText) return;`）：本入口的比较是 QString
     * **值语义**——null 与空串相等（QString() == QString("") 为真）⇒
     * 「一个 NULL、一个空串」也算同值，不派发事件、不发信号。
     * 注意不能先比「是否同为 NULL」再比内容：NULL ↔ 空串落在
     * 「一空一非空」分支会漏判成变化（XWidget.windowIconTextSemantics
     * 的 641/645 断言即此）。 */
    {
        bool oldEmpty = (old == NULL) ||
                        XString_isEmpty_base((const XContainer*)old);
        bool newEmpty = (copy == NULL) ||
                        XString_isEmpty_base((const XContainer*)copy);
        if (oldEmpty && newEmpty) {
            XWidget_freeString(&copy);
            return;
        }
        if (old && copy && XString_equals(old, copy, XChar_CaseSensitive)) {
            XWidget_freeString(&copy);
            return;
        }
    }
    self->m_windowIconText = copy;
    XWidget_freeString(&old); /* 替换旧值后释放原字符串，避免 setter 重复赋值泄漏。 */
    /* 平台落点（对标 qwidget.cpp:6072-6090 setWindowIconText_helper）：
     * 仅在窗口已创建（有桥接窗口）后把 "[*]" 按当前修改状态展开再下发
     * ——与标题共用 xwidget_applyModifiedMarker（Qt 走同一个
     * qt_setWindowTitle_helperHelper）。未创建时只存原值，创建期由
     * XWidget_createWindow 补推（Qt qwidget.cpp:1233-1234 同序）。 */
    xwidget_applyIconTextToWindow(self);
    /* 对标 Qt 6.8（qwidget.cpp:6115-6118）：早退之后必然变化——派发
     * QEvent::IconTextChange（XEVENT_TYPE_ICON_TEXT_CHANGE，
     * XEventType.h:96 已定义却全库零派发点）——应用层经 changeEvent
     * 感知图标文本变更——随后发 windowIconTextChanged 信号。 */
    {
        XEvent event;
        XEvent_init(&event, XEVENT_TYPE_ICON_TEXT_CHANGE);
        XWidget_sendEvent(self, &event);
    }
    XWidget_windowIconTextChanged_signal(self, self->m_windowIconText);
}

XIcon XWidget_windowIcon(const XWidget* self)
{
    XIcon out;
    const XWidget* w;
    XIcon_init(&out);
    if (!self) return out;
    /* 对标 QWidget::windowIcon()：本控件未显式设置图标（图标为空）时沿
       父链向顶层传播解析，命中最近的非空图标；链上全部为空时回落应用
       图标（QGuiApplication::windowIcon），应用也未设置则返回空图标。 */
    w = self;
    while (w && ((const XObject*)w)->m_is_widget && XIcon_isNull(&w->m_icon))
        w = (const XWidget*)XObject_parent((XObject*)w);
    if (w && ((const XObject*)w)->m_is_widget && !XIcon_isNull(&w->m_icon)) {
        /* XClassCopy 对 XIcon 是共享私有数据（refcount 增量）的浅拷贝；调用方
           用 XClassDeinit 释放本副本即可（契约同 XWidget_font）。 */
        XClassCopy(&out, &w->m_icon);
        return out;
    }
#if XGUIAPPLICATION_ON
    {
        XIcon* appIcon = XGuiApplication_windowIcon();
        if (appIcon) {
            XClassCopy(&out, appIcon);
            XClassDelete((XClass*)appIcon);
        }
    }
#endif /* XGUIAPPLICATION_ON */
    return out;
}

void XWidget_setWindowIcon(XWidget* self, const XIcon* icon)
{
    XIcon empty;
    int64_t oldKey;
    int64_t newKey;
    if (!self) return;
    oldKey = XIcon_cacheKey(&self->m_icon);
    if (icon) {
        /* 共享式浅拷贝（XIconPrivate refcount 增量），旧引用自动释放。 */
        XClassCopy(&self->m_icon, icon);
    } else {
        /* setWindowIcon(空图标) 清除图标（对标 setWindowIcon(QIcon())）。 */
        XIcon_init(&empty);
        XClassCopy(&self->m_icon, &empty);
        XClassDeinit(&empty);
    }
    newKey = XIcon_cacheKey(&self->m_icon);
    /* 对标 QWidget::setWindowIcon_sys：仅顶层控件且桥接窗口已创建时刷新
       平台窗口图标；窗口未创建时仅存值，惰性创建时由 XWidget_createWindow
       携带 m_icon。子控件设置只存自身值，不改顶层平台图标（Qt 6 行为）。 */
    if (self->m_isWindow && self->m_windowHandle)
        XWindow_setIcon((XWindow*)self->m_windowHandle, &self->m_icon);
#if XWIDGET_ON && XWINDOW_ON && XSTYLE_ON && XWINDOWEVENT_ON
    /* 图标变化即刷自绘标题栏（系统菜单钮绘制窗口图标）。 */
    if (newKey != oldKey)
        XWindowDecoration_notifyAppearanceChanged(self);
#endif
    /* 对标 Qt 6.8（qwidget.cpp:6228）：setWindowIcon **无条件** emit
     * windowIconChanged（Qt 不做同值早退）。
     * 【批5 fix-verify#11 2026-11-06】派发口径按 Qt
     * QWidgetPrivate::setWindowIcon_helper（qwidget.cpp:6191-6200）：
     * ① 仅**无平台窗口句柄**时向自身派发 WindowIconChange——顶层
     * 已建柄时由 setWindowIcon_sys→桥接窗口→顶层事件传播链送达，
     * 免自身重复；② 非窗口子控件逐个派发（此前无条件只发自身、
     * 无子控件循环）。 */
    {
        XEvent event;
        XEvent_init(&event, XEVENT_TYPE_WINDOW_ICON_CHANGE);
        if (!(self->m_isWindow && self->m_windowHandle))
            XWidget_sendEvent(self, &event);
        {
            const XVector* children = XObject_children((XObject*)self);
            size_t i;
            size_t n = children ? XVector_size_base((const XContainer*)children)
                                : 0;
            for (i = 0; i < n; ++i) {
                XObject* child =
                    *(XObject**)XVector_at_base(children, (int64_t)i);
                XWidget* cw;
                if (!child || !child->m_is_widget) continue;
                cw = (XWidget*)child;
                if (cw->m_isWindow) continue;
                XWidget_sendEvent(cw, &event);
            }
        }
    }
    XWidget_windowIconChanged_signal(self, &self->m_icon);
}

const XString* XWidget_windowFilePath(const XWidget* self)
{
    return self ? self->m_windowFilePath : NULL;
}

void XWidget_setWindowFilePath(XWidget* self, const XString* path)
{
    XString* copy;
    if (!self) return;
    copy = XWidget_copyString(path);
    /* 对标 Qt 6.8（qwidget.cpp:6291-6315）：setWindowFilePath 同值早退
     * （值未变即返回），且 caption 为空时联动重跑标题回退（未设标题时
     * 标题取文件名，见 XWidget_windowTitle）。 */
    if (self->m_windowFilePath && copy &&
        XString_equals(self->m_windowFilePath, copy, XChar_CaseSensitive)) {
        XWidget_freeString(&copy);
        return;
    }
    XWidget_freeString(&self->m_windowFilePath);
    self->m_windowFilePath = copy;
    XWidget_freeString(&self->m_windowTitleDerived); /* filePath 变 → 派生标题失效 */
    if (self->m_isWindow && self->m_windowHandle)
        XWindow_setFilePath((XWindow*)self->m_windowHandle,
                            self->m_windowFilePath);
    /* caption 为空 → 联动重跑标题（Qt：未显式设标题时 windowTitle() 派生
     * 自 filePath，见 XWidget_windowTitle）。【批5 fix-verify#7】统一经
     * xwidget_applyTitleToWindow 落地：派生标题含 "[*]"，须走 marker
     * 展开（此前直落 XWindow_setTitle(title) 绕过整条 marker 链）。 */
    if (!self->m_windowTitle ||
        XString_size(self->m_windowTitle) == 0)
        xwidget_applyTitleToWindow(self);
}

double XWidget_windowOpacity(const XWidget* self)
{
    return self ? (double)self->m_windowOpacity : 1.0;
}

void XWidget_setWindowOpacity(XWidget* self, double opacity)
{
    float clamped;
    if (!self) return;
    if (opacity < 0.0) opacity = 0.0;
    if (opacity > 1.0) opacity = 1.0;
    clamped = (float)opacity;
    if (self->m_windowOpacity == clamped) return;
    self->m_windowOpacity = clamped;
    if (self->m_isWindow && self->m_windowHandle)
        XWindow_setOpacity((XWindow*)self->m_windowHandle, clamped);
}

bool XWidget_isWindowModified(const XWidget* self)
{
    return self ? XWidget_testAttribute(self, XWidgetAttribute_WindowModified)
                : false;
}

void XWidget_setWindowModified(XWidget* self, bool modified)
{
    if (!self) return;
    XWidget_setAttribute(self, XWidgetAttribute_WindowModified, modified);
    /* 对标 Qt 6.8（qwidget.cpp:11678）：向控件派发 QEvent::ModifiedChange
     * （XEVENT_TYPE_MODIFIED_CHANGE，XEventType.h:97 已定义却全库零
     * 派发点）——应用层经 changeEvent 感知「已修改」标志翻转。 */
    {
        XEvent event;
        XEvent_init(&event, XEVENT_TYPE_MODIFIED_CHANGE);
        XWidget_sendEvent(self, &event);
    }
    /* 修改标志翻转 → 重跑标题（"[*]" 占位符随之在 "*"/空之间切换，
     * 对标 Qt qwidget.cpp:6037-6044 + 11678 的联动）。
     * 【批5 fix-verify#7】去掉 m_windowTitle 非空门：filePath 派生
     * 标题同样含 "[*]"，统一经 xwidget_applyTitleToWindow 落地。 */
    xwidget_applyTitleToWindow(self);
    /* 图标文本同样重推（对标 qwidget.cpp:11695-11696
     * `setWindowIconText_helper(q->windowIconText());`：标题与图标文本
     * 共用 "[*]" 展开，修改标志翻转后两者都要重新落平台）。 */
    xwidget_applyIconTextToWindow(self);
}

/* ==================== 控件级自定义标题条（XGUI_CUSTOM_TITLEBAR_ON） ==================== */

#if XGUI_CUSTOM_TITLEBAR_ON
/**
 * @brief      设置控件级自定义标题条（消费分层与借用契约见 XWidget.h）。
 * @details    挂载/解挂语义逐行对齐 XDockWidget.c 原行内 setter：同指针
 *             幂等短路；旧条先隐藏再摘父链归还创建方（不释放）；新条挂
 *             为子控件并显式 show。摆位归消费方：顶层=窗口装饰系统（下
 *             方 syncWindow 重钉）、XDockWidget=停靠布局（本类薄包装
 *             setter 在挂载后补钉位，见 XDockWidget.c）、无消费者普通
 *             控件=仅存储。
 * @param      self 目标控件；可为 NULL。
 * @param      bar 新标题条借用指针；可为 NULL 恢复默认标题条。
 * @return     无返回值。
 */
void XWidget_setTitleBarWidget(XWidget* self, XWidget* bar)
{
    XWidget* old;
    if (!self || self->m_titleBarWidget == bar) return;
    old = self->m_titleBarWidget;
    if (old) {
        /* 借用承载（头文件契约：释放责任归创建方）：旧自定义标题条
         * 不删除，若曾挂到本控件则摘父链归还创建方（同 setWidget 的
         * 摘除语义；XDockWidget 原行内 setter 同口径）。 */
        XWidget_setVisible(old, false);
        if (XWidget_parentWidget(old) == self)
            XWidget_setParent(old, NULL, 0);
    }
    self->m_titleBarWidget = bar;
    if (bar) {
        /* 挂为本控件子控件、显式 show（框架显式 show 语义；条区几何
         * 由消费方钉位：装饰系统/停靠布局，普通控件不摆位）。 */
        XWidget_setParent(bar, self, 0);
        XWidget_show(bar);
    }
    XWidget_update(self);
#if XWIDGET_ON && XWINDOW_ON && XSTYLE_ON && XWINDOWEVENT_ON
    /* 顶层消费方即时重算窗口装饰（含自定义条接管与保留边距刷新）；
     * 非顶层该调用自短路，无需在此判断。 */
    XWindowDecoration_syncWindow(self);
#endif
}

XWidget* XWidget_titleBarWidget(const XWidget* self)
{
    return self ? self->m_titleBarWidget : NULL;
}
#endif /* XGUI_CUSTOM_TITLEBAR_ON */

/* ==================== 可用性与焦点（对标 QWidget） ==================== */

bool XWidget_isEnabled(const XWidget* self)
{
    if (!self) return false;
    /* QWidget::isEnabled() 的实现只观察 WA_Disabled；WA_ForceDisabled
     * 仅用于 setEnabled() 的递归传播筛选，不能单独改变查询结果。 */
    return !XWidget_attrTest(&self->m_attributes, XWidgetAttribute_Disabled);
}

void XWidget_setEnabled(XWidget* self, bool enabled)
{
    bool oldEnabled;
    XEvent event;
    XWidget* parent;
    if (!self) return;
    /* 先读取当前有效状态，再写入显式 ForceDisabled 请求；否则禁用请求
     * 会先改变 isEnabled() 的观察值，导致 Qt 的状态转换被短路。 */
    oldEnabled = XWidget_isEnabled(self);
    /* Qt 先记录显式请求。因此在禁用父控件下调用 setEnabled(true) 时，
     * 会清除 WA_ForceDisabled，但保留继承得到的 WA_Disabled，直到父控件
     * 再次启用后才恢复有效状态。 */
    XWidget_attrSet(&self->m_attributes, XWidgetAttribute_ForceDisabled,
                    !enabled);
    /* QWidget 不允许在禁用的非窗口父控件下显式重新启用子控件；
     * 父控件重新启用时由传播逻辑统一恢复未显式禁用的子控件。 */
    parent = XWidget_parentWidget(self);
    if (enabled && !self->m_isWindow && parent && !XWidget_isEnabled(parent))
        return;
    if (oldEnabled == enabled) return;
    self->m_enabled = enabled ? 1 : 0;
    XWidget_attrSet(&self->m_attributes, XWidgetAttribute_Disabled,
                    !enabled);
    if (!enabled && g_focusWidget == self) {
        /* 对标 Qt 6.8（qwidget.cpp:3400-3404）：禁用持焦控件时先尝试把
         * 焦点顺延到下一个可聚焦子控件，失败才 clearFocus。此前 X 无条件
         * 清焦 → 焦点直接消失、键盘输入中断。 */
        if (!XWidget_focusNextChild(self))
            XWidget_clearFocusBase(self, XFocusReason_Other);
    }
    if (oldEnabled != enabled) {
        XEvent_init(&event, XEVENT_TYPE_ENABLED_CHANGE);
        XWidget_event_base(self, &event);
    }
    XWidget_propagateEnabled(self, enabled);
    XWidget_update(self);
#if XWINDOW_ON && XACCESSIBLE_ON
    XPlatformAccessibility_notifyWidget(XAccessibleEvent_StateChanged, self);
#endif
}

void XWidget_setDisabled(XWidget* self, bool disabled)
{
    XWidget_setEnabled(self, !disabled);
}

bool XWidget_isEnabledTo(const XWidget* self, const XWidget* ancestor)
{
    const XWidget* w;
    if (!self) return false;
    w = self;
    /* 对齐 QWidget::isEnabledTo：只检查显式禁用标志，并在当前窗口
     * 边界停止；传播得到的 WA_Disabled 不应被重复解释。 */
    /* 【二轮对齐 2026-11-06】经 XWidget_parentWidget 取父（与
     * XWidget_topLevel 同口径）：绕过控件 API 挂非控件父时，裸
     * XObject_parent 上溯会按 XWidget* 解引用非控件结构体（越界读
     * m_isWindow/m_attributes）。Qt 父链遍历一律经 parentWidget()
     * （qwidget.cpp:3112-3122 isEnabledTo 同口径）。 */
    while (!XWidget_attrTest(&w->m_attributes,
                             XWidgetAttribute_ForceDisabled) &&
           !w->m_isWindow) {
        XWidget* pw = XWidget_parentWidget(w);
        if (!pw || pw == ancestor)
            break;
        w = pw;
    }
    return !XWidget_attrTest(&w->m_attributes,
                             XWidgetAttribute_ForceDisabled);
}

XWidgetFocusPolicy XWidget_focusPolicy(const XWidget* self)
{
    return self ? self->m_focusPolicy : XWidgetFocusPolicy_NoFocus;
}

void XWidget_setFocusPolicy(XWidget* self, XWidgetFocusPolicy policy)
{
    if (!self) return;
    self->m_focusPolicy = policy;
    /* 对标 Qt 6.8（qwidget.cpp:7864-7865）：setFocusPolicy 同步给
     * focusProxy。此前本实现只赋值自身 → 复合控件代理侧的策略位与 Qt
     * 不同（复合控件焦点判定按代理策略位走，口径分裂）。 */
    if (self->m_focusProxy && self->m_focusProxy != self) {
        XWidget* proxy = self->m_focusProxy;
        uint32_t guard = 0;
        /* 沿代理链转发（限深防环）。 */
        while (proxy && guard < 64u) {
            proxy->m_focusPolicy = policy;
            if (proxy->m_focusProxy == proxy) break;
            proxy = proxy->m_focusProxy;
            ++guard;
        }
    }
}

bool XWidget_hasFocus(const XWidget* self)
{
    XWidget* proxy;
    XWidget* target;
    if (!self) return false;
    proxy = XWidget_deepestFocusProxy(self);
    target = proxy ? proxy : (XWidget*)self;
    return g_focusWidget == target;
}

XWidget* XWidget_focusWidget(const XWidget* self)
{
    XWidget* top;
    if (!self) return NULL;
    top = self->m_isWindow ? (XWidget*)self : XWidget_topLevel(self);
    if (g_focusWidget && XWidget_topLevel(g_focusWidget) == top)
        return g_focusWidget;
    return NULL;
}

/** @brief 返回应用当前持有键盘焦点的控件（全局；对标 QApplication::focusWidget()）。 */
XWidget* XWidget_appFocusWidget(void)
{
    return g_focusWidget;
}

void XWidget_setFocus(XWidget* self)
{
    /* QWidget::setFocus() 内联实现使用 Qt::OtherFocusReason。 */
    XWidget_setFocus_2(self, XFocusReason_Other);
}

/* ---- 待激活焦点靶登记表（批2 fix-verify#0 2026-11-06） ----
 * Qt QWidget::setFocus 在窗口未激活时**不**移全局焦点、**不**激活窗口，
 * 仅 else 分支 `f->d_func()->updateFocusChild()` 把焦点诉求记在窗口链上
 * （qwidget.cpp:6668-6670），窗口激活后由激活路径兑现。X 侧以
 * (顶层控件 → 待激活焦点靶) 登记表承载该诉求：闸内登记，窗口激活上报
 * 路径（XWindow_reportWindowStateChanged）兑现。 */
typedef struct XWidgetPendingFocus
{
    XWidget* top;                   /**< 待激活的顶层控件（键）。 */
    XWidget* target;                /**< 焦点靶（最深层焦点代理）。 */
    XFocusReason reason;            /**< 焦点原因（兑现时回放）。 */
    struct XWidgetPendingFocus* next;
} XWidgetPendingFocus;
static XWidgetPendingFocus* g_xwidgetPendingFocus = NULL;

/** @brief 摘除 widget 名下全部待激活焦点靶（top 或 target 命中即摘）。 */
static void xwidget_pendingFocusRemove(XWidget* widget)
{
    XWidgetPendingFocus** p = &g_xwidgetPendingFocus;
    if (!widget) return;
    while (*p) {
        XWidgetPendingFocus* node = *p;
        if (node->top == widget || node->target == widget) {
            *p = node->next;
            XFree_System(node);
            continue;
        }
        p = &node->next;
    }
}

/** @brief 登记待激活焦点靶（每窗口单靶，Qt focus_child 同为单槽）。 */
static void xwidget_pendingFocusRegister(XWidget* top, XWidget* target,
                                         XFocusReason reason)
{
    XWidgetPendingFocus* node;
    if (!top || !target) return;
    xwidget_pendingFocusRemove(top);
    node = (XWidgetPendingFocus*)XMalloc_System(sizeof(XWidgetPendingFocus));
    if (!node) return;
    node->top = top;
    node->target = target;
    node->reason = reason;
    node->next = g_xwidgetPendingFocus;
    g_xwidgetPendingFocus = node;
}

/** @brief 窗口激活上报路径兑现其待激活焦点靶（摘账后回放 setFocus）。
 *  @details 靶资格（enabled/未禁用）由 XWidget_setFocus_2 入口守卫复验，
 *           不在此重复；无登记或平台窗口不匹配为 no-op。 */
void XWidget_pendingFocusRedeem(XWindow* window)
{
    XWidgetPendingFocus** p = &g_xwidgetPendingFocus;
    if (!window) return;
    while (*p) {
        XWidgetPendingFocus* node = *p;
        if ((XWindow*)node->top->m_windowHandle == window) {
            XWidget* target = node->target;
            XFocusReason reason = node->reason;
            *p = node->next;
            XFree_System(node);
            XWidget_setFocus_2(target, reason);
            return;
        }
        p = &node->next;
    }
}

void XWidget_setFocus_2(XWidget* self, XFocusReason reason)
{
#if XWINDOWEVENT_ON
    XFocusEvent event;
#endif /* XWINDOWEVENT_ON */
    XWidget* top;
    XWidget* focusTarget;
    if (!self) return;
    if (!self->m_enabled ||
        XWidget_attrTest(&self->m_attributes, XWidgetAttribute_Disabled) ||
        XWidget_attrTest(&self->m_attributes, XWidgetAttribute_ForceDisabled))
        return;
    /* 对标 QWidget::setFocus：焦点真正落在最深层焦点代理上。 */
    focusTarget = XWidget_deepestFocusProxy(self);
    if (!focusTarget) focusTarget = self;
    if (!focusTarget->m_enabled ||
        XWidget_attrTest(&focusTarget->m_attributes, XWidgetAttribute_Disabled) ||
        XWidget_attrTest(&focusTarget->m_attributes, XWidgetAttribute_ForceDisabled))
        return;
    top = self->m_isWindow ? (XWidget*)self : XWidget_topLevel(self);
    if (!top) return;
    /* 【批2 fix-verify#0 2026-11-06】删除 requestActivate：Qt setFocus
     * **从不**激活窗口（qwidget.cpp:6576-6673 主流程无 requestActivate，
     * 未激活窗口走 else 分支只 updateFocusChild 记焦点诉求，6668-6670；
     * 激活是 activateWindow 的职责）。此前本处先 requestActivate 抢激
     * 活——与下方闸自述的「不抢」语义直接矛盾。 */
    if (g_focusWidget == focusTarget) return;
    /* 对标 Qt 6.8（qwidget.cpp:6572/6625-6627）：窗口未激活时 Qt **不**
     * 激活窗口、只记下待激活焦点（窗口激活时才真正移焦）——避免抢走用户
     * 当前窗口的焦点。本实现此前主动 requestActivate 且无条件改写全局
     * 焦点 → 抢焦点。此处仅当**本窗口有真实平台窗口且未激活**、且全局
     * 焦点归属别的窗口时才不改写 g_focusWidget（保留原焦点）。无平台窗
     * 口的无头场景（apitest/键盘回归）不设闸——全局焦点唯一，跨顶层切
     * 换是唯一可观测语义。 */
    if (g_focusWidget &&
        XWidget_topLevel(g_focusWidget) != top &&
        top->m_windowHandle &&
        !XWindow_isActive((XWindow*)top->m_windowHandle)) {
        /* 【批2 fix-verify#0 2026-11-06】本窗口未激活且焦点在别的窗口：
         * 不抢焦点，也**不丢请求**——登记待激活焦点靶（对标 Qt
         * focus_child：else 分支 updateFocusChild，
         * qwidget.cpp:6668-6670），窗口激活上报路径兑现
         * （XWindow_reportWindowStateChanged →
         * XWidget_pendingFocusRedeem）。此前闸内直接 return 丢弃请求
         * 本体，承诺的「平台激活回调接管」机制不存在——真语义错。 */
        xwidget_pendingFocusRegister(top, focusTarget, reason);
        return;
    }
    if (g_focusWidget) {
        XWidget* oldFocus = g_focusWidget;
        XWidget_clearFocusBase(oldFocus, reason);
        /* 复合控件容器补 update（失焦侧）：焦点事件只投最深层焦点
         * 代理（持焦子控件，如 XSpinBox 内嵌编辑框），自绘聚焦环的
         * 宿主容器（XWidget_setFocusProxy 注册方）拿不到任何事件、
         * 画布无重绘时机，失焦后旧聚焦环残留。沿焦点代理注册表找
         * 出代理链终点==旧焦点靶的宿主补 update，把 HasFocus 位的
         * 变化落到画布（XSpinBox 聚焦三段修复之 c）。 */
        {
            XFocusProxyEntry* entry;
            for (entry = g_focusProxyEntries; entry; entry = entry->next)
                if (XWidget_deepestFocusProxy(entry->owner) == oldFocus &&
                    !XWidget_attrTest(&entry->owner->m_attributes,
                                      XWidgetAttribute_FocusOwnerQuiet))
                    XWidget_update(entry->owner);
        }
    }
    g_focusWidget = focusTarget;
#if XAPPLICATION_ON && XGUIAPPLICATION_ON
    XApplication_setFocusWidget(focusTarget);
#endif /* XAPPLICATION_ON */
#if XWINDOWEVENT_ON
    XFocusEvent_init(&event, XEVENT_TYPE_FOCUS_IN, reason);
    /* 〔2026-11-21 对齐 Qt〕见 XWidget_clearFocusBase 的 FOCUS_OUT 说明：
     * 焦点事件必须经 `XWidget_sendEvent`，让事件过滤器先看到（Qt 的
     * QCoreApplication::notify 次序）。此前直投 `XWidget_event_base` ⇒
     * XDateTimeEdit 过滤器里的 FOCUS_IN 分支（全选+弹数字键盘）是死代码。 */
    XWidget_sendEvent(focusTarget, (XEvent*)&event);
    XClassDeinit(&event);
#endif /* XWINDOWEVENT_ON */
    /* 复合控件容器补 update（持焦侧）：同失焦侧口径——焦点靶是代理
     * 子控件时宿主容器画布同步重绘，聚焦环得以画出。FocusOwnerQuiet
     * 宿主（滚区/条目视图族，paintEvent 不读 HasFocus）跳过：焦点视觉
     * 由当前格高亮等子矩形路径自管，整件补 update 是纯浪费。 */
    {
        XFocusProxyEntry* entry;
        for (entry = g_focusProxyEntries; entry; entry = entry->next)
            if (XWidget_deepestFocusProxy(entry->owner) == focusTarget &&
                !XWidget_attrTest(&entry->owner->m_attributes,
                                  XWidgetAttribute_FocusOwnerQuiet))
                XWidget_update(entry->owner);
    }
}

void XWidget_clearFocus(XWidget* self)
{
    XWidget* focus;
    if (!self || !XWidget_hasFocus(self)) return;
    focus = XWidget_focusWidget(self);
    if (focus)
        XWidget_clearFocusBase(focus, XFocusReason_Other);
}

XWidget* XWidget_focusProxy(const XWidget* self)
{
    return self ? self->m_focusProxy : NULL;
}

void XWidget_setFocusProxy(XWidget* self, XWidget* proxy)
{
    XWidget* cur;
    bool hadFocus;
    uint32_t guard;
    if (!self) return;
    /* 对标 Qt 6.8（qwidget.cpp:6420）：搬迁判据是「焦点控件**就是本控件**」
     * ——此前本实现用解析到最深代理的 hasFocus（qwidget.cpp 的
     * focusWidget == widget 口径），判据错位：代理链末端持焦时
     * setFocusProxy 会误判为"本控件持焦"并搬迁焦点。 */
    hadFocus = (g_focusWidget == self);
    if (proxy) {
        /* 拒绝形成焦点代理环（对标 QWidget::setFocusProxy 的链检查）。 */
        guard = 0;
        for (cur = proxy; cur && guard < 64u; cur = cur->m_focusProxy, ++guard) {
            if (cur == self) {
                /* 对标 Qt 6.8（qwidget.cpp:6414-6416）：焦点代理成环时
                 * qWarning 提示——X 侧此前静默 return，误用无法从日志发现。 */
                XPrintf("[xgui] XWidget_setFocusProxy: 焦点代理成环，已拒绝"
                        "（owner=%p, proxy=%p）\n", (void*)self, (void*)proxy);
                return;
            }
        }
    }
    XFocusProxy_unregisterOwner(self);
    self->m_focusProxy = proxy;
    if (proxy)
        XFocusProxy_register(self);
    /* Qt 在“焦点控件已经是本控件（或其代理）”时会把焦点移到新代理。 */
    if (hadFocus)
        XWidget_setFocus(self);
}

void XWidget_setTabOrder(XWidget* first, XWidget* second)
{
    XWidget* firstTop;
    XWidget* secondTop;
    XWidget* secondPrev;
    XWidget* secondNext;
    XWidget* firstNext;
    if (!first || !second || first == second) return;
    /* 对标 QWidget::setTabOrder：不接受 NoFocus 控件，且两控件必须同窗。 */
    if (first->m_focusPolicy == XWidgetFocusPolicy_NoFocus ||
        second->m_focusPolicy == XWidgetFocusPolicy_NoFocus)
        return;
    firstTop = XWidget_topLevel(first);
    secondTop = XWidget_topLevel(second);
    if (!firstTop || !secondTop || firstTop != secondTop) return;
    /* C 适配只维护显式 next/prev 单跳链接；未设置的控件仍按文档序导航。
     * 【链卫生 2026-11-05】对标 Qt 6.8（qwidget.cpp:6996-6998）：setTabOrder
     * 把 second 从其原位置**摘出**后插入到 first 之后（"effectively
     * removes the second widget from its focus chain and inserts it after
     * the first widget"）。本适配按等价口径操作单跳 next/prev 对：
     *   ① 摘除 second：其旧邻居互接（second 的旧 prev/next 断开）；
     *   ② 插入到 first 之后：first 的原后继改挂到 second 之后。
     * 此前本实现只写 first->next 与 second->prev，旧链接的另一半不清理
     * → 两次反向调用即成 2 环（Tab 永远在两者间打转、够不到其余控件）。 */
    secondPrev = second->m_focusPrev;
    secondNext = second->m_focusNext;
    /* ① 摘除 second：旧邻居互接。 */
    if (secondPrev && secondPrev->m_focusNext == second)
        secondPrev->m_focusNext = secondNext;
    if (secondNext && secondNext->m_focusPrev == second)
        secondNext->m_focusPrev = secondPrev;
    second->m_focusPrev = NULL;
    second->m_focusNext = NULL;
    /* ② 插入到 first 之后：first 的原后继改挂到 second 之后。 */
    firstNext = first->m_focusNext;
    first->m_focusNext = second;
    second->m_focusPrev = first;
    if (firstNext && firstNext != second) {
        firstNext->m_focusPrev = second;
        second->m_focusNext = firstNext;
    }
}

/** @brief Tab 候选的显示性判据：已显式 show 且未被窗口内显式隐藏链遮蔽。
 * @details 焦点遍历候选按「窗口内可达」口径判定，不要求宿主顶层窗口
 *          生效可见：apitest 无头契约（子控件 show 不建平台窗口、顶层
 *          始终不 show，8a174def 起）下 XWidget_isVisible 的父链生效
 *          可见恒假，按生效可见过滤会使候选集恒空（setTabOrder/
 *          focusNextChild 三条断言的根因）。显式隐藏遮蔽语义保持复扫-3
 *          #40 不回退：StackedLayout 非当前页经 setVisible(false) 置
 *          WState_Hidden，其子控件虽 explicitShow 仍被本判据排除——
 *          Tab 不会落到隐藏页控件上；判据只在「整窗未显/整窗隐藏」
 *          场景放宽（与生俱来不可见性不剥夺窗口内 Tab 可达性），真实
 *          显窗 UI 的候选集与原生效可见口径逐项一致。 */
static bool xwidget_focusChainShown(const XWidget* self)
{
    const XWidget* w;
    if (!self || !self->m_explicitShow) return false;
    /* 沿父链上溯至顶层窗口为止（不含窗口自身）：任一中间祖先带显式
     * 隐藏位即遮蔽整棵子树。顶层自身位不参与——顶层 WState_Hidden 是
     * 「未显窗」的初始态而非窗口内遮蔽（XWidget_init 对无父控件置
     * 位），参与会把无头场景重新排除。 */
    for (w = (const XWidget*)XObject_parent((XObject*)self);
         w && !w->m_isWindow;
         w = (const XWidget*)XObject_parent((XObject*)w)) {
        if (XWidget_attrTest(&w->m_attributes,
                             XWidgetAttribute_WState_Hidden))
            return false;
    }
    return true;
}

/** @brief 判断控件是否可作为 Tab 链中的显式/文档序焦点候选（与收集规则一致）。 */
static bool XWidget_focusChainCandidate(const XWidget* self)
{
    const XObject* parent;
    /* 显示性过滤见 xwidget_focusChainShown（窗口内显式隐藏链遮蔽，
     * 复扫-3 #40 语义：隐藏「按钮演示」页的 m_button 不入候选）。 */
    if (!(self && self->m_enabled &&
          (self->m_focusPolicy & XWidgetFocusPolicy_TabFocus) != 0 &&
          xwidget_focusChainShown(self) && !self->m_isWindow))
        return false;
    /* 复合控件候选资格二选一，停靠点归容器（对标 Qt 单控件语义：
     * QAbstractSpinBoxPrivate::init 的 d->edit->setFocusProxy(q)
     * （qabstractspinbox.cpp:691）令内嵌行编辑与容器合成单停靠点，
     * qapplication.cpp:1996-1998 的 composites 过滤保证 Tab 不在父子
     * 间打转）。XGui 复合容器（XAbstractSpinBox 等）尚未调用
     * XWidget_setFocusProxy，此处在收集端等效收口：直接父控件自身为
     * Tab 候选时子控件不重复入链——XLineEdit_init 补 StrongFocus（复
     * 扫-5 #40）后，页3 SpinBox 的内嵌编辑框不再与容器双停靠，链序
     * [LE,SpinBox,Slider,nav0..nav8] 维持（复扫-5 路0 项4）；NoFocus
     * 容器（页面/groupBox/XChartView）下的独立控件不受影响。父控件
     * 显示性用同一判据（口径一致，避免双判据分叉）。 */
    parent = XObject_parent((XObject*)self);
    if (parent && parent->m_is_widget) {
        const XWidget* pw = (const XWidget*)parent;
        if (pw->m_enabled &&
            (pw->m_focusPolicy & XWidgetFocusPolicy_TabFocus) != 0 &&
            xwidget_focusChainShown(pw) && !pw->m_isWindow)
            return false;
    }
    return true;
}

/** @brief 深度优先收集可 Tab 聚焦子控件（不含顶层自身；顺序即绘制顺序）。 */

static void XWidget_collectTabFocusable(const XWidget* self, XVector* out)
{
    const XVector* children;
    size_t n;
    size_t i;
    if (!self || !out) return;
    if (XWidget_focusChainCandidate(self)) {
        XWidget* w = (XWidget*)self;
        XVector_push_back_1_base(out, &w);
    }
    children = XObject_children((XObject*)self);
    n = children ? XVector_size_base((const XContainer*)children) : 0;
    for (i = 0; i < n; ++i) {
        XObject* child = *(XObject**)XVector_at_base(children, (int64_t)i);
        if (child && child->m_is_widget)
            XWidget_collectTabFocusable((const XWidget*)child, out);
    }
}

/** @brief w 是否位于 root 子树内（沿父链上溯判定）。 */
static bool XWidget_focusInSubtree(const XWidget* root, const XWidget* w)
{
    const XObject* cur;
    if (!root || !w) return false;
    for (cur = (const XObject*)w; cur;
         cur = XObject_parent((XObject*)cur)) {
        if (cur == (const XObject*)root)
            return true;
    }
    return false;
}

/** @brief 焦点链候选收集根：模态围栏（对标 Qt 模态期间的候选裁剪）。
 * @details Qt 中模态对话框是独立原生顶层（QApplication::activeModalWidget
 *          / QGuiApplicationPrivate::isWindowBlocked），focusNextPrevChild
 *          以所在顶层为收集界，候选天然不越出对话框。本框架子控件形态
 *          对话框（XFileDialog/XInputDialog/QColorDialog，flags 无 Window
 *          位）与背景页同住主窗顶层——窗口级遍历从主窗顶层收集候选，
 *          Tab 链把背景页签一并收进来：模态 exec 期间 Tab×N 焦点逃逸出
 *          对话框落到背景页签上（stab2_tab10），Esc/Return 随焦点丢失而
 *          失效（键盘关闭通道丢失）。围栏：应用模态控件在册且其顶层就是
 *          本次遍历的顶层时，候选集收缩到模态控件子树内；模态宿主窗以
 *          外的顶层（如组合框 Popup 弹层，模态门既有豁免口径）不裁剪，
 *          弹层自身 Tab 行为不变；无模态时返回 top，与既有行为逐项一致。 */
static XWidget* XWidget_focusChainRoot(XWidget* top)
{
    XWidget* modal = XWidget_applicationModalWidget();
    XWidget* modalTop;
    if (!modal || !top)
        return top;
    modalTop = modal->m_isWindow ? modal : XWidget_topLevel(modal);
    if (modalTop != top)
        return top;
    return modal;
}

/** @brief 计算焦点链下一个/上一个目标（不改焦点；优先显式 Tab 链，其次文档序）。 */
static XWidget* XWidget_focusChainTarget(XWidget* self, bool forward)
{
    XWidget* top;
    XWidget* root;
    XWidget* linked;
    XVector* list;
    size_t n;
    size_t i;
    size_t cur;
    XWidget* target;
    if (!self) return NULL;
    top = self->m_isWindow ? (XWidget*)self : XWidget_topLevel(self);
    if (!top) return NULL;
    /* 模态围栏：候选收集与显式链资格都以 root 为界（top=无模态时的退化）。 */
    root = XWidget_focusChainRoot(top);
    /* 1. 显式 setTabOrder 链：同窗、仍在围栏子树内且可聚焦候选时优先。 */
    linked = forward ? self->m_focusNext : self->m_focusPrev;
    if (linked && linked != self &&
        XWidget_topLevel(linked) == top &&
        (root == top || XWidget_focusInSubtree(root, linked)) &&
        XWidget_focusChainCandidate(linked))
        return linked;
    /* 2. 未设置显式链（或显式链失效）时退回文档顺序。起点控件在围栏外
     *    （背景页残留焦点收到 Tab）时不入候选集，走下方退化起点直接落进
     *    围栏子树首个候选——焦点被拉回对话框，等价 Qt 模态期间遍历不出
     *    activeModalWidget 的语义。 */
    list = XVector_create(sizeof(XWidget*));
    if (!list) return NULL;
    XWidget_collectTabFocusable((const XWidget*)root, list);
    n = XVector_size_base((const XContainer*)list);
    if (n == 0) {
        XClassDelete((XClass*)list);
        return NULL;
    }
    cur = n; /* 未找到当前控件时从头/尾开始。 */
    for (i = 0; i < n; ++i) {
        if (XVector_At_Base(list, (int64_t)i, XWidget*) == self) {
            cur = i;
            break;
        }
    }
    if (cur == n) {
        /* 对标 Qt 焦点锚定：接收 Tab 的控件自身不是候选（如行编辑的
         * 内嵌编辑器）时，以最近的可聚焦祖先为锚续链——此前直接从头
         * 取候选，Tab 从文本控件出发会落回文档序首控件（复扫-3 #40），
         * 焦点链在文本控件处断岛。 */
        XWidget* anc = XWidget_parentWidget(self);
        while (anc && cur == n) {
            for (i = 0; i < n; ++i) {
                if (XVector_At_Base(list, (int64_t)i, XWidget*) == anc) {
                    cur = i;
                    break;
                }
            }
            if (cur == n)
                anc = XWidget_parentWidget(anc);
        }
    }
    target = NULL;
    for (i = 0; i < n; ++i) {
        size_t idx;
        /* 当前接收控件不在候选集（如 NoFocus 顶层接收首个 Tab）时的
         * 退化起点：forward 从 0、backward 从 n-1（对标 Qt
         * focusNextPrevChild_helper 的 f=toplevel 回退：从起点控件沿链
         * 推进，首个候选即目标）。此前 (cur+1+i)%n 在 cur=n 时从 1
         * 起跳，文档序首个可聚焦控件被跳过。 */
        if (cur == n)
            idx = forward ? i : (n - 1 - i);
        else
            idx = forward ? (cur + 1 + i) % n : (cur + n - 1 - i) % n;
        {
            XWidget* candidate = XVector_At_Base(list, (int64_t)idx, XWidget*);
            if (candidate == self) continue;
            target = candidate;
            break;
        }
    }
    XClassDelete((XClass*)list);
    return target;
}

/** @brief 焦点前进/后退公共实现：优先显式 Tab 链，其次按文档序取候选。 */
static bool XWidget_focusStep(XWidget* self, bool forward)
{
    XWidget* target = XWidget_focusChainTarget(self, forward);
    if (target)
        /* 【批3 fix-verify#12 2026-11-06】Tab 遍历命中目标携带
         * TabFocusReason/BacktabFocusReason（Qt
         * QWidget::focusNextPrevChild，qwidget.cpp:6832-6841：
         * `reason = next ? Qt::TabFocusReason : Qt::BacktabFocusReason`
         * 经 setFocus(reason) 透传到 FocusEvent.reason）——此前固定
         * XFocusReason_Other，FocusEvent.reason 可观测差异丢失。 */
        XWidget_setFocus_2(target, forward ? XFocusReason_Tab
                                           : XFocusReason_Backtab);
    return target != NULL;
}

/** @brief 窗口级 Tab 焦点遍历入口（对标 QWidget::focusNextPrevChild，
 *         qwidget.cpp:6816）。
 * @details Qt 语义：子控件把遍历决定权沿父链上交所在顶层窗口——"only
 *          the window that contains the child widgets decides where to
 *          redirect focus"；窗口级以当前焦点控件为起点、无焦点控件时
 *          回退以顶层自身为起点（focusNextPrevChild_helper：
 *          f = toplevel->focusWidget() 不到时 f = toplevel），因此初始
 *          无任何子控件持有焦点时首个 Tab 也能落入文档序首个候选。
 *          此前 Tab 遍历以「接收键事件的控件自身 focusPolicy & TabFocus」
 *          为门槛（问题 #3：初始无焦点且顶层为 NoFocus，遍历永不启动）。 */
static bool xwidget_focusNextPrevChild(XWidget* self, bool next)
{
    XWidget* top;
    if (!self) return false;
    if (!self->m_isWindow) {
        top = XWidget_topLevel(self);
        if (top && top != self)
            /* 【批3 fix-verify#13 2026-11-06】上交段经虚表分派：
             * Qt `p->focusNextPrevChild(next)` 是 virtual 调用
             * （qwidget.cpp:6816-6821），顶层窗口子类覆写
             * EXWidget_FocusNextPrevChild 可接管遍历顺序。此前直呼
             * 静态 xwidget_focusNextPrevChild(top,...) → 顶层覆写在
             * 子控件发起的 Tab/上交路径失效。 */
            return XWidget_focusNextPrevChild_base(top, next);
    }
    /* 优先从当前焦点控件推进；g_focusWidget 不在本窗口时以顶层为起点。 */
    if (g_focusWidget && XWidget_topLevel(g_focusWidget) == self)
        return XWidget_focusStep(g_focusWidget, next);
    return XWidget_focusStep(self, next);
}

/** @brief FocusNextPrevChild 虚槽默认实现（对标 QWidget::focusNextPrevChild
 *         的基类实现：把遍历决定权上交所在顶层窗口）。
 * @details 子类覆写本槽即可接管焦点遍历顺序（Qt 侧 QLabel/QMenu/
 *          QDateTimeEdit/QAbstractItemView 均覆写）。本实现沿用文件内
 *          既有的窗口级遍历逻辑（xwidget_focusNextPrevChild）。 */
static bool xwidget_focusNextPrevChild_default(XWidget* self, bool next)
{
    return xwidget_focusNextPrevChild(self, next);
}

/** @brief FocusNextPrevChild 虚槽分派入口（对标 protected
 *         QWidget::focusNextPrevChild 的调用形态）。
 * @details 经对象虚表分派到 EXWidget_FocusNextPrevChild 槽位；未绑定
 *          虚表或槽位为空时回落基类默认实现。 */
bool XWidget_focusNextPrevChild_base(XWidget* self, bool next)
{
    if (!self) return false;
    if (((const XClass*)self)->m_vtable) {
        bool (*slot)(XWidget*, bool) =
            XClassGetVirtualFunc((XWidget*)self, EXWidget_FocusNextPrevChild,
                                 bool(*)(XWidget*, bool));
        if (slot) return slot(self, next);
    }
    return xwidget_focusNextPrevChild_default(self, next);
}

XWidget* XWidget_nextInFocusChain(const XWidget* self)
{
    return XWidget_focusChainTarget((XWidget*)self, true);
}

XWidget* XWidget_previousInFocusChain(const XWidget* self)
{
    return XWidget_focusChainTarget((XWidget*)self, false);
}

bool XWidget_focusNextChild(XWidget* self)
{
    /* 对标 Qt：focusNextChild() 是 focusNextPrevChild(true) 的 inline
     * 包装（qwidget.h:728）——遍历决定权上交所在顶层窗口后，以**窗口
     * 当前焦点控件**为起点续链（qwidget.cpp:6816-6820 +
     * qapplication.cpp:1975-1977），而非以调用者为起点。 */
    return XWidget_focusNextPrevChild_base(self, true);
}

bool XWidget_focusPreviousChild(XWidget* self)
{
    /* 对标 Qt：focusPreviousChild() 是 focusNextPrevChild(false) 的
     * inline 包装（qwidget.h:729），同上以窗口当前焦点控件为起点。 */
    return XWidget_focusNextPrevChild_base(self, false);
}

/* ==================== 跟踪/拖放/菜单/方向（对标 QWidget） ==================== */

bool XWidget_hasMouseTracking(const XWidget* self)
{
    return self ? (self->m_mouseTracking ||
                   XWidget_attrTest(&self->m_attributes,
                                    XWidgetAttribute_MouseTracking)) : false;
}

bool XWidget_underMouse(const XWidget* self)
{
    return self ? XWidget_attrTest(&self->m_attributes,
                                   XWidgetAttribute_UnderMouse) : false;
}

void XWidget_setMouseTracking(XWidget* self, bool enable)
{
    if (!self) return;
    self->m_mouseTracking = enable ? 1 : 0;
    XWidget_attrSet(&self->m_attributes, XWidgetAttribute_MouseTracking, enable);
    /* 对标 Qt 6.8（qwidget.cpp:11455-11462）：置位后派发
     * MouseTrackingChange（XEVENT_TYPE_MOUSE_TRACKING_CHANGE，
     * XEventType.h:98 已定义却全库零派发点）。 */
    {
        XEvent event;
        XEvent_init(&event, XEVENT_TYPE_MOUSE_TRACKING_CHANGE);
        XWidget_sendEvent(self, &event);
    }
}

bool XWidget_hasTabletTracking(const XWidget* self)
{
    return self ? (self->m_tabletTracking != 0) : false;
}

void XWidget_setTabletTracking(XWidget* self, bool enable)
{
    if (!self) return;
    self->m_tabletTracking = enable ? 1 : 0;
    /* 对标 Qt 6.8（qwidget.cpp:11455-11462）：置位后派发
     * TabletTrackingChange（XEVENT_TYPE_TABLET_TRACKING_CHANGE，
     * XEventType.h:230 已定义却全库零派发点）。 */
    {
        XEvent event;
        XEvent_init(&event, XEVENT_TYPE_TABLET_TRACKING_CHANGE);
        XWidget_sendEvent(self, &event);
    }
}

bool XWidget_acceptDrops(const XWidget* self)
{
    /* 对标 Qt 6.8：acceptDrops()==testAttribute(WA_AcceptDrops)，
     * 与属性位同源（XWidget_setAttribute 同步便捷字段）。 */
    return XWidget_testAttribute(self, XWidgetAttribute_AcceptDrops);
}

void XWidget_setAcceptDrops(XWidget* self, bool enable)
{
    /* 对标 Qt 6.8（qwidget.cpp：setAcceptDrops 即
     * setAttribute(WA_AcceptDrops)）：统一走属性位入口，
     * 经 XWidget_setAttribute 同步 m_acceptDrops 便捷字段。 */
    XWidget_setAttribute(self, XWidgetAttribute_AcceptDrops, enable);
    /* 对标 Qt 6.8（qwidget.cpp:11397-11413）：置位后派发
     * AcceptDropsChange（XEVENT_TYPE_ACCEPT_DROPS_CHANGE，
     * XEventType.h:145 已定义却全库零派发点）。 */
    {
        XEvent event;
        XEvent_init(&event, XEVENT_TYPE_ACCEPT_DROPS_CHANGE);
        XWidget_sendEvent(self, &event);
    }
}

void XWidget_setApplicationModalWidget(XWidget* widget)
{
    g_applicationModalWidget = widget;
}

XWidget* XWidget_applicationModalWidget(void)
{
    return g_applicationModalWidget;
}

void XWidget_grabMouse(XWidget* self)
{
    XWidget* top;
    if (!self || !self->m_visible) return;
    top = XWidget_topLevel(self);
    if (!top) return;
    g_mouseGrabWidget = self;
}

void XWidget_grabMouse_2(XWidget* self, const XCursor* cursor)
{
    XWidget* top;
    if (!self || !self->m_visible) return;
    top = XWidget_topLevel(self);
    if (!top) return;
    g_mouseGrabWidget = self;
    /* 对标 QWidget 的带光标 grabMouse 重载（qwidget.h:444）：抓取期间
     * 套用指定光标（嵌入式拖拽期换光标的常用路径）。
     * 【批2 new-code#5 2026-11-06】抓取前保存控件自有光标（含 SetCursor
     * 属性位）——此前 XWidget_setCursor 直接覆写 m_cursor + SetCursor 位
     * （摧毁抓取前值），releaseMouse 走 unsetCursor 回落父链，控件抓取
     * 前自有光标不可恢复，头注释承诺语义做不到。Qt 以应用级 override
     * 光标栈等价实现（qwidget.cpp:12752-12769：套用 setOverrideCursor、
     * 释放 restoreOverrideCursor，控件光标不动）。同控件持抓中换光标
     * 不重存（保存槽仍持抓取前值）。 */
    if (cursor) {
        if (g_mouseGrabCursor != self) {
            g_mouseGrabHadCursor =
                XWidget_attrTest(&self->m_attributes,
                                 XWidgetAttribute_SetCursor);
            if (g_mouseGrabSavedCursor) {
                XClassDelete((XClass*)g_mouseGrabSavedCursor);
                g_mouseGrabSavedCursor = NULL;
            }
            if (g_mouseGrabHadCursor && self->m_cursor) {
                g_mouseGrabSavedCursor =
                    XCursor_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
                if (g_mouseGrabSavedCursor)
                    XClassCopy(g_mouseGrabSavedCursor, self->m_cursor);
            }
        }
        XWidget_setCursor(self, cursor);
        g_mouseGrabCursor = self;
    }
}

void XWidget_releaseMouse(XWidget* self)
{
    if (self && g_mouseGrabWidget == self) {
        g_mouseGrabWidget = NULL;
        /* 抓取期光标复位：【批2 new-code#5 2026-11-06】按抓取前保存值
         * 还原（含 SetCursor 属性位）——有自有光标经 setCursor 深拷回
         * （事件/平台生效路径同新设）；无自有光标 unsetCursor 回落父链
         * /默认箭头。此前一律 unsetCursor → 抓取前自有光标丢失。 */
        if (g_mouseGrabCursor == self) {
            g_mouseGrabCursor = NULL;
            if (g_mouseGrabSavedCursor) {
                XCursor* saved = g_mouseGrabSavedCursor;
                g_mouseGrabSavedCursor = NULL;
                XWidget_setCursor(self, saved);
                XClassDelete((XClass*)saved);
            } else {
                XWidget_unsetCursor(self);
            }
            g_mouseGrabHadCursor = false;
        }
    }
}

void XWidget_grabMouseWindowScope(XWidget* self)
{
    XWidget* top;
    if (!self || !self->m_visible) return;
    top = XWidget_topLevel(self);
    if (!top) return;
    g_mouseGrabWindowScopeWidget = self;
}

void XWidget_releaseMouseWindowScope(XWidget* self)
{
    /* 与 releaseMouse 同纪律：仅当前抓取者匹配时清位（后抓者不被前抓者
       误放；控件级抓取与窗口域抓取是两本独立账，互不清对方）。 */
    if (self && g_mouseGrabWindowScopeWidget == self)
        g_mouseGrabWindowScopeWidget = NULL;
}

XWidget* XWidget_mouseGrabberWindowScope(void)
{
    return g_mouseGrabWindowScopeWidget;
}

XWidget* XWidget_mouseGrabber(void)
{
    return g_mouseGrabWidget;
}

void XWidget_setTouchMouseSynthesisEnabled(bool on)
{
    /* 对标 Qt AA_SynthesizeMouseForUnhandledTouchEvents（Qt 6 默认开启）：
       框架级开关，切换只影响其后开始的触摸序列，正在进行的序列不受影响。 */
    g_touchMouseSynthEnabled = on;
}

bool XWidget_touchMouseSynthesisEnabled(void)
{
    return g_touchMouseSynthEnabled;
}

void XWidget_grabKeyboard(XWidget* self)
{
    if (!self || !self->m_visible) return;
    g_keyboardGrabWidget = self;
}

void XWidget_releaseKeyboard(XWidget* self)
{
    if (self && g_keyboardGrabWidget == self)
        g_keyboardGrabWidget = NULL;
}

XWidget* XWidget_keyboardGrabber(void)
{
    return g_keyboardGrabWidget;
}

/* ==================== 快捷键（grabShortcut 族，对标 QWidget） ==================== */

/**
 * @brief      在 self 的直接子对象里按 id 找 grabShortcut 的登记件（内部）。
 * @details    登记件就是 grabShortcut 创建的 XShortcut 子对象
 *             （XShortcut_create_3 的 parent = self）。id 来自 XShortcut
 *             的进程内单调递减分配器（全局唯一），故按 id 命中不会认错
 *             对象；只扫**直接子对象**（嵌套控件的快捷键归各自 owner，
 *             对标 QShortcutMap::removeShortcut 的 owner 过滤）。
 * @param      self 目标控件；可为 NULL。
 * @param      id 待查 id；0 直接返回 NULL（XShortcut_sequenceId 的
 *             0 = 未分配）。
 * @return     命中的 XShortcut 借用指针；未命中返回 NULL。调用方不得释放。
 */
static XShortcut* xwidget_grabbedShortcutById(const XWidget* self, int id)
{
    const XVector* children;
    size_t i;
    size_t n;
    if (!self || id == 0) return NULL;
    children = XObject_children((const XObject*)self);
    if (!children) return NULL;
    n = XVector_size_base((const XContainer*)children);
    for (i = 0; i < n; ++i) {
        XObject* child = *(XObject**)XVector_at_base(children, (int64_t)i);
        if (!child) continue;
        if (!XObject_isA_class(child, XShortcut_class_init())) continue;
        if (XShortcut_id((const XShortcut*)child) == id)
            return (XShortcut*)child;
    }
    return NULL;
}

/**
 * @brief      grabShortcut 登记件的激活槽：向所属控件投递快捷键事件（内部）。
 * @details    对标 QShortcutMap::dispatchEvent 的
 *             `QCoreApplication::sendEvent(next->owner, &QShortcutEvent(...))`
 *             （qshortcutmap.cpp:560-607）。本库没有 QShortcutEvent 载荷
 *             类型，按「复用既有 XKeyEvent」口径投递 **type ==
 *             XEVENT_TYPE_SHORTCUT** 的 XKeyEvent（键码/修饰位 = 首组
 *             组合）；差异已在 XWidget_grabShortcut 头注释登记。
 *             activated 与 activatedAmbiguously 共用本槽。**歧义派发是
 *             真实行为差异**：XShortcut_activate_2 在歧义时向 registry 内
 *             每个命中登记件发 activatedAmbiguously
 *             （Src/XGui/Widget/XShortcut.c:695-723，歧义分支 709-721），
 *             故本槽**每次按键给每个所属控件各投一条**（集合广播）；
 *             Qt 的 QShortcutMap::dispatchEvent 只向 next->owner 发一条并按
 *             ambigCount 轮转（qshortcutmap.cpp:560-607、575-587、
 *             605-606）。轮转单发须改 XShortcut 派发口径（专项）。
 * @param      sender 发送信号的 XShortcut（connect_2 的首参 = 发送者）。
 * @param      args 信号实参（空参，不使用）。
 * @return     无返回值。
 */
static void xwidget_grabbedShortcutActivated(XObject* sender, XVarList* args)
{
    XShortcut* shortcut = (XShortcut*)sender;
    XObject* owner;
    const XKeySequence* sequence;
    XKeyEvent event;
    (void)args;
    if (!shortcut) return;
    /* 所属控件即创建时的 parent（XShortcut_parentWidget 返回借用指针）。 */
    owner = XShortcut_parentWidget(shortcut);
    if (!owner || !owner->m_is_widget) return;
    sequence = XShortcut_keySequence(shortcut);
    if (!sequence || XKeySequence_isEmpty(sequence)) return;
    XKeyEvent_init(&event, XEVENT_TYPE_SHORTCUT,
                   sequence->combos[0].key, sequence->combos[0].modifiers);
    /* 经 XWidget_sendEvent 投递：先跑事件过滤器，再进 VXWidget_event
     * （与框架内部事件同一条投递口径；Qt 的 sendEvent 同样先过过滤器）。 */
    XWidget_sendEvent((XWidget*)owner, (XEvent*)&event);
    XClassDeinit((XClass*)&event); /* 栈上事件：无堆资源，走基类清理。 */
}

int XWidget_grabShortcut(XWidget* self, const XKeySequence* key, int context)
{
    XShortcut* shortcut;
    XConnection* activatedConnection;
    XConnection* ambiguousConnection;
    int id;
    if (!self || !key || XKeySequence_isEmpty(key))
        return 0; /* 对标 qwidget.cpp:11899-11900 `if (key.isEmpty()) return 0;` */
    /* context 取值见 XShortcutContext（0..3）；越界按缺省 WindowShortcut
     * （Qt 的缺省形参同值；XShortcut 的 m_context 只有 2 位，必须先夹取）。 */
    if (context < (int)XShortcutContext_WidgetShortcut ||
        context > (int)XShortcutContext_WidgetWithChildrenShortcut)
        context = (int)XShortcutContext_WindowShortcut;
    /* 复用既有全局快捷键注册表：create 即登记（XShortcut_register），
     * parent = self 使上下文过滤以本控件为锚（xshortcut_accepts）。
     * Qt 侧 grabShortcut 先置 Qt::WA_GrabbedShortcut（qwidget.cpp:11901），
     * 让 ~QWidget 据此从 shortcutMap 统一摘除本 owner 的条目；本库以
     * 「XShortcut 是本控件的子对象」达成同一清理效果（XObject 析构删子树
     * → XShortcut 析构自动注销），故不另设属性位。 */
    shortcut = XShortcut_create_3(key, (XObject*)self);
    if (!shortcut) return 0;
    XShortcut_setContext(shortcut, (XShortcutContext)context);
    /* 激活 → 向 owner 投递快捷键事件。歧义两路都接（Qt 对每个适用 owner
     * 都发 QShortcutEvent，只是另带 ambiguous 位）。 */
    activatedConnection = XObject_connect_2(
        (XObject*)shortcut,
        (size_t)XShortcut_activated_signal(NULL),
        xwidget_grabbedShortcutActivated);
    ambiguousConnection = XObject_connect_2(
        (XObject*)shortcut,
        (size_t)XShortcut_activatedAmbiguously_signal(NULL),
        xwidget_grabbedShortcutActivated);
    id = XShortcut_id(shortcut);
    if (!activatedConnection || !ambiguousConnection || id == 0) {
        /* fail-closed：事件通道/ id 任一没建立起来，登记件无法按 Qt 语义
         * 工作 ⇒ 销毁（析构自动从全局注册表注销）并报失败。 */
        XClassDelete((XClass*)shortcut);
        return 0;
    }
    return id;
}

void XWidget_releaseShortcut(XWidget* self, int id)
{
    XShortcut* shortcut;
    if (!self || id == 0) return; /* 对标 qwidget.cpp:11923 `if (id)`。 */
    shortcut = xwidget_grabbedShortcutById(self, id);
    if (!shortcut) return; /* 未知 id：忽略（Qt 的 removeShortcut 无此表项）。 */
    /* 销毁即从全局注册表注销（VX_shortcut_deinit → XShortcut_unregister），
     * 此后按键路径不再命中该序列。 */
    XClassDelete((XClass*)shortcut);
}

void XWidget_setShortcutEnabled(XWidget* self, int id, bool enabled)
{
    XShortcut* shortcut;
    if (!self || id == 0) return;
    shortcut = xwidget_grabbedShortcutById(self, id);
    if (shortcut)
        XShortcut_setEnabled(shortcut, enabled);
}

void XWidget_setShortcutAutoRepeat(XWidget* self, int id, bool on)
{
    XShortcut* shortcut;
    if (!self || id == 0) return;
    shortcut = xwidget_grabbedShortcutById(self, id);
    if (shortcut)
        XShortcut_setAutoRepeat(shortcut, on);
}

XWidgetContextMenuPolicy XWidget_contextMenuPolicy(const XWidget* self)
{
    return self ? (XWidgetContextMenuPolicy)self->m_contextMenuPolicy
                : XWidgetContextMenuPolicy_NoContextMenu;
}

void XWidget_setContextMenuPolicy(XWidget* self,
                                  XWidgetContextMenuPolicy policy)
{
    if (!self) return;
    self->m_contextMenuPolicy = (uint32_t)policy;
}

/** @brief 向未显式指定方向的非窗口子控件传播布局方向。 */
static void XWidget_propagateLayoutDirection(XWidget* self,
                                             XWidgetLayoutDirection direction)
{
    const XVector* children;
    size_t n;
    size_t i;
    if (!self) return;
    children = XObject_children((XObject*)self);
    n = children ? XVector_size_base((const XContainer*)children) : 0;
    for (i = 0; i < n; ++i) {
        XObject* child = *(XObject**)XVector_at_base(children, (int64_t)i);
        XWidget* widget;
        XEvent event;
        if (!child || !child->m_is_widget) continue;
        widget = (XWidget*)child;
        if (widget->m_isWindow ||
            XWidget_attrTest(&widget->m_attributes,
                             XWidgetAttribute_SetLayoutDirection))
            continue;
        if (widget->m_layoutDirection != (uint32_t)direction) {
            widget->m_layoutDirection = (uint32_t)direction;
            XWidget_attrSet(&widget->m_attributes,
                            XWidgetAttribute_RightToLeft,
                            direction == XWidgetLayoutDirection_RightToLeft);
            XEvent_init(&event, XEVENT_TYPE_LAYOUT_DIRECTION_CHANGE);
            XWidget_event_base(widget, &event);
            XWidget_update(widget);
        }
        XWidget_propagateLayoutDirection(widget, direction);
    }
}

XLayout* XWidget_layout(const XWidget* self)
{
#if XLAYOUT_ON
    return self ? self->m_layout : NULL;
#else
    (void)self;
    return NULL;
#endif /* XLAYOUT_ON */
}

const XLayout* XWidget_layout_const(const XWidget* self)
{
#if XLAYOUT_ON
    /* 只读借用别名（与 XWidget_layout 同一内部指针）：按《获取函数的
     * 所有权契约》带 _const 后缀 = 借用，调用方不得释放。 */
    return self ? (const XLayout*)self->m_layout : NULL;
#else
    (void)self;
    return NULL;
#endif /* XLAYOUT_ON */
}

/* ==================== 手势识别器订阅（对标 QWidget grabGesture） ==================== */

#if XGESTURE_ON
/** @brief 订阅手势识别器（对标 QWidget::grabGesture）。 */
void XWidget_grabGesture(XWidget* self,
                         XGestureRecognizer* recognizer)
{
    if (!self || !recognizer) return;
    /* 一个识别器实例只服务一个控件（识别器内持有目标引用）：已绑定到
     * 其它控件时拒绝订阅，避免事件投错目标（应用需要多处响应同一手势
     * 时创建多个识别器实例）。 */
    {
        XObject* bound = XGestureRecognizer_target(recognizer);
        if (bound && bound != (XObject*)self) return;
    }
    if (!self->m_gestureRecognizers) {
        self->m_gestureRecognizers =
            XVector_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, sizeof(void*), true);
        if (!self->m_gestureRecognizers) return;
    }
    /* 幂等：同一识别器不重复入列。 */
    {
        size_t i;
        size_t n = XVector_size(self->m_gestureRecognizers);
        for (i = 0; i < n; ++i) {
            if (XVector_At_Base(self->m_gestureRecognizers, (int64_t)i,
                                XGestureRecognizer*) == recognizer)
                return;
        }
    }
    {
        void* elem = (void*)recognizer;
        if (!XVector_push_back_1_base(self->m_gestureRecognizers, &elem))
            return;
    }
    XGestureRecognizer_setTarget(recognizer, (XObject*)self);
}

/** @brief 解除手势识别器订阅（对标 QWidget::ungrabGesture）。 */
void XWidget_ungrabGesture(XWidget* self,
                           XGestureRecognizer* recognizer)
{
    size_t i;
    size_t n;
    if (!self || !recognizer || !self->m_gestureRecognizers) return;
    n = XVector_size(self->m_gestureRecognizers);
    for (i = 0; i < n; ++i) {
        if (XVector_At_Base(self->m_gestureRecognizers, (int64_t)i,
                            XGestureRecognizer*) == recognizer) {
            /* 容器按位删除（元素为指针值，无需析构）。 */
            XVector_remove_base(self->m_gestureRecognizers, (int64_t)i, 1);
            if (XGestureRecognizer_target(recognizer) == (XObject*)self)
                XGestureRecognizer_setTarget(recognizer, NULL);
            return;
        }
    }
}

/** @brief 解除本控件的全部手势识别器订阅。 */
void XWidget_clearGestureRecognizers(XWidget* self)
{
    size_t i;
    size_t n;
    if (!self || !self->m_gestureRecognizers) return;
    n = XVector_size(self->m_gestureRecognizers);
    for (i = 0; i < n; ++i) {
        XGestureRecognizer* rec =
            XVector_At_Base(self->m_gestureRecognizers, (int64_t)i,
                            XGestureRecognizer*);
        if (rec && XGestureRecognizer_target(rec) == (XObject*)self)
            XGestureRecognizer_setTarget(rec, NULL);
    }
    XVector_clear_base(self->m_gestureRecognizers);
}
#endif /* XGESTURE_ON */

/* ---- _ref 接管布局登记表（behavior_diff#78 所有权承载 2026-11-05） ----
 * XLayoutItem 仅内嵌 XClass（非完整 XObject：无 m_parent/m_children/
 * m_threadData 字段），XObject_setParent 对布局对象只会在线程亲和守卫处
 * 静默早退（m_threadData 恒 0），且守卫一旦变化即向 XLayout 自有字段
 * 越界写——原实现「l->setParent(this)」的对位是无效且不安全的。所有权
 * 改由本登记表承载：setLayout_ref 登记，控件析构时释放布局并摘账。 */
typedef struct XWidgetOwnedLayout
{
    XWidget* widget;            /**< 接管方控件。 */
    XLayout* layout;            /**< 被接管的布局。 */
    struct XWidgetOwnedLayout* next;
} XWidgetOwnedLayout;
static XWidgetOwnedLayout* g_xwidgetOwnedLayouts = NULL;

/** @brief 摘除 (widget,layout) 登记项（layout 传 NULL 摘 widget 全部项）。 */
static void xwidget_ownedLayoutRemove(XWidget* widget, XLayout* layout)
{
    XWidgetOwnedLayout** p = &g_xwidgetOwnedLayouts;
    while (*p) {
        XWidgetOwnedLayout* node = *p;
        if (node->widget == widget &&
            (!layout || node->layout == layout)) {
            *p = node->next;
            XFree_System(node);
            continue;
        }
        p = &node->next;
    }
}

/** @brief 登记 (widget,layout) 接管关系（幂等，先摘旧项）。 */
static void xwidget_ownedLayoutRegister(XWidget* widget, XLayout* layout)
{
    XWidgetOwnedLayout* node;
    if (!widget || !layout) return;
    xwidget_ownedLayoutRemove(widget, layout);
    node = (XWidgetOwnedLayout*)XMalloc_System(sizeof(XWidgetOwnedLayout));
    if (!node) return;
    node->widget = widget;
    node->layout = layout;
    node->next = g_xwidgetOwnedLayouts;
    g_xwidgetOwnedLayouts = node;
}

/** @brief 控件析构时取走其接管布局（并摘账）；未登记返回 NULL。 */
static XLayout* xwidget_ownedLayoutTakeFor(XWidget* widget)
{
    XWidgetOwnedLayout** p = &g_xwidgetOwnedLayouts;
    while (*p) {
        XWidgetOwnedLayout* node = *p;
        if (node->widget == widget) {
            XLayout* layout = node->layout;
            *p = node->next;
            XFree_System(node);
            return layout;
        }
        p = &node->next;
    }
    return NULL;
}

XWidget* XWidget_ownedLayoutUnregister(XLayout* layout)
{
    XWidgetOwnedLayout** p = &g_xwidgetOwnedLayouts;
    if (!layout) return NULL;
    while (*p) {
        XWidgetOwnedLayout* node = *p;
        if (node->layout == layout) {
            XWidget* owner = node->widget;
            *p = node->next;
            XFree_System(node);
            return owner;
        }
        p = &node->next;
    }
    return NULL;
}

void XWidget_ownedLayoutTransfer(XLayout* from, XLayout* to)
{
    XWidget* owner;
    if (!from || !to || from == to) return;
    owner = XWidget_ownedLayoutUnregister(from);
    if (owner)
        xwidget_ownedLayoutRegister(owner, to);
}

void XWidget_setLayout(XWidget* self, XLayout* layout)
{
#if XLAYOUT_ON
    if (!self) return;
    /* 对标 Qt 6.8 `QWidget::setLayout`（qwidget.cpp:10262-10287 原文）：
     *   if (!l) { qWarning("QWidget::setLayout: Cannot set layout to 0"); return; }
     *   if (layout()) { if (l != layout()) qWarning(... 保留首个); return; }
     * 即**空布局不摘挂**、同布局幂等、异布局告警保留首个。
     * 本机 Qt 6.8.0 + offscreen 实测：setLayout(nullptr) 打印
     * 「QWidget::setLayout: Cannot set layout to 0」且 layout() 仍为原对象。
     * 此前本实现把 NULL 当「摘挂」并 detach——Qt 无此语义（takeLayout 在
     * qwidget.h:738 是 private），调用方若照 Qt 口径写就会丢布局。 */
    if (!layout) {
        XPrintf("[xgui] XWidget_setLayout: Cannot set layout to 0"
                "（widget=%p）\n", (void*)self);
        return;
    }
    if (self->m_layout) {
        /* 同布局幂等；异布局告警并保留首个（qwidget.cpp:10270-10280）。 */
        if (self->m_layout != layout)
            XPrintf("[xgui] XWidget_setLayout: 控件已挂接其他布局，保留首个"
                    "（widget=%p, old=%p, new=%p）\n",
                    (void*)self, (void*)self->m_layout, (void*)layout);
        return;
    }
    /* 【父布局拒装 2026-12-10】对标 Qt 6.8（qwidget.cpp:10305-10316 原文）：
     *   QObject *oldParent = l->parent();
     *   if (oldParent && oldParent != this) {
     *       if (oldParent->isWidgetType()) { oldParentWidget->takeLayout(); }
     *       else { qWarning("... when the QLayout already has a parent"); return; }
     *   }
     * 经 addLayout 挂进另一布局的子布局，其 Qt parent 是 QLayout（非控件）
     * ⇒ 告警并**拒装**：布局留在父布局里、widget layout() 仍为 NULL。
     * X 侧布局无单一 QObject 父，m_parentLayout（addLayout 登记）即
     * 「父是布局」的对位判据。此前 X 走 XLayout_attachWidget 的摘挂路径
     * 把子布局从父布局里**抢走**装到新控件——与 Qt 相反（Qt 只对
     * 「父是控件」的情形 steal，qwidget.cpp:10307-10310）。 */
    if (layout->m_parentLayout) {
        XPrintf("[xgui] XWidget_setLayout: layout already has a parent "
                "layout，拒装（widget=%p, layout=%p, parentLayout=%p）\n",
                (void*)self, (void*)layout, (void*)layout->m_parentLayout);
        return;
    }
    self->m_layout = layout;
    XLayout_attachWidget(layout, self);
#else
    (void)self;
    (void)layout;
#endif /* XLAYOUT_ON */
}

void XWidget_setLayout_ref(XWidget* self, XLayout* layout)
{
#if XLAYOUT_ON
    if (!self) return;
    /* 与借用版同口径（Qt 只有一个 setLayout，空/重复/异布局三分支见上）。 */
    if (!layout) {
        XPrintf("[xgui] XWidget_setLayout_ref: Cannot set layout to 0"
                "（widget=%p）\n", (void*)self);
        return;
    }
    if (self->m_layout) {
        if (self->m_layout == layout) {
            /* 同一布局重复调用：Qt 的 setLayout 幂等 no-op，但本接口的
             * 契约是「调用后布局归控件所有」——若此前经借用版挂接，
             * 这里补登记完成所有权升级（已登记时幂等）。 */
            xwidget_ownedLayoutRegister(self, layout);
            return;
        }
        XPrintf("[xgui] XWidget_setLayout_ref: 控件已挂接其他布局，保留首个"
                "（widget=%p, old=%p, new=%p）\n",
                (void*)self, (void*)self->m_layout, (void*)layout);
        return;
    }
    /* 【父布局拒装 2026-12-10】同借用版：布局已有父布局（addLayout 登记
     * 的 m_parentLayout）⇒ 告警拒装，不接管所有权（qwidget.cpp:10305-10316
     * 「already has a parent」分支；Qt 只 steal 父是控件的布局）。 */
    if (layout->m_parentLayout) {
        XPrintf("[xgui] XWidget_setLayout_ref: layout already has a parent "
                "layout，拒装（widget=%p, layout=%p, parentLayout=%p）\n",
                (void*)self, (void*)layout, (void*)layout->m_parentLayout);
        return;
    }
    self->m_layout = layout;
    XLayout_attachWidget(layout, self);
    /* 接管所有权（对标 Qt：QWidget::setLayout 使布局归控件所有，
     * qwidget.cpp:10284/10322 `l->setParent(this)`）。X 侧布局对象
     * 非完整 XObject（见登记表注释），无法走 XObject 父子链——
     * 所有权经 xwidget_ownedLayoutRegister 承载：控件析构时释放。 */
    xwidget_ownedLayoutRegister(self, layout);
#else
    (void)self;
    (void)layout;
#endif /* XLAYOUT_ON */
}

/* ==================== 动作列表族（对标 QWidget actions/addAction 族） ====================
 *
 * [Qt 对齐补实现 2026-10-30] 本族此前**头文件有声明、.c 无实现、全仓零调用点**
 * （死字段 m_actions 亦零使用）——调用即链接失败。本段按 Qt 6.8.3
 * `qwidget.cpp:3139-3215` 的语义补齐：
 *   - addAction(action) ≡ insertAction(NULL, action)（qwidget.cpp:3139-3142）
 *   - insertAction：action 为 NULL 直接返回；**已在列则先移除**（Qt：一个控件
 *     至多持有一个同一动作实例）；before 不在列（含 NULL）则追加尾部；插入后
 *     派发 XEVENT_TYPE_ACTION_ADDED（qwidget.cpp:3184-3187）
 *   - removeAction：从列表移除并派发 XEVENT_TYPE_ACTION_REMOVED
 *   - actions()：返回内部列表的**值拷贝**（Qt 返回 QList 值类型）→ C 侧返回
 *     **新建** XVector*（元素为 XAction* 借用指针），调用方负责 XClassDelete
 */

/** @brief 在动作列表中查找动作下标；不在列返回 -1。 */
static int64_t xwidget_actionIndex(const XWidget* self, const XAction* action)
{
    size_t i;
    size_t n;
    if (!self || !action || !self->m_actions) return -1;
    n = XVector_size(self->m_actions);
    for (i = 0; i < n; ++i) {
        if (XVector_At_Base(self->m_actions, (int64_t)i, XAction*) == action)
            return (int64_t)i;
    }
    return -1;
}

/** @brief 动作列表惰性创建（容器持有、元素借用）。 */
static bool xwidget_actionListEnsure(XWidget* self)
{
    if (!self) return false;
    if (!self->m_actions) {
        self->m_actions =
            XVector_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, sizeof(void*), true);
        if (!self->m_actions) return false;
    }
    return true;
}

/** @brief 动作销毁回调：从控件动作列表摘除已销毁动作（对标 Qt 的
 *         QObject::destroyed 连接——QWidget::insertAction 连接动作的
 *         destroyed 信号，释放动作后自动从列表移除）。
 * @details 头注释（XWidget.h:1779/1796/1813/1875）承诺该连接存在，但
 *          本实现此前零连接点 → 调用方释放 XAction 后控件留悬垂指针
 *          （UAF）。范式照 XMenu.c:165-167/212-214。 */
static void xwidget_actionDestroyedSlot(XObject* receiver, XVarList* args)
{
    XWidget* self = (XWidget*)receiver;
    XObject* sender = XObject_sender(receiver);
    int64_t pos;
    (void)args;
    if (!self || !sender || !self->m_actions) return;
    pos = xwidget_actionIndex(self, (const XAction*)sender);
    if (pos < 0) return;
    XVector_remove_base(self->m_actions, pos, 1);
}

void XWidget_insertAction(XWidget* self, XAction* before, XAction* action)
{
    int64_t pos;
    void* elem;
    XEvent* event;
    if (!self || !action) return;
    /* Qt：一个控件至多持有一个同一动作实例 → 已在列先移除（qwidget.cpp:3174-3175）。 */
    if (xwidget_actionIndex(self, action) >= 0)
        XWidget_removeAction(self, action);
    if (!xwidget_actionListEnsure(self)) return;
    /* before 不在列（含 NULL）→ 追加到尾部（qwidget.cpp:3177-3181）。 */
    pos = xwidget_actionIndex(self, before);
    if (pos < 0) pos = (int64_t)XVector_size(self->m_actions);
    elem = (void*)action;
    if (!XVector_insert_1_base(self->m_actions, pos, &elem, 1)) return;
    /* 关联登记：对标 QWidget::insertAction 的
       `QActionPrivate *apriv = action->d_func();
        apriv->associatedObjects.append(this);`（qwidget.cpp:3182-3183）。
       QMenu::clear 的 `associatedObjects.isEmpty()` 删判据
       （qmenu.cpp:2222）据此保护被本控件展示的借用动作；复用 XMenu/
       XToolBar 已用的 XAction_associatedObjectCount 同一字段（XAction.h:180）。 */
    XAction_addAssociatedObject(action);
    /* 与动作的 destroyed 信号建立内部连接：动作被释放时自动从列表摘除
     * （对标 Qt QWidget::insertAction 的 destroyed 连接）。 */
    XObject_connect((XObject*)action, XSignal(XObject_destroyed_signal),
                      (XObject*)self, xwidget_actionDestroyedSlot,
                      XConnectionType_Direct);
    /* 派发 ACTION_ADDED（事件只携带类型，子类从控件侧读回当前动作列表）。 */
    event = XEvent_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                             XEVENT_TYPE_ACTION_ADDED);
    if (event) {
        XWidget_sendEvent(self, event);
        XClassDelete((XClass*)event);
    }
}

void XWidget_addAction(XWidget* self, XAction* action)
{
    XWidget_insertAction(self, NULL, action);
}

XAction* XWidget_addAction_2(XWidget* self, const XString* text)
{
    XAction* action;
    if (!self || !text) return NULL;
    /* 对标 Qt 6.8（qwidget.cpp:3160-3166）：新建动作以本控件为 QObject
     * 父对象（随控件销毁）——其所有权由控件承担。此前本实现用
     * XAction_create()（父恒 NULL）→ 动作对象无人释放（m_actions 的
     * XVector 第三参是 useCow 不是所有权位，控件 deinit 不释放元素）
     * → 泄漏；且与头注释「新建动作以本控件为父对象、其所有权由控件
     * 承担」直接矛盾。 */
    action = XAction_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, (XObject*)self,
                                NULL);
    if (!action) return NULL;
    XAction_setText(action, text);
    XWidget_insertAction(self, NULL, action);
    return action;
}

void XWidget_addActions(XWidget* self, const XVector* actions)
{
    size_t i;
    size_t n;
    if (!self || !actions) return;
    n = XVector_size(actions);
    for (i = 0; i < n; ++i) {
        XAction* action = XVector_At_Base(actions, (int64_t)i, XAction*);
        if (action) XWidget_insertAction(self, NULL, action);
    }
}

void XWidget_insertActions(XWidget* self, XAction* before, const XVector* actions)
{
    size_t i;
    size_t n;
    if (!self || !actions) return;
    n = XVector_size(actions);
    for (i = 0; i < n; ++i) {
        XAction* action = XVector_At_Base(actions, (int64_t)i, XAction*);
        if (action) XWidget_insertAction(self, before, action);
    }
}

void XWidget_removeAction(XWidget* self, XAction* action)
{
    int64_t pos;
    XEvent* event;
    if (!self || !action) return;
    pos = xwidget_actionIndex(self, action);
    if (pos < 0) return;
    /* 断开与动作 destroyed 的内部连接（动作仍在列表中时连接是活的）。 */
    XObject_disconnect((XObject*)action, XSignal(XObject_destroyed_signal),
                         (XObject*)self, xwidget_actionDestroyedSlot);
    /* 关联归还：对标 QWidget::removeAction 的
       `apriv->associatedObjects.removeAll(this)`（qwidget.cpp:3215-3216）；
       与 insertAction 的 XAction_addAssociatedObject 成对。 */
    XAction_removeAssociatedObject(action);
    /* 容器按位删除（元素为指针值，无析构需求）。 */
    XVector_remove_base(self->m_actions, pos, 1);
    event = XEvent_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                             XEVENT_TYPE_ACTION_REMOVED);
    if (event) {
        XWidget_sendEvent(self, event);
        XClassDelete((XClass*)event);
    }
}

XVector* XWidget_actions(const XWidget* self)
{
    XVector* out;
    if (!self) return NULL;
    out = XVector_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, sizeof(void*), true);
    if (!out) return NULL;
    if (self->m_actions) {
        size_t i;
        size_t n = XVector_size(self->m_actions);
        for (i = 0; i < n; ++i) {
            void* elem = XVector_At_Base(self->m_actions, (int64_t)i, void*);
            if (!XVector_push_back_1_base(out, &elem)) {
                XClassDelete((XClass*)out);
                return NULL;
            }
        }
    }
    return out;
}

/* ==================== 区域设置族（对标 QWidget locale/setLocale/unsetLocale） ====================
 *
 * [Qt 对齐补实现 2026-10-30] 本族此前头文件有声明、.c 无实现（全仓零调用点），
 * 且 m_locale/m_localeSet 是零使用的死字段——按 Qt 6.8.3 语义补齐：
 *   - setLocale：深拷贝保存名称 + 置 WA_SetLocale 位；派发
 *     XEVENT_TYPE_LOCALE_CHANGE（进入 changeEvent）；并把新区域设置**传播给
 *     未显式设置区域的子控件**（Qt：子控件未显式设置时跟随父控件）。
 *   - unsetLocale：清除显式设置与状态位，重新按父链解析，并同样向未显式
 *     设置的子控件传播。
 *   - locale：显式设置则返回本控件的；否则沿父链向上找首个显式设置者；
 *     都没有则返回 NULL（头文件契约：未设置且无父控件设置时返回 NULL）。
 */

/** @brief 向未显式设置区域设置的子控件传播区域设置变更（Qt 传播语义）。 */
static void xwidget_localePropagate(XWidget* self)
{
    const XVector* children;
    size_t i;
    size_t n;
    if (!self) return;
    children = XObject_children((XObject*)self);
    n = children ? XVector_size_base((const XContainer*)children) : 0;
    for (i = 0; i < n; ++i) {
        XObject* child = *(XObject**)XVector_at_base(children, (int64_t)i);
        XWidget* cw;
        if (!child || !child->m_is_widget) continue;
        cw = (XWidget*)child;
        /* 已显式设置的子控件保留自身设置（Qt：显式设置优先于父传播）。 */
        if (cw->m_localeSet) continue;
        /* 对标 Qt 6.8（qwidget.cpp:5914-5969）：传播时把新区域设置**写进**
         * 子控件（setLocale_helper 语义）——本实现此前只派发事件不写子控件
         * 值 → 子控件的 locale() 仍按父链解析、值不落地。 */
        if (self->m_locale) {
            XWidget_freeString(&cw->m_locale);
            cw->m_locale = XWidget_copyString(self->m_locale);
        }
        xwidget_localePropagate(cw);
        {
            XEvent event;
            XEvent_init(&event, XEVENT_TYPE_LOCALE_CHANGE);
            XWidget_changeEvent_base(cw, &event);
        }
    }
}

const XString* XWidget_locale(const XWidget* self)
{
    const XWidget* w = self;
    if (!self) return NULL;
    /* 显式设置优先；否则沿父链向上解析（Qt：QLocale::resolveLocale 口径）。 */
    while (w) {
        if (w->m_localeSet && w->m_locale) return w->m_locale;
        w = (const XWidget*)XObject_parent((XObject*)w);
    }
    return NULL;
}

void XWidget_setLocale(XWidget* self, const XString* locale)
{
    XEvent event;
    if (!self) return;
    /* locale 为 NULL 等价 unsetLocale（头文件契约）。 */
    if (!locale) {
        XWidget_unsetLocale(self);
        return;
    }
    /* 与当前值相同则不动作（头文件契约）。 */
    if (self->m_localeSet && self->m_locale &&
        XString_equals(self->m_locale, locale, XChar_CaseSensitive))
        return;
    if (self->m_locale) {
        /* [2026-11-22 泄漏根修] XString_create_copy 分配**堆壳** ⇒ 必须
         * XClassDelete；此前误用 XClassDeinit（只反初始化内容）⇒ 每控件/
         * 每次换值漏一个 XString 外壳。 */
        XClassDelete((XClass*)self->m_locale);
        self->m_locale = NULL;
    }
    self->m_locale = XString_create_copy(locale);
    if (!self->m_locale) return;
    self->m_localeSet = 1;
    /* 派发 LOCALE_CHANGE（进入 changeEvent）。 */
    XEvent_init(&event, XEVENT_TYPE_LOCALE_CHANGE);
    XWidget_changeEvent_base(self, &event);
    /* 传播给未显式设置区域的子控件（Qt 语义）。 */
    xwidget_localePropagate(self);
}

void XWidget_unsetLocale(XWidget* self)
{
    XEvent event;
    const XString* resolved;
    if (!self) return;
    if (!self->m_localeSet) return; /* 未显式设置过：不动作。 */
    resolved = XWidget_locale(self);
    self->m_localeSet = 0;
    /* 对标 Qt 6.8（qwidget.cpp:5914-5969）：unsetLocale 重新按父链解析，
     * **仅当解析值变化时**才派发 LocaleChange——本实现此前无条件派发。
     * 比较必须在删除 self->m_locale **之前**完成：resolved 在显式设置
     * 时正是 self->m_locale 本体，先删后比即对已释放对象做 equals
     * （UAF，ASan 实测）。顺序与 Qt unsetLocale/resolveLocale 同序：
     * 先摘显式标记并按父链重解析、比较仍存活的成员串，最后才释放副本。 */
    {
        const XString* after = XWidget_locale(self);
        bool changed = true;
        if (resolved && after)
            changed = !XString_equals(resolved, after, XChar_CaseSensitive);
        else if (!resolved && !after)
            changed = false;
        if (self->m_locale) {
            /* [2026-11-22 泄漏根修] XString_create_copy 分配**堆壳** ⇒ 必须
             * XClassDelete；此前误用 XClassDeinit（只反初始化内容）⇒ 每控件/
             * 每次换值漏一个 XString 外壳。 */
            XClassDelete((XClass*)self->m_locale);
            self->m_locale = NULL;
        }
        if (!changed) {
            xwidget_localePropagate(self);
            return;
        }
    }
    XEvent_init(&event, XEVENT_TYPE_LOCALE_CHANGE);
    XWidget_changeEvent_base(self, &event);
    xwidget_localePropagate(self);
}

XWidgetLayoutDirection XWidget_layoutDirection(const XWidget* self)
{
    return self ? (XWidgetLayoutDirection)self->m_layoutDirection
                : XWidgetLayoutDirection_LeftToRight;
}

void XWidget_setLayoutDirection(XWidget* self, XWidgetLayoutDirection direction)
{
    bool changed;
    XEvent event;
    if (!self) return;
    changed = self->m_layoutDirection != (uint32_t)direction;
    self->m_layoutDirection = (uint32_t)direction;
    XWidget_attrSet(&self->m_attributes, XWidgetAttribute_SetLayoutDirection,
                    true);
    XWidget_attrSet(&self->m_attributes, XWidgetAttribute_RightToLeft,
                    direction == XWidgetLayoutDirection_RightToLeft);
    if (changed) {
        XEvent_init(&event, XEVENT_TYPE_LAYOUT_DIRECTION_CHANGE);
        XWidget_event_base(self, &event);
    }
    XWidget_propagateLayoutDirection(self, direction);
    XWidget_update(self);
}

void XWidget_unsetLayoutDirection(XWidget* self)
{
    XWidgetLayoutDirection direction;
    XWidget* parent;
    bool changed;
    XEvent event;
    if (!self) return;
    XWidget_attrSet(&self->m_attributes, XWidgetAttribute_SetLayoutDirection,
                    false);
    /* 优先继承父控件方向；无父控件时按 Qt 默认 LTR。 */
    parent = XWidget_parentWidget(self);
    direction = parent ? (XWidgetLayoutDirection)parent->m_layoutDirection
                       : XWidgetLayoutDirection_LeftToRight;
    changed = self->m_layoutDirection != (uint32_t)direction;
    self->m_layoutDirection = (uint32_t)direction;
    XWidget_attrSet(&self->m_attributes, XWidgetAttribute_RightToLeft,
                    direction == XWidgetLayoutDirection_RightToLeft);
    if (changed) {
        XEvent_init(&event, XEVENT_TYPE_LAYOUT_DIRECTION_CHANGE);
        XWidget_event_base(self, &event);
    }
    XWidget_propagateLayoutDirection(self, direction);
    XWidget_update(self);
}

bool XWidget_isRightToLeft(const XWidget* self)
{
    return self && self->m_layoutDirection ==
                       (uint32_t)XWidgetLayoutDirection_RightToLeft;
}

bool XWidget_isLeftToRight(const XWidget* self)
{
    return !XWidget_isRightToLeft(self);
}

/* ==================== 光标/提示/调色板（对标 QWidget） ==================== */

XCursor XWidget_cursor(const XWidget* self)
{
#if XCURSOR_ON
    XCursor out;
    const XWidget* w;
    XCursor_init(&out); /* 默认 ArrowCursor；与 Qt 未设置时语义一致。 */
    if (!self) return out;
    /* 对标 Qt 6.8（qwidget.cpp:4980-4982）：cursor() 沿**父链**上溯——
     * 本控件未设置光标时取最近祖先的光标；链上全无才回落默认箭头。
     * 此前本实现直读自身（unset 后固定回落 Arrow），与 Qt 相反。 */
    w = self;
    while (w) {
        if (w->m_cursor) {
            XClassCopy(&out, w->m_cursor);
            return out;
        }
        if (w->m_isWindow) break; /* 窗口/无父控件才回落 ArrowCursor。 */
        w = (const XWidget*)XObject_parent((XObject*)w);
    }
    return out;
#else
    XCursor out;
    XMemset(&out, 0, sizeof(out));
    (void)self;
    return out;
#endif /* XCURSOR_ON */
}

void XWidget_setCursor(XWidget* self, const XCursor* cursor)
{
#if XCURSOR_ON
    XWidget* top;
    if (!self || !cursor) return;
    if (!self->m_cursor) {
        self->m_cursor = XCursor_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
        if (!self->m_cursor) return;
    }
    XClassCopy(self->m_cursor, cursor);
    XWidget_attrSet(&self->m_attributes, XWidgetAttribute_SetCursor, true);
    /* 对标 Qt 6.8（qwidget.cpp:5013-5018）：setCursor 派发 CursorChange
     * （XEVENT_TYPE_CURSOR_CHANGE，XEventType.h:186 已定义却全库零派发点）。 */
    {
        XEvent event;
        XEvent_init(&event, XEVENT_TYPE_CURSOR_CHANGE);
        XWidget_sendEvent(self, &event);
    }
    top = self->m_isWindow ? (XWidget*)self : XWidget_topLevel(self);
    if (top && top->m_windowHandle) {
        XWindow* window = (XWindow*)top->m_windowHandle;
        XWindow_setCursor(window, self->m_cursor);
        /* 平台生效路径：形状/自定义光标映射为原生光标并 XDefineCursor
           到窗口（XCursor 平台后端；无后端/窗口未映射时静默，存储已
           完成）。形状变化时重复调用即更新生效光标。
           [2026-10-28] 经生效口下发：应用覆盖光标存在时优先用覆盖
           形状，hover 形状不得顶掉覆盖形状（对标 Qt 覆盖光标优先）。 */
        (void)XCursor_applyEffectiveToWindow((uintptr_t)XWindow_winId(window),
                                             self->m_cursor);
    }
#else
    (void)self;
    (void)cursor;
#endif /* XCURSOR_ON */
}

void XWidget_unsetCursor(XWidget* self)
{
#if XCURSOR_ON
    XWidget* top;
    if (!self) return;
    if (self->m_cursor) {
        XClassDelete((XClass*)self->m_cursor);
        self->m_cursor = NULL;
    }
    XWidget_attrSet(&self->m_attributes, XWidgetAttribute_SetCursor, false);
    /* 对标 Qt 6.8（qwidget.cpp:5013-5018）：unsetCursor 同样派发
     * CursorChange（清除后回落父光标/默认箭头）。 */
    {
        XEvent event;
        XEvent_init(&event, XEVENT_TYPE_CURSOR_CHANGE);
        XWidget_sendEvent(self, &event);
    }
    top = self->m_isWindow ? (XWidget*)self : XWidget_topLevel(self);
    if (top && top->m_windowHandle) {
        XWindow* window = (XWindow*)top->m_windowHandle;
        XWindow_unsetCursor(window);
        /* 平台清除路径：XUndefineCursor 恢复窗口默认光标（静默语义同上）。
           [2026-10-28] 经生效口：覆盖光标在位时不清（覆盖优先）。 */
        (void)XCursor_applyEffectiveToWindow((uintptr_t)XWindow_winId(window),
                                             NULL);
    }
#else
    (void)self;
#endif /* XCURSOR_ON */
}

const XString* XWidget_toolTip(const XWidget* self)
{
    return self ? self->m_toolTip : NULL;
}

void XWidget_setToolTip(XWidget* self, const XString* tip)
{
    XString* copy;
    if (!self) return;
    copy = XWidget_copyString(tip);
    XWidget_freeString(&self->m_toolTip);
    self->m_toolTip = copy;
    /* 对标 Qt 6.8（qwidget.cpp:11722）：setToolTip 派发
     * QEvent::ToolTipChange（XEVENT_TYPE_TOOL_TIP_CHANGE，XEventType.h:187
     * 已定义却全库零派发点）。此前 X 侧错发 DescriptionChanged（Qt 中该
     * 事件由 setAccessibleDescription 触发，qwidget.cpp:11857-11863）。 */
    {
        XEvent event;
        XEvent_init(&event, XEVENT_TYPE_TOOL_TIP_CHANGE);
        XWidget_sendEvent(self, &event);
    }
#if XWINDOW_ON && XACCESSIBLE_ON
    XPlatformAccessibility_notifyWidget(XAccessibleEvent_DescriptionChanged, self);
#endif
}

int XWidget_toolTipDuration(const XWidget* self)
{
    return self ? self->m_toolTipDuration : 0;
}

void XWidget_setToolTipDuration(XWidget* self, int msec)
{
    if (!self) return;
    self->m_toolTipDuration = msec;
}

/* ==================== 状态提示/What's This/无障碍/窗口角色/输入法/样式表 ==== */

const XString* XWidget_statusTip(const XWidget* self)
{
    return self ? self->m_statusTip : NULL;
}

void XWidget_setStatusTip(XWidget* self, const XString* tip)
{
    XString* copy;
    if (!self) return;
    copy = XWidget_copyString(tip);
    XWidget_freeString(&self->m_statusTip);
    self->m_statusTip = copy;
}

const XString* XWidget_whatsThis(const XWidget* self)
{
    return self ? self->m_whatsThis : NULL;
}

void XWidget_setWhatsThis(XWidget* self, const XString* text)
{
    XString* copy;
    if (!self) return;
    copy = XWidget_copyString(text);
    XWidget_freeString(&self->m_whatsThis);
    self->m_whatsThis = copy;
}

const XString* XWidget_accessibleName(const XWidget* self)
{
    return self ? self->m_accessibleName : NULL;
}

void XWidget_setAccessibleName(XWidget* self, const XString* name)
{
    XString* copy;
    if (!self) return;
    copy = XWidget_copyString(name);
    XWidget_freeString(&self->m_accessibleName);
    self->m_accessibleName = copy;
#if XWINDOW_ON && XACCESSIBLE_ON
    XPlatformAccessibility_notifyWidget(XAccessibleEvent_NameChanged, self);
#endif
}

const XString* XWidget_accessibleDescription(const XWidget* self)
{
    return self ? self->m_accessibleDescription : NULL;
}

void XWidget_setAccessibleDescription(XWidget* self, const XString* description)
{
    XString* copy;
    if (!self) return;
    copy = XWidget_copyString(description);
    XWidget_freeString(&self->m_accessibleDescription);
    self->m_accessibleDescription = copy;
#if XWINDOW_ON && XACCESSIBLE_ON
    XPlatformAccessibility_notifyWidget(XAccessibleEvent_DescriptionChanged, self);
#endif
}

const XString* XWidget_windowRole(const XWidget* self)
{
    return self ? self->m_windowRole : NULL;
}

void XWidget_setWindowRole(XWidget* self, const XString* role)
{
    XString* copy;
    if (!self) return;
    copy = XWidget_copyString(role);
    XWidget_freeString(&self->m_windowRole);
    self->m_windowRole = copy;
}

XInputMethodHints XWidget_inputMethodHints(const XWidget* self)
{
    const XWidget* w = self;
    if (!self) return 0;
    /* 对标 Qt 6.8（qwidget.cpp:10006-10018）：inputMethodHints 沿**父链**
     * 继承——本控件未显式设置时取最近祖先的 hints；链上全无则回落 0。
     * 此前本实现只返回自身值 → 子控件拿不到父级设置的输入法提示。 */
    while (w) {
        if (w->m_inputMethodHints) return w->m_inputMethodHints;
        if (w->m_isWindow) break;
        w = (const XWidget*)XObject_parent((XObject*)w);
    }
    return 0;
}

void XWidget_setInputMethodHints(XWidget* self, XInputMethodHints hints)
{
    if (!self) return;
    /* 对标 Qt 6.8（qwidget.cpp:10024-10028）：set 时**值未变即返回**。 */
    if (self->m_inputMethodHints == hints) return;
    self->m_inputMethodHints = hints;
#if XINPUTMETHOD_ON && XGUIAPPLICATION_ON
    /* Qt 口径（QWidget::setInputMethodHints → 输入法 update）：hints 变
     * 化即刷查询链——平台上下文 update 分发刷新 VK InputContext 的生
     * 效 hints 缓存。同控件已持焦时焦点边沿不再触发（setFocus 幂等早
     * 退），不改此处缓存会陈旧（hints→布局映射换档失灵）。 */
    XInputMethod_update(XGuiApplication_inputMethod(),
                        XInputMethodQuery_ImHints);
#endif
}

void XWidget_updateMicroFocus(XWidget* self, XInputMethodQuery query)
{
    if (!self) return;
#if XINPUTMETHOD_ON && XGUIAPPLICATION_ON
    /* 对标 Qt 6.8（qwidget.h:718 protected slot updateMicroFocus）：
     * 控件请求输入法刷新微焦点（光标矩形/锚点/输入项裁剪矩形等）。
     * 沿用 XWidget_setInputMethodHints 的既有取实例路径。 */
    XInputMethod_update(XGuiApplication_inputMethod(),
                        (XInputMethodQueries)query);
#else
    (void)query;
#endif
}

#if XINPUTMETHOD_ON
XVariant* XWidget_inputMethodQuery_base(const XWidget* self, XInputMethodQuery query)
{
    if (!self) return NULL;
    /* 对标 Qt：QWidget::inputMethodQuery 为虚函数。这里经对象虚表分派到
       EXWidget_InputMethodQuery 槽位（控件子类可重载），未绑定虚表或槽位
       为空时回落基类默认实现；查询本身不修改控件状态。
       用户 2026-11-14 定案：对外唯一入口 _base，无后缀同名入口不保留。 */
    if (((const XClass*)self)->m_vtable) {
        XWidgetInputMethodQuerySlot slot = XClassGetVirtualFunc(
            (XWidget*)self, EXWidget_InputMethodQuery, XWidgetInputMethodQuerySlot);
        if (slot) return slot(self, query);
    }
    return XWidget_inputMethodQuery_default(self, query);
}
#endif /* XINPUTMETHOD_ON */

const XString* XWidget_styleSheet(const XWidget* self)
{
    return self ? self->m_styleSheet : NULL;
}

#if XSTYLE_ON
/* ==================== qproperty-* 动态属性应用（对标 QStyleSheetStyle::setProperties，
 *                      qstylesheetstyle.cpp v6.8.3:2655-2714） ==================== */

/** @brief 已应用账本键（对象动态属性承载；对标同文件 setGeometry 以
 *         "_q_stylesheet_minw" 等保留动态属性记账的定式，
 *         qstylesheetstyle.cpp:2610-2625）。 */
#define XWIDGET_QPROPERTY_LEDGER_KEY "xgui.qss.qproperty.applied"

/** @brief qproperty- 前缀（对标 qstylesheetstyle.cpp:1023/2669 的
 *         startsWith("qproperty-", CaseInsensitive) 与 :2679 mid(10)）。 */
#define XWIDGET_QPROPERTY_PREFIX "qproperty-"

/** @brief 最终出现记录（对标 setProperties 的 finals 列表：规则序+声明序
 *         定位扁平声明序列中的一条；应用时按正序恢复写入顺序）。 */
typedef struct XWidgetQPropertyOccur
{
    int m_rule; /**< 规则下标。 */
    int m_decl; /**< 声明下标。 */
} XWidgetQPropertyOccur;

/** @brief 账本是否在位（在位=当前样式表文本的 qproperty 已应用，钩子幂等早退）。 */
static bool xwidget_qpropertyLedgerApplied(const XWidget* self)
{
    XString key;
    XVariant* v;
    if (!self) return false;
    XString_init(&key);
    XString_assign_utf8(&key, XWIDGET_QPROPERTY_LEDGER_KEY);
    v = XObject_property_const((const XObject*)self, &key);
    XClassDeinit((XClass*)&key);
    return v != NULL;
}

/** @brief 落账（防重复触发）；落账失败（OOM）静默放弃——下次钩子调用重试应用。 */
static void xwidget_qpropertyLedgerMark(XWidget* self)
{
    XString key;
    XVariant* v;
    if (!self) return;
    v = XVariant_create_int64(1);
    if (!v) return;
    XString_init(&key);
    XString_assign_utf8(&key, XWIDGET_QPROPERTY_LEDGER_KEY);
    /* 2026-11-11 口径：setProperty **总是**接管 value（Qt 按值语义），
     * 返回值是「是否命中静态属性」而非「是否接管」⇒ 不再按返回值释放。 */
    (void)XObject_setProperty((XObject*)self, &key, v);
    XClassDeinit((XClass*)&key);
}

/** @brief 清账（样式表重设时调用；下次钩子调用重新应用——对标 Qt
 *         repolish 重跑 setProperties 的触发点：qwidget.cpp
 *         setStyleSheet → unpolish/polish，qstylesheetstyle.cpp:2916-2924
 *         缓存清除后 setProperties(w) 重入）。 */
static void xwidget_qpropertyLedgerReset(XWidget* self)
{
    XString key;
    if (!self) return;
    XString_init(&key);
    XString_assign_utf8(&key, XWIDGET_QPROPERTY_LEDGER_KEY);
    /* Qt 6.8 删除动态属性的唯一入口是 setProperty(name, QVariant())；
     * XObject_removeProperty 已于 2026-11-11 删除（Qt 无此名）。 */
    (void)XObject_setProperty((XObject*)self, &key, NULL);
    XClassDeinit((XClass*)&key);
}

/** @brief 声明是否为 qproperty-* 并取动态属性名。
 *
 *  前缀大小写不敏感（对标 qstylesheetstyle.cpp:1023/2669），名字剥前缀
 *  后保留原大小写（对标 :2679 mid(10)）；空名返回 false（Qt 空名
 *  indexOfProperty 必败告警跳过，:2683-2686）。
 */
static bool xwidget_qpropertyName(const XCssDeclaration* d, const char** nameOut)
{
    const char* p;
    if (!d || !d->m_propertyName) return false;
    p = XString_toUtf8(d->m_propertyName);
    if (!p || XStrncasecmp(p, XWIDGET_QPROPERTY_PREFIX,
                           sizeof(XWIDGET_QPROPERTY_PREFIX) - 1) != 0)
        return false;
    p += sizeof(XWIDGET_QPROPERTY_PREFIX) - 1;
    if (*p == '\0') return false;
    *nameOut = p;
    return true;
}

/** @brief 单段基础选择器匹配（元素名/#id 列表/属性全列；与
 *         XStyleSheetStyle.c xsss_basicMatches 同口径：元素名=虚表类名
 *         大小写不敏感、#id 对标 nodeIds=[objectName] 列表等值（选择器
 *         侧多 ID 恒不命中）、属性选择器读对象动态属性按六准则分派）。 */
static bool xwidget_qpropertyBasicMatches(const XCssBasicSelector* sel,
                                          const XObject* obj)
{
    int i;
    if (!sel) return false;
    if (sel->m_elementName) {
        const char* want = XString_toUtf8(sel->m_elementName);
        const char* cls = XVTABLE_GET_NAME(XClassGetVtable((const XClass*)obj));
        if (!cls || !want || XStrcasecmp(cls, want) != 0) return false;
    }
    if (sel->m_id) {
        const XString* n = XObject_objectName(obj);
        const char* id = n ? XString_toUtf8(n) : NULL;
        if (sel->m_idCount != 0) return false; /* 多 ID 恒不等值（id 列表长 1）。 */
        if (!id || id[0] == '\0') return false;
        if (XStrcmp(id, XString_toUtf8(sel->m_id)) != 0) return false;
    }
    /* 属性选择器全列匹配（首属性 + 尾部多属性，任一失败整段失败）。 */
    for (i = 0; i < 1 + sel->m_attributeCount; ++i) {
        const XCssAttributeSelector* attr =
            i == 0 ? &sel->m_attribute : &sel->m_attributes[i - 1];
        XVariant* v;
        const char* actual;
        const char* want;
        if (!attr->m_name) continue; /* 无属性限定（防御）。 */
        v = XObject_property_const(obj, attr->m_name);
        if (!v) return false; /* [name] 要求属性存在。 */
        actual = (const char*)XVariant_data(v);
        want = attr->m_value ? XString_toUtf8(attr->m_value) : NULL;
        if (!actual || !want) return false;
        switch (attr->m_match) {
        case XCssValueMatch_NoMatch:
            break;
        case XCssValueMatch_Equal:
            if (XStrcmp(actual, want) != 0) return false;
            break;
        case XCssValueMatch_Includes: {
            /* 空格分词包含（同 xsss_attrMatches 口径）。 */
            const char* q = actual;
            size_t wl = XStrlen(want);
            bool found = false;
            while (*q) {
                const char* tok;
                size_t tl;
                while (*q == ' ') ++q;
                tok = q;
                while (*q && *q != ' ') ++q;
                tl = (size_t)(q - tok);
                if (tl == wl && XStrncmp(tok, want, wl) == 0) {
                    found = true;
                    break;
                }
            }
            if (!found) return false;
            break;
        }
        case XCssValueMatch_DashMatch: {
            size_t wl = XStrlen(want);
            if (XStrcmp(actual, want) != 0 &&
                !(XStrncmp(actual, want, wl) == 0 && actual[wl] == '-'))
                return false;
            break;
        }
        case XCssValueMatch_BeginsWith:
            if (XStrncmp(actual, want, XStrlen(want)) != 0) return false;
            break;
        case XCssValueMatch_EndsWith: {
            size_t al = XStrlen(actual);
            size_t wl = XStrlen(want);
            if (al < wl || XStrcmp(actual + al - wl, want) != 0) return false;
            break;
        }
        case XCssValueMatch_Contains:
            if (!XStrstr(actual, want)) return false;
            break;
        default:
            return false;
        }
    }
    return true;
}

/** @brief 选择器链匹配（qproperty 采集口径；右→左，结构对标
 *         XStyleSheetStyle.c xsss_selectorMatches / qcssparser.cpp
 *         StyleSelector::selectorMatches 的 do-while 走查）。
 *
 *  末段约束（对标 declarations() 默认过滤，qstylesheetstyle.cpp:1739-1753
 *  在 part=""/pseudoClass=Unspecified 下被 setProperties 采集的规则集）：
 *  - 末段无伪元素（:1745-1746 part 严格等值比较，part="" 排除全部带伪
 *    元素规则——"Rules with pseudo elements don't cascade"）；
 *  - 末段无正伪类（qcssparser.cpp:1958-1963 Selector::pseudoClass 只读
 *    末段、无伪类返回 Unspecified=0x100；带正伪类时 :1747-1752 第三分支
 *    `(cssClass & 0x100)==cssClass` 恒败被跳过。本库解析器无负伪类建模
 *    （xcss_applyPseudo 只置正位），负伪类直通分支（cssClass==0）在本库
 *    不可表达，无对应偏差面）；
 *  中段伪类一律忽略（对标 XSSS_PSEUDOS_ANY——Qt 匹配期 basicSelectorMatches
 *  本就不验伪类，qcssparser.cpp:2105-2165）。段间导航：Ancestor/Parent
 *  走 XObject_parent，'+'/'~' 走 XObject_previousSibling（线四 API；
 *  Qt previousSiblingNode 恒空桩、本库真实现，超出而非偏离 Qt）。
 */
static bool xwidget_qpropertySelectorMatches(const XCssSelector* sel,
                                             const XObject* obj)
{
    const XObject* cur;
    int i;
    bool match;
    if (!sel || sel->m_basicCount <= 0) return false;
    {
        const XCssBasicSelector* last = &sel->m_basics[sel->m_basicCount - 1];
        if (last->m_pseudoElement || last->m_pseudoClasses) return false;
    }
    if (sel->m_basicCount == 1)
        return xwidget_qpropertyBasicMatches(&sel->m_basics[0], obj);
    i = sel->m_basicCount - 1;
    cur = obj;
    match = true;
    for (;;) {
        match = xwidget_qpropertyBasicMatches(&sel->m_basics[i], cur);
        if (!match) {
            if (i == sel->m_basicCount - 1) break; /* 末段必须命中。 */
            if (sel->m_basics[i + 1].m_relationToPrev !=
                    XCssRelation_Ancestor &&
                sel->m_basics[i + 1].m_relationToPrev !=
                    XCssRelation_IndirectAdjacent)
                break;
        }
        if (match ||
            (sel->m_basics[i + 1].m_relationToPrev != XCssRelation_Ancestor &&
             sel->m_basics[i + 1].m_relationToPrev !=
                 XCssRelation_IndirectAdjacent))
            --i;
        if (i < 0) break;
        /* 段 i 与段 i+1 的关系驱动导航。 */
        if (sel->m_basics[i + 1].m_relationToPrev == XCssRelation_Ancestor ||
            sel->m_basics[i + 1].m_relationToPrev == XCssRelation_Parent) {
            cur = (const XObject*)XObject_parent((XObject*)cur);
        } else if (sel->m_basics[i + 1].m_relationToPrev ==
                       XCssRelation_DirectAdjacent ||
                   sel->m_basics[i + 1].m_relationToPrev ==
                       XCssRelation_IndirectAdjacent) {
            cur = XObject_previousSibling(cur);
        }
        if (!cur) {
            match = false;
            break;
        }
        if (!(match ||
              sel->m_basics[i + 1].m_relationToPrev == XCssRelation_Ancestor ||
              sel->m_basics[i + 1].m_relationToPrev ==
                  XCssRelation_IndirectAdjacent))
            break;
    }
    return match;
}

/**
 * @brief      应用控件样式表中的 qproperty-* 声明到对象动态属性（对标
 *             QStyleSheetStyle::setProperties，qstylesheetstyle.cpp
 *             v6.8.3:2655-2714；Qt 在 polish 期执行，:2907-2924）。
 * @details    XGui 等价触发模型：首次命中应用 + 每次样式表重设重置
 *             『已应用』账本（Qt 等价触发点=setStyleSheet→repolish→
 *             polish 重跑 setProperties）。本钩子幂等：账本在位（
 *             动态属性 xgui.qss.qproperty.applied 存在）即早退，防重复
 *             触发；XWidget_setStyleSheet 变更路径负责清账后调用本钩子。
 *             语义逐项对标：
 *             - 采集范围=控件自身样式表文本（应用级/祖先级表中的
 *               qproperty 对标由级联 owner 收口，本钩子不重复覆盖）；
 *             - 每名取最终出现、按最终出现正序写入（:2666-2678 注释
 *               "The final occurrence of each property is authoritative"）；
 *             - 采集过滤：末段带伪元素/伪类的规则不参与（:2661 经
 *               declarations(styleRules(w), QString()) 的过滤，见
 *               xwidget_qpropertySelectorMatches 注释）；
 *             - 写入=对象动态属性（XObject_setProperty），Qt 写
 *               QMetaObject 属性（:2713）；值统一字符串型变体（Qt
 *               default 分支 decl.d->values.at(0).variant 的字符串
 *               口径 :2707；类型映射按现值元类型分派，本库动态属性
 *               无元类型轨，按 XObject_property_const 既有约定以字符串写，
 *               声明级偏差）；
 *             - styleSheet 同值跳过（:2710-2711 递归写护栏同构）；
 *             - Qt 的属性不存在/不可写告警路径（:2683-2690）在本库
 *               无对应——动态属性任意名可写。
 *             @media 内嵌集不参与：规则表只扫 m_rules（m_mediaRules 为
 *             解析存储，widget 口径 Qt 不评估，见 XGui.md G5 定性）。
 * @param      self 目标控件；可为 NULL（无操作）。
 * @return     无返回值。
 */
void XWidget_applyStyleSheetProperties(XWidget* self)
{
    const XString* text;
    XCssStyleSheet sheet;
    bool* ruleHit = NULL;
    XWidgetQPropertyOccur* finals = NULL;
    int ruleCount;
    int total = 0;
    int n = 0;
    int ri;
    int k;
    if (!self) return;
    if (xwidget_qpropertyLedgerApplied(self)) return; /* 防重复触发。 */
    text = self->m_styleSheet;
    if (!text || XString_toUtf8_length(text) == 0)
        return; /* 空表无可应用声明，保持未应用态（不落账）。 */
    XCssStyleSheet_init(&sheet);
    /* 解析失败=空表（解析失败整表弃用口径），后续按零命中收场。 */
    (void)XCssStyleSheet_parse(&sheet, XString_toUtf8(text));
    ruleCount = sheet.m_ruleCount;
    if (ruleCount > 0)
        ruleHit = (bool*)XMalloc_System(sizeof(bool) * (size_t)ruleCount);
    if (ruleHit) {
        for (ri = 0; ri < ruleCount; ++ri) {
            int si;
            int hit = 0;
            for (si = 0; si < sheet.m_rules[ri].m_selectorCount; ++si) {
                if (xwidget_qpropertySelectorMatches(
                        &sheet.m_rules[ri].m_selectors[si],
                        (const XObject*)self)) {
                    hit = 1;
                    break;
                }
            }
            ruleHit[ri] = hit ? true : false;
            if (hit) total += sheet.m_rules[ri].m_declarationCount;
        }
    }
    if (total > 0)
        finals = (XWidgetQPropertyOccur*)XMalloc_System(
            sizeof(XWidgetQPropertyOccur) * (size_t)total);
    if (finals) {
        /* 逆序扫命中规则的声明序列，每名记录最终出现（对标 :2666-2677）。 */
        for (ri = ruleCount - 1; ri >= 0; --ri) {
            int di;
            if (!ruleHit[ri]) continue;
            for (di = sheet.m_rules[ri].m_declarationCount - 1; di >= 0; --di) {
                const char* name = NULL;
                bool seen = false;
                if (!xwidget_qpropertyName(
                        &sheet.m_rules[ri].m_declarations[di], &name))
                    continue;
                for (k = 0; k < n; ++k) {
                    const char* other = NULL;
                    if (xwidget_qpropertyName(
                            &sheet.m_rules[finals[k].m_rule]
                                 .m_declarations[finals[k].m_decl],
                            &other) &&
                        XStrcmp(other, name) == 0) {
                        seen = true;
                        break;
                    }
                }
                if (!seen) {
                    finals[n].m_rule = ri;
                    finals[n].m_decl = di;
                    ++n;
                }
            }
        }
        /* 按最终出现正序写入（finals 逆序收集，反向遍历即正序；对标
         * :2678-2713 "in the order of property final occurrence"）。 */
        for (k = n - 1; k >= 0; --k) {
            const XCssDeclaration* d =
                &sheet.m_rules[finals[k].m_rule].m_declarations[finals[k].m_decl];
            const char* name = NULL;
            const char* value;
            XString nameStr;
            XVariant* v;
            if (!xwidget_qpropertyName(d, &name)) continue;
            value = d->m_value ? XString_toUtf8(d->m_value) : NULL;
            if (!value) continue;
            if (XStrcmp(name, "styleSheet") == 0) {
                /* styleSheet 同值跳过（对标 :2710-2711 递归写护栏）。 */
                XString key;
                XVariant* cur;
                bool same = false;
                XString_init(&key);
                XString_assign_utf8(&key, "styleSheet");
                cur = XObject_property_const((const XObject*)self, &key);
                XClassDeinit((XClass*)&key);
                if (cur && XVariant_type(cur) == XVariantType_String) {
                    /* 字符串变体的 data 是**内嵌 XString 结构体**（非 C 串
                     * 首址）——取 UTF-8 再比（XString_toVariant_utf8 的
                     * 承载口径；旧写法把结构体首址当 C 串比，判定必然
                     * 失真且可能越界读）。 */
                    const XString* curStr =
                        (const XString*)XVariant_data(cur);
                    const char* curText =
                        curStr ? XString_toUtf8(curStr) : NULL;
                    if (curText && XStrcmp(curText, value) == 0) same = true;
                }
                if (same) continue;
            }
            /* 值按 XObject 动态属性既有类型约定以字符串变体写入；
             * 2026-11-11 口径：setProperty **总是**接管 value，返回值是
             * 「是否命中静态属性」⇒ 不再按返回值释放（旧写法会双释放）。 */
            v = XString_toVariant_utf8(value);
            if (!v) continue; /* OOM：跳过该条，不中断其余。 */
            XString_init(&nameStr);
            XString_assign_utf8(&nameStr, name);
            (void)XObject_setProperty((XObject*)self, &nameStr, v);
            XClassDeinit((XClass*)&nameStr);
        }
    }
    if (ruleHit) XFree_System(ruleHit);
    if (finals) XFree_System(finals);
    XCssStyleSheet_clear(&sheet);
    xwidget_qpropertyLedgerMark(self);
}

#endif /* XSTYLE_ON */

#if XSTYLE_ON
XStyle* XWidget_style(const XWidget* self)
{
    if (self && self->m_style) return self->m_style;
    return XStyle_defaultStyle();
}

void XWidget_setStyle(XWidget* self, XStyle* style)
{
    if (!self) return;
    if (self->m_style == style) return;
    if (self->m_style && self->m_polished) XStyle_unpolish_base(self->m_style, self);
    self->m_style = style;
    self->m_styleSet = style ? 1u : 0u;
    /* 对标 QWidget::setStyle：仅对已完成 ensurePolished 的控件重跑 polish；
     * 未 polished 的控件由后续 ensurePolished 统一落地（此时样式链的
     * 依赖项尚未就绪，强行 polish 会命中未初始化的样式槽）。 */
    if (style && self->m_polished) XStyle_polish_base(style, self);
    /* 对标 Qt 6.8 `QWidgetPrivate::setStyle_helper`（qwidget.cpp:2693-2705）：
     * 换样式后向本控件 `QCoreApplication::sendEvent(QEvent::StyleChange)`，
     * QFrame 等以缓存换样式度量的控件靠它重算（QFrame::event →
     * updateStyledFrameWidths）。修复前不发 StyleChange ⇒
     * `XWidget_setStyle(f, fusion)` 后 `frameWidth()` 仍停在旧样式值
     * （2026-11-11 对齐测试 XFrame.styledPanelFollowsStyle 实测）。 */
    {
        XEvent event;
        XEvent_init(&event, XEVENT_TYPE_STYLE_CHANGE);
        XWidget_sendEvent(self, &event);
        XClassDeinit(&event);
    }
    XWidget_update(self);
}
#endif /* XSTYLE_ON */

void XWidget_setStyleSheet(XWidget* self, const XString* styleSheet)
{
    XString* copy;
    XString* old;
    bool changed;
    if (!self) return;
    copy = XWidget_copyString(styleSheet);
    old = self->m_styleSheet;
    if (old && copy)
        changed = !XString_equals(old, copy, XChar_CaseSensitive);
    else
        changed = (old != copy); /* 一个为 NULL、一个非 NULL 视为变化（含置空）。 */
    self->m_styleSheet = copy;
    XWidget_freeString(&old); /* 替换旧值后释放原字符串，避免 setter 重复赋值泄漏。 */
    if (!changed) return;
#if XSTYLE_ON
    /* 控件样式表参与级联（控件源是级联源之一），源文本变化必须废弃样式
       侧渲染规则缓存：单槽缓存按 (对象,状态) 复用且可指进控件源缓存条目
       内规则，不失效则同对象同状态的连续第二次绘制按旧规则取色
       （deferred#4 闭环）。 */
    XStyle_invalidateStyleSheetRenderCache();
    /* qproperty-* 动态属性应用链（对标 Qt setStyleSheet→repolish→polish
       重跑 setProperties）：每次样式表重设先清『已应用』账本，再由应用
       钩子按新文本重新执行首次命中写入（钩子账本在位即幂等早退）。 */
    xwidget_qpropertyLedgerReset(self);
    XWidget_applyStyleSheetProperties(self);
#endif
    /* 对标 Qt QWidget::setStyleSheet（qwidget.cpp v6.8.3）的可见效果：
       规则集变更（含置空回落默认）触发控件自我刷新——Qt 经
       repolish/StyleChange 链路达成的重绘，此处以整控件 update 等价落地。 */
    XWidget_update(self);
}

XFont XWidget_font(const XWidget* self)
{
    /* 深拷贝语义（Phase 3.2 裁定）：XFont 值拷贝共享 XString 指针且
       无引用计数，浅拷贝会在任一持有方 deinit 后留下悬空指针（UAF）。
       返回独立副本，调用方使用后必须 XClassDeinit。
       （2026-10-20 家族串驻留收编注：共享判定由 XFont 内部
       XFont_isSharedFamily 承担——驻留/默认家族串在 XClassCopy 内
       走指针共享、deinit 自动跳删，本契约的"调用方必须 deinit"不变
       且对私有串仍是深拷贝接管；勿据此把本函数改回结构体浅赋值，
       非驻留家族串的 UAF 理由原样成立。） */
    XFont out;
    XFont_init(&out);
    if (!self)
        return out;
    /* 对标 Qt 6.8（qwidget.cpp:4692-4711）：font() 接应用默认字体与
     * 父链解析——控件未显式 setFont 时取最近祖先的字体；链上全无则
     * 回落应用默认字体（XGuiApplication_font）。此前本实现直返
     * m_font（初值 XFont_init），既不接应用默认也不接父链。 */
    {
        const XWidget* w = self;
        while (w) {
            if (w->m_fontSet) {
                XClassCopy(&out, &w->m_font);
                return out;
            }
            if (w->m_isWindow) break;
            w = (const XWidget*)XObject_parent((XObject*)w);
        }
    }
#if XGUIAPPLICATION_ON
    {
        XFont* appFont = XGuiApplication_font();
        if (appFont) {
            XClassCopy(&out, appFont);
            /* [2026-11-22 泄漏根修] XGuiApplication_font 返回**新堆副本**
             * （XGuiApplication.c:1323-1332：XFont_create_ex + copy）⇒
             * 调用方必须释放；此前漏删，每次回退应用字体即漏一个 XFont。 */
            XClassDelete((XClass*)appFont);
            return out;
        }
    }
#endif /* XGUIAPPLICATION_ON */
    XClassCopy(&out, &self->m_font);
    return out;
}

void XWidget_setFont(XWidget* self, const XFont* font)
{
    XFont temp;
    if (!self || !font) return;
    /* [暂时撤除同字体早退做 A/B 对照] 加闸后变频器页给定行高度从 40 涨到
     * 200（换行说明标签的 hfw 高度算错），先回退确认是否本闸所致。 */
    XFont_init(&temp);
    XClassCopy(&temp, font);
    XClassMove(&self->m_font, &temp);
    self->m_fontSet = 1;
    XWidget_updateGeometry(self);
    XWidget_update(self);
    /* 对标 Qt 6.8（qwidget.cpp:4802-4858）：setFont 向子控件传播并逐个
     * 发 FontChange。此前本实现只换自身值 + update → 子控件字体不随之
     * 更新（样式表级联场景字体不生效）。 */
    {
        const XVector* children;
        size_t i;
        size_t n;
        children = XObject_children((XObject*)self);
        n = children ? XVector_size_base((const XContainer*)children) : 0;
        for (i = 0; i < n; ++i) {
            XObject* child = *(XObject**)XVector_at_base(children, (int64_t)i);
            XWidget* cw;
            XEvent event;
            if (!child || !child->m_is_widget) continue;
            cw = (XWidget*)child;
            /* 【批2 fix-verify#1 2026-11-06】两道传播门（对标 Qt 6.8
             * qwidget.cpp:4841-4846 `(!w->isWindow() ||
             * WA_WindowPropagation)` 窗口门）：① 窗口型子控件不随父传播
             * （自有字体域）；② 已显式 setFont 的子控件保持显式值。
             * font() 以 m_fontSet 为显式键走父链解析
             * （qwidget.cpp:4692-4711 口径），继承≠显式——覆写**不得**
             * 置子控件 m_fontSet，否则子控件显式性被永久污染：其显式
             * 设定过的字体被父传播覆盖后，再改回父字体时子控件永远
             * 跳过父链解析直落被污染值。 */
            if (cw->m_isWindow) continue;
            if (cw->m_fontSet) continue;
            XClassCopy(&cw->m_font, &self->m_font);
            XWidget_updateGeometry(cw);
            XWidget_update(cw);
            XEvent_init(&event, XEVENT_TYPE_FONT_CHANGE);
            XWidget_event_base(cw, &event);
        }
    }
    /* [Qt 对齐 qwidget.cpp:4856 setFont_helper] 字体变化投递
     * FontChange：子类 changeEvent 的字体失效分支（XLabel 的
     * label_updateLabel、XLineEdit 同款）此前不可达（死代码）——
     * 标签的 sizeHint 缓存改为内容变化推送后，该分支承载的失效
     * 副作用必须在字体变化时重跑（三路审计·尺寸维度 F3）。 */
    {
        XEvent event;
        XEvent_init(&event, XEVENT_TYPE_FONT_CHANGE);
        XWidget_event_base(self, &event);
    }
}

XFont XWidget_fontMetrics(const XWidget* self)
{
    /* 对标 QWidget::fontMetrics：Qt 返回以 widget->font() 构造的
       QFontMetrics 只读度量对象；本仓库未建立度量类，XPainter_textWidth/
       XPainter_textHeight 等测量接口直接以 XFont 为入参，故按值返回
       字体拷贝作为测量凭据，调用方将其传入上述测量函数完成度量。
       控件未显式 setFont 时即为 XWidget_font 的默认构造字体结果；
       深拷贝契约与 XWidget_font 一致（使用完毕必须 XClassDeinit）。 */
    return XWidget_font(self);
}

XFont XWidget_fontInfo(const XWidget* self)
{
    /* 对标 QWidget::fontInfo：Qt 返回以 widget->font() 交由字体子系统
       解析后的 QFontInfo（反映实际匹配到的家族/样式）；本仓库未建立
       字体替换/匹配引擎，XFont 即光栅化最终使用的字体描述，解析结果
       与控件字体一致，故按 XWidget_fontMetrics 相同的 XFont 值拷贝
       方案返回。深拷贝契约与 XWidget_font 一致（使用完毕必须
       XClassDeinit）。 */
    return XWidget_font(self);
}

/** @brief 惰性调色板写入（Qt 同模型，[内存治理 2026-10-11]）：palette
 *  非 NULL 深拷贝入槽（首次分配 1408B）；NULL 释放槽位回落应用全局
 *  调色板。copy/assign/move/setPalette/deinit 共用，分配失败静默保持
 *  未设态（下次调用重试）。 */
static void xwidget_paletteStore(XWidget* self, const XPalette* palette)
{
#if XPALETTE_ON
    if (!palette) {
        if (self->m_palette) {
            XFree_System(self->m_palette);
            self->m_palette = NULL;
        }
        return;
    }
    if (!self->m_palette) {
        self->m_palette = (XPalette*)XMalloc_System(sizeof(XPalette));
        if (!self->m_palette)
            return; /* 分配失败：保持未设态，回退应用全局调色板。 */
    }
    XPalette_copy(self->m_palette, palette);
#else
    (void)self;
    (void)palette;
#endif /* XPALETTE_ON */
}

XPalette XWidget_palette(const XWidget* self)
{
    XPalette out;
#if !XPALETTE_ON
    (void)self;
    out.m_disabled = 0;
    return out;
#else
    if (!self) {
        XPalette_init_default(&out);
        return out;
    }
    if (self->m_paletteSet && self->m_palette) {
        XPalette_init_default(&out); /* 防御兜底：copy 覆盖全矩阵前先落默认。 */
        XPalette_copy(&out, self->m_palette);
    }
#if XGUIAPPLICATION_ON
    else {
        out = XGuiApplication_palette();
    }
#else
    else {
        XPalette_init_default(&out);
    }
#endif /* XGUIAPPLICATION_ON */
    return out;
#endif /* XPALETTE_ON */
}

void XWidget_setPalette(XWidget* self, const XPalette* palette)
{
#if !XPALETTE_ON
    (void)self; (void)palette;
    return;
#else
    if (!self || !palette) return;
    /* [同值早退 2026-11-08 对齐 QWidgetPrivate::setPalette_helper]
     * Qt 6.8（qwidget.cpp:4629-4633）在调色板与当前完全一致时直接 return，
     * 不 update；本实现此前无条件落盘 + update。业务侧「按状态着色」的
     * 写法（HsfHomePage 的 hsfHomeLabelSetColor：每 200ms 刷新时对 6 路阀
     * 状态标签无条件 setPalette）因此变成固定节拍的重绘源——状态没变也
     * 每拍标一次脏。加上与 Qt 一致的早退后，颜色不变就不产生脏区；
     * 颜色真变时行为不变（store + update）。 */
    if (self->m_palette && XPalette_isEqual(self->m_palette, palette))
        return;
    xwidget_paletteStore(self, palette);
    self->m_paletteSet = 1;
    xwidget_updateIsOpaque(self); /* 背景角色色可能变透明/不透明。 */
    /* 对标 Qt 6.8 `QWidgetPrivate::setPalette_helper`（qwidget.cpp:
     * 4621-4635）：落盘后调 `propagatePaletteChange()`——先向**本控件**
     * sendEvent(QEvent::PaletteChange)，再逐子控件递归解析/派发。
     * 此前本实现只 store+update，PaletteChange 事件全仓无派发点
     * （XFocusFrame 靠该事件同步目标调色板，qfocusframe.cpp:271-273）。
     * 事件经 XWidget_sendEvent 派发（先跑事件过滤器再进 event()）：
     * Qt 的 QCoreApplication::sendEvent 同样先跑过滤器。 */
    {
        XEvent event;
        XEvent_init(&event, XEVENT_TYPE_PALETTE_CHANGE);
        XWidget_sendEvent(self, &event);
    }
    xwidget_propagatePaletteChange(self);
    XWidget_update(self);
#endif /* XPALETTE_ON */
}

XPaletteColorRole XWidget_backgroundRole(const XWidget* self)
{
    const XWidget* w = self;
    if (!self) return XPaletteColorRole_Window;
    /* 对标 Qt 6.8（qwidget.cpp:4386-4398）：backgroundRole() 沿**父链**
     * 上溯，以 NoRole 为「未设置」哨兵；在窗口或 windowType()==
     * SubWindow 处截断，链尾回落 Window。
     * 【批4 fix-verify#18 2026-11-06】此前以 Window 作哨兵（初值
     * 亦 Window，且截断只看 m_isWindow 漏 SubWindow）——显式把角色
     * 设为 Window 的祖先会被误判为「未设置」而继续上溯（父链穿透），
     * SubWindow 子控件也不截断。哨兵改 NoRole（XPalette.h:62，
     * foregroundRole 同款），补 SubWindow 判据；链尾回落 Window
     * 不变，消费方容忍度已核对：XLabel.c:2196 有 NoRole→Window
     * 兜底，XFrame.c:68 / XLabel.c:737 / XWidget.c:1972,4476 的
     * switch/取色链按 Window 默认分支处理，getter 恒不返回 NoRole。 */
    while (w) {
        if (w->m_backgroundRole != XPaletteColorRole_NoRole)
            return w->m_backgroundRole;
        if (w->m_isWindow ||
            XWidget_windowType(w) == XWindowType_SubWindow)
            break;
        w = XWidget_parentWidget(w);
    }
    return XPaletteColorRole_Window;
}

/** @brief 调色板角色变更向下传播 + 派发 PALETTE_CHANGE（对标 Qt
 *         propagatePaletteChange，qwidget.cpp:4421/4486）。 */
static void xwidget_propagatePaletteChange(XWidget* self)
{
    const XVector* children;
    size_t i;
    size_t n;
    if (!self) return;
    children = XObject_children((XObject*)self);
    n = children ? XVector_size_base((const XContainer*)children) : 0;
    for (i = 0; i < n; ++i) {
        XObject* child = *(XObject**)XVector_at_base(children, (int64_t)i);
        XWidget* cw;
        if (!child || !child->m_is_widget) continue;
        cw = (XWidget*)child;
        xwidget_propagatePaletteChange(cw);
        {
            XEvent event;
            XEvent_init(&event, XEVENT_TYPE_PALETTE_CHANGE);
            /* 经 sendEvent 派发（过滤器可见），与 Qt propagatePaletteChange
             * 的 `QCoreApplication::sendEvent(q, &pc)` 同路径。 */
            XWidget_sendEvent(cw, &event);
        }
    }
}

void XWidget_setBackgroundRole(XWidget* self, XPaletteColorRole role)
{
    if (!self) return;
    if (self->m_backgroundRole == role) return;
    self->m_backgroundRole = role;
    xwidget_updateIsOpaque(self); /* 背景角色换 ⇒ 可能影响不透明判定。 */
    /* 对标 Qt 6.8（qwidget.cpp:4421）：setBackgroundRole 后走
     * propagatePaletteChange——向下传播并派发 PALETTE_CHANGE
     * （XEVENT_TYPE_PALETTE_CHANGE，XEventType.h:39 已定义却全库零
     * 派发点）→ 子控件调色板随之更新。 */
    {
        XEvent event;
        XEvent_init(&event, XEVENT_TYPE_PALETTE_CHANGE);
        XWidget_changeEvent_base(self, &event);
    }
    xwidget_propagatePaletteChange(self);
    XWidget_update(self);
}

XPaletteColorRole XWidget_foregroundRole(const XWidget* self)
{
    return self ? self->m_foregroundRole : XPaletteColorRole_NoRole;
}

void XWidget_setForegroundRole(XWidget* self, XPaletteColorRole role)
{
    if (!self) return;
    if (self->m_foregroundRole == role) return;
    self->m_foregroundRole = role;
    /* 对标 Qt 6.8（qwidget.cpp:4486）：setForegroundRole 后同样走
     * propagatePaletteChange。 */
    {
        XEvent event;
        XEvent_init(&event, XEVENT_TYPE_PALETTE_CHANGE);
        XWidget_changeEvent_base(self, &event);
    }
    xwidget_propagatePaletteChange(self);
    XWidget_update(self);
}

/* ==================== 更新使能与背景（对标 QWidget） ==================== */

bool XWidget_updatesEnabled(const XWidget* self)
{
    return self ? (self->m_updatesEnabled != 0) : false;
}

/** @brief setUpdatesEnabled 递归核（对标 Qt
 *         QWidgetPrivate::setUpdatesEnabled_helper，qwidget.cpp:1818-1841）。
 * @details 结构逐条对位 Qt helper：
 *          ① 顶部父禁用守卫（仅使能方向）——父链禁用时子不可越权使能；
 *          ② 状态翻同早退（对照 UpdatesDisabled 位）；
 *          ③ 自置位 + 仅使能方向自 update + 再递归——递归**不预置**子
 *          标志，孙控件由递归核逐层到达（此前预置子标志令递归首行同值
 *          早退，孙控件永不可达）。
 * @note    Qt 逐子门 `attribute = enable ? WA_ForceUpdatesDisabled :
 *          WA_UpdatesDisabled` 中使能方向跳过 ForceUpdatesDisabled 子的
 *          语义依赖 WA_ForceUpdatesDisabled 位——X 暂无该位（缺失随
 *          tree.md E18 联动登记），按现存位裁剪：禁用方向跳过已禁用子
 *          （等价于 helper 的早退语义），使能方向不跳（父守卫已拦住
 *          父禁用链下的越权使能）。 */
static void xwidget_setUpdatesEnabledHelper(XWidget* self, bool enable)
{
    const XVector* children;
    size_t i;
    size_t n;
    if (!self) return;
    /* ① 顶部父禁用守卫（Qt helper 首行，qwidget.cpp:1821-1822）。 */
    if (enable && !self->m_isWindow) {
        XWidget* pw = XWidget_parentWidget(self);
        if (pw && !pw->m_updatesEnabled) return;
    }
    /* ② 状态翻同早退（Qt：enable != testAttribute(WA_UpdatesDisabled)
     * 即无事可做，qwidget.cpp:1824-1825；X 侧位与字段同步翻转）。 */
    if (enable == (bool)self->m_updatesEnabled) return;
    self->m_updatesEnabled = enable ? 1 : 0;
    XWidget_attrSet(&self->m_attributes, XWidgetAttribute_UpdatesDisabled,
                    !enable);
    if (enable)
        XWidget_update(self);
    /* ③ 递归不预置子标志（Qt：qobject_cast 后 !isWindow() &&
     * !testAttribute(attribute) 才递归，qwidget.cpp:1836-1841）。 */
    children = XObject_children((XObject*)self);
    n = children ? XVector_size_base((const XContainer*)children) : 0;
    for (i = 0; i < n; ++i) {
        XObject* child = *(XObject**)XVector_at_base(children, (int64_t)i);
        XWidget* cw;
        if (!child || !child->m_is_widget) continue;
        cw = (XWidget*)child;
        if (cw->m_isWindow) continue; /* 窗口型子控件不递归。 */
        if (!enable && !cw->m_updatesEnabled) continue; /* 已禁用子不重走。 */
        xwidget_setUpdatesEnabledHelper(cw, enable);
    }
}

void XWidget_setUpdatesEnabled(XWidget* self, bool enable)
{
    /* 【批2 fix-verify#2 2026-11-06】按 Qt helper 结构重写：此前实现
     * 三重失效——同值早退 + 先自置位令「父已禁用」守卫恒假（死代码）；
     * 递归前预置子标志令递归首行即早退（孙控件永不可达）；update 只落
     * 自身。对位 Qt 公开入口（qwidget.cpp:7896-7900）的
     * setAttribute(WA_ForceUpdatesDisabled)+helper 两步：X 无
     * WA_ForceUpdatesDisabled（tree.md E18 登记缺失），只走 helper。 */
    xwidget_setUpdatesEnabledHelper(self, enable);
}

bool XWidget_autoFillBackground(const XWidget* self)
{
    return self ? (self->m_autoFillBackground != 0) : false;
}

void XWidget_setAutoFillBackground(XWidget* self, bool enable)
{
    if (!self) return;
    /* [Qt 对齐 2026-11-22] 同值早退（qwidget.cpp:337-338：
     * `if (d->extra->autoFillBackground == enabled) return;`）。
     * autoFill 参与不透明判定，同值重复设置会白算一次
     * updateIsOpaque 并整控件标脏；每拍调用 setter 的纪律要求
     * 显示型 setter 自己判同值（AGENTS.md 重绘脏源红线 8）。 */
    if ((self->m_autoFillBackground != 0) == enable) return;
    self->m_autoFillBackground = enable ? 1 : 0;
    xwidget_updateIsOpaque(self); /* autoFill 是 Qt 不透明判据的一支。 */
    XWidget_update(self);
}

/* ==================== 绘制闭环（对标 QWidget update/repaint） ==================== */

void XWidget_update(XWidget* self)
{
    XRect rect;
    if (!self) return;
    /* 对标 Qt 6.8（qwidget.cpp:11257-11260）：update() 失效的是控件
     * **全幅**矩形 rect()，不是扣除内容边距的 contentsRect。此前本
     * 实现用 m_contentsRect → 含 contentsMargins 的控件（XFrame 等）
     * 刷新不到边距带、旧像素残留。 */
    XRect_init(&rect, 0, 0, self->m_windowRect.width,
               self->m_windowRect.height);
    XWidget_updateRect(self, &rect);
}

void XWidget_updateRect(XWidget* self, const XRect* rect)
{
    if (!self || !rect) return;
    XWidget_addDirty(self, rect);
}

void XWidget_updateRegion(XWidget* self, const XRegion* region)
{
    if (!self || !region) return;
    XWidget_addDirtyRegion(self, region);
}

void XWidget_repaint(XWidget* self)
{
    XRect rect;
    if (!self) return;
    /* 与 XWidget_update 同口径：repaint() 失效控件全幅矩形 rect()。 */
    XRect_init(&rect, 0, 0, self->m_windowRect.width,
               self->m_windowRect.height);
    XWidget_repaintRect(self, &rect);
}

void XWidget_repaintRect(XWidget* self, const XRect* rect)
{
    XRegion region;
    XRect value;
    if (!rect) return;
    value = *rect;
    /* repaintRegion 只读取区域；使用栈上单矩形视图，避免同步重绘也
       产生一次短命的矩形数组分配。 */
    region.rects = &value;
    region.count = XRect_isEmpty(&value) ? 0 : 1;
    region.capacity = 1;
    XWidget_repaintRegion(self, &region);
}

void XWidget_repaintRegion(XWidget* self, const XRegion* region)
{
    XWidget* top;
    if (!self || !region) return;
    /* 对标 Qt 6.8 QWidgetPrivate::repaint（qwidget.cpp:11231-11232）：
     *   `if (!q->isVisible() || !q->updatesEnabled() || r.isEmpty()) return;`
     *   —— repaint() 对隐藏控件是**完全空操作**（同步 paintEvent 也不
     *   派发）。隐藏控件的显隐切换由 XWidget_setVisible 的双向路径
     *   兜底（show 补画 / hide 作废父级区域）。
     *   【批4 missed#7 2026-11-06】补全 updatesEnabled 闸：此前实现
     *   只查 effectiveVisible，而 addDirtyRegionEx 的禁用闸只挡入队，
     *   下方「无原生窗口控件树」分支会无条件 paintTree 同步派发——
     *   冻结态（setUpdatesEnabled(false)）的离屏/无窗配置树仍收到
     *   同步绘制，与注释引用的 Qt 三条件守卫不符。 */
    if (!XWidget_effectiveVisible(self)) return;
    if (!XWidget_updatesEnabled(self)) return;
    XWidget_addDirtyRegion(self, region);
    top = XWidget_topLevel(self);
    if (!top) return;
    /* 无原生窗口的控件树同样需要满足 repaint() 的同步 paintEvent
       语义。此时没有可提交的后备存储，直接在本地坐标递归分派即可。 */
    if (!top->m_isWindow) {
        XWidget_paintTree(self, region);
        return;
    }
    if (top->m_dirty.count <= 0) return;
    XWidget_flushBackingStore(top, &top->m_dirty);
}

/** @brief visibleRegion 计算核：结果写入 out（out 须已初始化）。
 * @details 对标 Qt 6.8（qwidget.cpp:8716-8722 + 1885-1906）：锚点是控件
 *          **全幅**矩形 rect()（0,0,w,h，Qt 语义，与内容边距无关），
 *          沿父链逐级与祖先的全幅矩形 / mask 求交；不可见控件返回空
 *          区域（Qt clipRect 首行 `if (!w->isVisible()) return QRect();`）。
 *          本实现仍不扣除同层不透明兄弟覆盖（Qt 的
 *          subtractOpaqueSiblings），该差异按既有口径保留。
 * @param      self 目标控件。
 * @param      out 结果区域（已初始化）。
 * @param      requireVisible true=不可见时返回空区域（公开 API 口径）；
 *                         false=跳过可见性闸（内部 show 补画路径口径：
 *                         此刻控件尚未置可见，按闸裁剪会丢掉首帧）。 */
static void xwidget_visibleRegionInto(const XWidget* self, XRegion* out,
                                       bool requireVisible)
{
    XRegion next;
    XRegion maskClip;
    const XWidget* node;
    XPoint offset;
    XRect full;
    if (!self || !out) return;
    XRegion_init(&next);
    XRegion_init(&maskClip);
    /* out 须为已初始化对象（内部会交换区域结构体）：清空既有内容。 */
    XRegion_clear(out);
    /* 可见性闸：不可见控件的可见区域为空（对标 Qt clipRect 的
     * `if (!w->isVisible()) return QRect();`）。 */
    if (requireVisible && !XWidget_effectiveVisible(self)) {
        XRegion_deinit(&next);
        XRegion_deinit(&maskClip);
        return;
    }
    /* 锚点：控件全幅矩形（Qt rect() 语义）。 */
    XRect_init(&full, 0, 0, self->m_windowRect.width,
               self->m_windowRect.height);
    XRegion_addRect(out, &full);
    if (self->m_mask.count > 0 && self->m_mask.rects) {
        XRegion_intersectInto(out, &self->m_mask, &maskClip);
        {
            XRegion temp = *out;
            *out = maskClip;
            maskClip = temp;
        }
    }
    XPoint_init(&offset, 0, 0);
    node = (const XWidget*)XObject_parent((XObject*)self);
    if (node) {
        XRegion_translateInline(out, self->m_windowRect.x, self->m_windowRect.y);
        offset.x += self->m_windowRect.x;
        offset.y += self->m_windowRect.y;
    }
    while (node) {
        XRect ancFull;
        XRect_init(&ancFull, 0, 0, node->m_windowRect.width,
                   node->m_windowRect.height);
        XRegion_intersectRectInto(out, &ancFull, &next);
        {
            XRegion temp = *out;
            *out = next;
            next = temp;
        }
        if (node->m_mask.count > 0 && node->m_mask.rects) {
            XRegion_intersectInto(out, &node->m_mask, &maskClip);
            {
                XRegion temp = *out;
                *out = maskClip;
                maskClip = temp;
            }
        }
        if (node->m_isWindow)
            break;
        XRegion_translateInline(out, node->m_windowRect.x, node->m_windowRect.y);
        offset.x += node->m_windowRect.x;
        offset.y += node->m_windowRect.y;
        node = (const XWidget*)XObject_parent((XObject*)node);
    }
    XRegion_translateInline(out, -offset.x, -offset.y);
    XRegion_deinit(&next);
    XRegion_deinit(&maskClip);
}

XRegion XWidget_visibleRegion(const XWidget* self)
{
    XRegion out;
    XRegion_init(&out);
    if (!self) return out;
    xwidget_visibleRegionInto(self, &out, true);
    return out;
}

const XRegion* XWidget_visibleRegion_const(const XWidget* self)
{
    XWidget* widget = (XWidget*)self;
    if (!self) return NULL;
    /* 只读借用版：结果写入控件内部缓存后返回其 const 指针（调用方零
     * malloc/free）。缓存由控件拥有，调用方不得释放/修改；下一次调用
     * 本接口即被覆写。 */
    XRegion_clear(&widget->m_visibleRegionCache);
    xwidget_visibleRegionInto(self, &widget->m_visibleRegionCache, true);
    return &widget->m_visibleRegionCache;
}

/** @brief 子控件随内容平移（对标 QWidgetPrivate::scrollChildren，
 *         qwidget.cpp:198-218 原文）。
 * @details Qt 对**全部非窗口子件**改 crect 并派发 MoveEvent，只有
 *          `setWSGeometry()`（把 crect 同步到该子件自己的原生窗口）被
 *          `WA_WState_Created` 门控；隐藏子件同样平移。X 无「子件原生
 *          窗口几何」这一层（子控件不建平台窗口），故不需要 Created 位
 *          等价物——按 Qt 的可观察语义平移全部非窗口子件即可。
 *          Qt 6.8 + offscreen 实测：200x100 控件里位于 (10,10) 的子控件在
 *          scroll(5,7) 后位于 (15,17)；显式 hide() 的子控件同样从 (10,10)
 *          移到 (15,17)。 */
static void xwidget_scrollChildren(XWidget* self, int dx, int dy)
{
    const XVector* children;
    size_t n;
    size_t ci;
    if (!self) return;
    children = XObject_children((XObject*)self);
    n = children ? XVector_size_base((const XContainer*)children) : 0;
    for (ci = 0; ci < n; ++ci) {
        XObject* child = *(XObject**)XVector_at_base(children, (int64_t)ci);
        XWidget* widget;
        if (!child || !child->m_is_widget) continue;
        widget = (XWidget*)child;
        if (widget->m_isWindow) continue;
        XWidget_move(widget, widget->m_windowRect.x + dx,
                     widget->m_windowRect.y + dy);
    }
}

/** @brief 滚动区域内核：平移裁剪区域并调度重绘（不含子控件平移）。
 * @return 是否真正执行了滚动（前置守卫/零增量/空视口时 false）。
 * @details 对标 Qt 6.8 `QWidgetPrivate::scroll_sys` 的 scrollRect 段；
 *          Qt 经平台后备存储做像素 blit 并只重绘露出带，本适配按任务
 *          裁定简化为「平移裁剪区域 + 调度重绘」——XGui 绘制闭环由
 *          paintEvent 从头重建、无像素 blit 通道，故把目标带与露出带
 *          一并并入脏区，由下一次 PAINT 事件重绘。 */
static bool xwidget_scrollRegion(XWidget* self, int dx, int dy,
                                 const XRect* rect)
{
    XRect view;       /* 滚动裁剪（控件局部，对标 Qt 的 q->rect() / rect）。 */
    XRect dest;       /* 平移后的裁剪区域：接收滚动内容的目标带。 */
    XRect keep;       /* 视口随内容平移后仍留在视口内的矩形。 */
    XRegion full;     /* 视口区域（求差集的被减数）。 */
    XRegion kept;     /* 存留区域（差集的减数）。 */
    XRegion exposed;  /* 滚动露出、必须重绘的区域。 */
    XRegion dirty;    /* 最终并入脏区的区域：目标带 ∪ 露出带。 */
    size_t childCount;
    int i;

    /* 对标 Qt 6.8 `QWidget::scroll`（qwidget.cpp:11089-11093）前置守卫：
     *   if ((!updatesEnabled() && children().size() == 0) || !isVisible())
     *       return;
     * 关键在 `&& children().size()==0`：更新被禁用但**有子控件**时
     * scrollChildren 仍须执行（子件位置不依赖后备存储）。此前本实现
     * 见到 updatesEnabled=false 就整体返回，隐藏页/冻结页的子件不跟随。 */
    if (!self) return false;
    {
        const XVector* children = XObject_children((XObject*)self);
        childCount = children
                         ? XVector_size_base((const XContainer*)children)
                         : 0;
    }
    if ((!self->m_updatesEnabled && childCount == 0) ||
        !XWidget_isVisible(self))
        return false;
    if (dx == 0 && dy == 0) return false;
    /* 区域版：rect 非空时以它为视口（Qt 的 scroll_sys(dx, dy, r) 口径），
       否则回落到控件内容矩形（`scroll(dx,dy)` 的整控件语义）。 */
    if (rect && !XRect_isEmpty(rect))
        view = *rect;
    else
        view = self->m_contentsRect;
    if (XRect_isEmpty(&view)) return false;
    dest = XRect_translated(&view, dx, dy);
    dest = XRect_intersected(&dest, &view);
    keep = XRect_translated(&view, -dx, -dy);
    keep = XRect_intersected(&keep, &view);
    XRegion_init(&full);
    XRegion_init(&kept);
    XRegion_init(&exposed);
    XRegion_init(&dirty);
    XRegion_addRect(&full, &view);
    if (!XRect_isEmpty(&keep)) XRegion_addRect(&kept, &keep);
    XRegion_subtracted(&full, &kept, &exposed);
    if (!XRect_isEmpty(&dest)) XRegion_addRect(&dirty, &dest);
    for (i = 0; i < exposed.count; ++i)
        XRegion_addRect(&dirty, &exposed.rects[i]);
    /* 已挂起在本控件的脏区随内容平移（对标 scrollRect 的脏区平移；
       正常 update 路径脏区即时折算到顶层，此区域通常为空，仅保持
       语义完整）。 */
    XRegion_translateInline(&self->m_dirty, dx, dy);
    XWidget_updateRegion(self, &dirty);
    XRegion_deinit(&full);
    XRegion_deinit(&kept);
    XRegion_deinit(&exposed);
    XRegion_deinit(&dirty);
    return true;
}

void XWidget_scroll(XWidget* self, int dx, int dy)
{
    /* 对标 Qt 6.8 `QWidget::scroll(int,int)`（qwidget.cpp:11089-11104）：
     * 守卫 → `scroll_sys` = **先 scrollChildren 再 scrollRect(q->rect())**。
     * 注意：两参版会移动子控件，三参区域版不会（qwidget.cpp:11116-11120
     * 原文注释 "does not move the children"）。 */
    if (!xwidget_scrollRegion(self, dx, dy, NULL)) return;
    xwidget_scrollChildren(self, dx, dy);
}

void XWidget_scrollRect(XWidget* self, int dx, int dy, const XRect* rect)
{
    /* 对标 Qt 6.8 `QWidget::scroll(int,int,const QRect&)`
     * （qwidget.cpp:11116-11132）：只滚指定区域，**不移动子控件**。
     * 此前本实现复用两参路径尾部，把子控件也一并平移——与 Qt 相反
     * （QScrollArea 等按此重载滚动视口内容时子件会被重复位移）。 */
    (void)xwidget_scrollRegion(self, dx, dy, rect);
}

XBackingStore* XWidget_backingStore(const XWidget* self)
{
#if XBACKINGSTORE_ON && XPLATFORMBACKINGSTORE_ON && XPLATFORMINTEGRATION_ON
    XWidget* top;
    if (!self) return NULL;
    top = self->m_isWindow ? (XWidget*)self : XWidget_topLevel(self);
    return top ? top->m_backingStore : NULL;
#else
    (void)self;
    return NULL;
#endif /* XBACKINGSTORE_ON && XPLATFORMBACKINGSTORE_ON && XPLATFORMINTEGRATION_ON */
}

int XWidget_devType(const XWidget* self)
{
    /* 对标 QPaintDevice::devType 经 QWidget 的继承入口。任务裁定简化：
       有效控件返回 1=Widget（与 XPixmap_devType"有效设备返回 1"的既有
       约定一致）；精确的 XPaintDeviceType 码（内嵌设备为
       XPaintDeviceType_Widget）可经 XWidget_paintDevice() 取设备后调
       XPaintDevice_devType 查询。 */
    return self ? 1 : 0;
}

void* XWidget_paintEngine(const XWidget* self)
{
    /* 【Qt 6.8 语义对齐】对标 QWidget::paintEngine（qwidget.cpp:12598-12621）：
     *   QPaintEngine *QWidget::paintEngine() const {
     *       qWarning("QWidget::paintEngine: Should no longer be called");
     *       ...
     *       return nullptr; //##### @@@
     *   }
     * 该函数在 Qt 中仅供子类覆写，基类入口恒告警并返回 nullptr。X 此前
     * 静默返回内嵌 Raster 引擎描述（非 NULL），与 Qt 相反且会把「仅供
     * 覆写」的入口误当成有效引擎。现按 Qt 语义：打印同等告警并恒返回 NULL。
     * 需要取引擎描述的专有路径改走 XWidget_paintEngineDescriptor（同一
     * 内嵌 m_engine），不要经本入口。 */
    (void)self;
    XPrintf("[xgui] XWidget_paintEngine: QWidget::paintEngine: "
            "Should no longer be called\n");
    return NULL;
}

void* XWidget_paintEngineDescriptor(const XWidget* self)
{
    /* 专有路径（非 Qt API）：取控件内嵌 XPaintDevice 的引擎描述借用指针。
       XWidget_paintEngine 按 QWidget 语义恒告警返回 NULL 后，仍需引擎
       type/isActive/hasFeature 查询的内部调用改走这里；与
       XPaintDevice_paintEngine(XWidget_paintDevice(self)) 是同一对象。 */
#if XPAINTDEVICE_ON
    if (!self) return NULL;
    return &((XWidget*)self)->m_paintDevice.m_engine;
#else
    (void)self;
    return NULL;
#endif /* XPAINTDEVICE_ON */
}

XImage* XWidget_paintImage(const XWidget* self)
{
    /* 离屏重定向优先：XWidget_render/XWidget_grab 绘制子树期间，重定向
       控件的 m_offscreenTarget 即绘制目标，命中后不再回落后备存储。 */
    {
        const XWidget* redirect = xwidget_redirectRoot(self);
        if (redirect) return redirect->m_offscreenTarget;
    }
#if XBACKINGSTORE_ON && XPLATFORMBACKINGSTORE_ON && XPLATFORMINTEGRATION_ON
    XWidget* top;
    XBackingStore* store;
    if (!self) return NULL;
    top = self->m_isWindow ? (XWidget*)self : XWidget_topLevel(self);
    if (!top) return NULL;
    store = top->m_backingStore;
    return store ? XBackingStore_paintImage(store) : NULL;
#else
    (void)self;
    return NULL;
#endif /* XBACKINGSTORE_ON && XPLATFORMBACKINGSTORE_ON && XPLATFORMINTEGRATION_ON */
}

#if XPAINTDEVICE_ON
/** @brief XWidget 绘制设备度量回调（实时读取控件几何）。 */
static int xwidget_paintDeviceMetric(void* userData, int metric)
{
    XWidget* w = (XWidget*)userData;
    if (!w) return 0;
    switch (metric)
    {
        case XPaintDeviceMetric_PdmWidth: return XWidget_width(w);
        case XPaintDeviceMetric_PdmHeight: return XWidget_height(w);
        case XPaintDeviceMetric_PdmWidthMM: return XWidget_width(w) * 25 / 96;
        case XPaintDeviceMetric_PdmHeightMM: return XWidget_height(w) * 25 / 96;
        case XPaintDeviceMetric_PdmNumColors: return 0;
        case XPaintDeviceMetric_PdmDepth: return 32;
        case XPaintDeviceMetric_PdmDpiX:
        case XPaintDeviceMetric_PdmDpiY:
        case XPaintDeviceMetric_PdmPhysicalDpiX:
        case XPaintDeviceMetric_PdmPhysicalDpiY:
            return 96;
        case XPaintDeviceMetric_PdmDevicePixelRatio: return 1;
        case XPaintDeviceMetric_PdmDevicePixelRatioScaled: return 256;
        default: return 0;
    }
}

XPaintDevice* XWidget_paintDevice(const XWidget* self)
{
    if (!self) return NULL;
    return (XPaintDevice*)&((XWidget*)self)->m_paintDevice;
}
#endif /* XPAINTDEVICE_ON */

XPoint XWidget_paintOffset(const XWidget* self)
{
    XPoint offset = XWidget_accumulateOffset(self);
    /* 离屏重定向：绘制偏移换算为"相对重定向控件局部原点 + m_offscreenOrigin"。
       render 的原点为目标绘制偏移 targetOffset；grab 的源矩形取控件全幅，
       原点为 -rectangle.topLeft()（全幅快照时恒为 (0,0)）。命中重定向后
       不再叠加后备存储 paintOrigin——临时快照图像没有绘制原点概念。 */
    {
        const XWidget* redirect = xwidget_redirectRoot(self);
        if (redirect) {
            XPoint base = XWidget_accumulateOffset(redirect);
            offset.x += redirect->m_offscreenOrigin.x - base.x;
            offset.y += redirect->m_offscreenOrigin.y - base.y;
            return offset;
        }
    }
#if XBACKINGSTORE_ON && XPLATFORMBACKINGSTORE_ON && XPLATFORMINTEGRATION_ON
    {
        XBackingStore* store = XWidget_backingStore(self);
        if (store) {
            XPoint origin = XBackingStore_paintOrigin(store);
            offset.x -= origin.x;
            offset.y -= origin.y;
        }
    }
#endif /* XBACKINGSTORE_ON && XPLATFORMBACKINGSTORE_ON && XPLATFORMINTEGRATION_ON */
    return offset;
}

void XWidget_invalidateContentCache(XWidget* self)
{
    if (self) self->m_contentCacheDirty = true;
}

/* ==================== 绘制渲染提示（QPainter::renderHints 的控件级镜像） ==================== */

#if XPAINTER_RENDERHINT_ON
/* C99 编译期断言（MSVC 不认 _Static_assert，AGENTS.md 纪律：负数组长度
 * typedef 两家编译器都生效）：位值必须与 Qt 6.8 QPainter::RenderHint
 * 逐项相同（qpainter.h:51-58），本镜像与 XPainterRenderHints 之间因此
 * 是**零转换的逐位对应**——若任一侧改号，此处编译失败。 */
typedef char xwidget_assert_paintHintBits[
    (XPainterRenderHint_Antialiasing == 0x01u &&
     XPainterRenderHint_TextAntialiasing == 0x02u &&
     XPainterRenderHint_SmoothPixmapTransform == 0x04u &&
     XPainterRenderHint_VerticalSubpixelPositioning == 0x08u &&
     XPainterRenderHint_LosslessImageRendering == 0x40u &&
     XPainterRenderHint_NonCosmeticBrushPatterns == 0x80u) ? 1 : -1];
#endif /* XPAINTER_RENDERHINT_ON */

uint32_t XWidget_paintHints(const XWidget* self)
{
    return self ? self->m_paintHints : 0u;
}

void XWidget_setPaintHints(XWidget* self, uint32_t hints)
{
    if (!self) return;
    /* 同值早退（AGENTS.md §8：推送里每拍都调的 setter 必须自己判同值）。 */
    if (self->m_paintHints == hints) return;
    self->m_paintHints = hints;
    /* 提示直接影响像素（抗锯齿/平滑缩放）：必须标脏，否则画面停在旧
     * 提示渲染结果。隐藏控件上 update 按 Qt 闸不入脏区（无帧可画），
     * show 时整树重绘自然取新提示。 */
    XWidget_update(self);
}

uint32_t XWidget_currentPaintHints(void)
{
    return g_paintHints;
}

void XWidget_applyPaintHints(uint32_t hints, XPainter* painter)
{
    /* 0 = 不干预：保留绘制器缺省 QPainter::TextAntialiasing
       （Qt 6.8 qpainter.cpp:1830 `state->renderHints = TextAntialiasing`）。 */
    if (!painter || hints == 0u) return;
#if XPAINTER_RENDERHINT_ON
    /* 精确集合语义，等价 Qt 的两步位运算
       `setRenderHints(~0, false)` + `setRenderHints(hints, true)`
       （qpainter.cpp:6866-6878：on=true 时 |=、false 时 &= ~）。
       先清全位是关键：只置位时绘制器缺省 TextAntialiasing 会残留，
       声明 {Antialiasing} 实际得到 {Antialiasing|TextAntialiasing}——
       与"控件声明集合 = 控件绘制所用集合"的契约不符。 */
    XPainter_setRenderHints(painter, (XPainterRenderHints)~0u, false);
    XPainter_setRenderHints(painter, (XPainterRenderHints)hints, true);
#else
    (void)painter;
#endif /* XPAINTER_RENDERHINT_ON */
}

bool XWidget_contentCacheUsable(const XWidget* self, int width, int height)
{
    if (!self || !self->m_contentCache || self->m_contentCacheDirty)
        return false;
    return XImage_width(self->m_contentCache) == width &&
           XImage_height(self->m_contentCache) == height;
}

XImage* XWidget_contentCacheImage(const XWidget* self)
{
    return self ? self->m_contentCache : NULL;
}

XImage* XWidget_beginContentCacheFormat(XWidget* self, int width, int height,
                                        XImageFormat format)
{
    if (!self || width <= 0 || height <= 0) return NULL;
    if (self->m_contentCache &&
        XImage_width(self->m_contentCache) == width &&
        XImage_height(self->m_contentCache) == height &&
        XImage_format(self->m_contentCache) == format)
        return self->m_contentCache;
    /* 尺寸变化时复用已有离屏缓存对象：XImage_reinit_ex 先构造临时图像
       再移动替换，失败时保留旧内容，且不会重置堆对象的内存方法/所有权
       标记；不要对已持有数据的对象直接调用 XImage_init_ex（会泄漏旧像素
       并清掉堆标记）。 */
    if (self->m_contentCache) {
        self->m_contentCacheDirty = true;
        if (!XImage_reinit_ex(self->m_contentCache, width, height, format))
            return NULL;
        self->m_contentCacheDirty = true;
        return self->m_contentCache;
    }
    self->m_contentCache = XImage_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    if (!self->m_contentCache)
        return NULL;
    if (!XImage_reinit_ex(self->m_contentCache, width, height, format)) {
        XClassDelete(self->m_contentCache);
        self->m_contentCache = NULL;
        return NULL;
    }
    self->m_contentCacheDirty = true;
    return self->m_contentCache;
}

void XWidget_markContentCacheReady(XWidget* self)
{
    if (self) self->m_contentCacheDirty = false;
}

bool XWidget_drawContentCached(XWidget* self, XPainter* target,
                               int x, int y, int width, int height,
                               XWidgetContentDrawProc drawContent,
                               void* userData)
{
    XImage* cache;
    XPainter cachePainter;
    bool drawn;
    if (!self || !target || width <= 0 || height <= 0 || !drawContent)
        return false;
    /* 缓存像素格式必须与目标设备一致：不一致时 drawImage 走逐像素
       转换+混合慢路径（180x54 实测约 2ms/帧），同格式才命中按行
       memcpy 快速路径。 */
    {
        XImageFormat targetFormat = XImageFormat_ARGB32;
        if (target->m_image) targetFormat = XImage_format(target->m_image);
        cache = XWidget_contentCacheImage(self);
        if (XWidget_contentCacheUsable(self, width, height) && cache &&
            !XImage_isNull(cache) &&
            XImage_format(cache) == targetFormat)
            return XPainter_drawImage(target, cache, x, y);
        cache = XWidget_beginContentCacheFormat(self, width, height,
                                                targetFormat);
    }
    if (cache)
    {
        XPainter cachePainter;
        /* 重渲染语义是"重画整个内容"：必须从全透明画布开始。缓存在
           同尺寸失效重渲染时保留着上一次内容，而内容绘制器的第一笔
           往往是半透明外观（如性能浮层的暗色底板），不清理会让旧内容
           透过半透明像素逐帧残留（性能浮层文字重影的根因）。 */
        XImage_fillRect(cache, NULL, 0u);
        XPainter_init(&cachePainter, NULL);
        if (XPainter_begin_image(&cachePainter, cache))
        {
            /* [fxhints 2026-11-17] 内容缓存是框架在 paintTree 路径自建的
               控件绘制器：控件声明的渲染提示必须先于内容绘制落定（0=不干预），
               否则缓存内容与控件自绘内容的提示集合不一致（同一控件两套
               渲染口径）。 */
            XWidget_applyPaintHints(self->m_paintHints, &cachePainter);
            drawn = drawContent(self, &cachePainter, userData);
            XPainter_end(&cachePainter);
            XPainter_deinit(&cachePainter);
            if (drawn)
            {
                XWidget_markContentCacheReady(self);
                return XPainter_drawImage(target, cache, x, y);
            }
            return false;
        }
        XPainter_deinit(&cachePainter);
    }
    if (XPainter_save(target))
    {
        XPainter_translate(target, (float)x, (float)y);
        drawn = drawContent(self, target, userData);
        XPainter_restore(target);
        return drawn;
    }
    return false;
}

/* ==================== 子树静态层缓存（M6，GPU 场景保留） ====================
 *
 * 目标（「全 GPU」稳态）：静态子树不再每帧提交原语，而是只在**失效帧**
 * 重绘一次到一张离屏画布，其余帧整块回贴——GPU 会话下回贴经既有
 * drawImage 纹理通道（身份缓存命中后=一次 textured quad），子树内的
 * 控件 paintEvent / 字形 / 路径全部零提交。
 *
 * 为什么用 CPU 画布而不是驱动 renderTarget：
 *   · 驱动 pushRenderTarget 的目标是「当前会话」，而静态层重建发生在
 *     窗口帧中途；子控件的每个 paintEvent 各自 begin/end painter，若绑定
 *     到异尺寸画布会走 painterGpuSessionAcquire 的离屏会话分支——每次
 *     begin 上传整幅、每次 end 回读整幅（N 个控件 N 次 2.8MB 往返），
 *     重建成本放大到不可用；软件画布重建则是一次连续 CPU 光栅（与
 *     M4 之前稳态成本同量级，且摊销到失效帧）。
 *   · 正确性：画布从全透明起画、只含子树输出，回贴是预乘 SourceOver，
 *     Porter-Duff Over 结合律保证「缓存 over 目标既有内容」与逐控件直画
 *     等价（与既有 XWidget_drawContentCached / XChartView 静态层同论证）。
 *   · 像素差异：软件字形光栅与 GPU 字形图集在 AA 边缘有既有量化差
 *     （parity draw-text 场景实测 maxChanD≈20，与本缓存无关）；缓存启用
 *     后该子树在 GPU 会话下呈现的是软件字形——与软件后端的同一帧逐位
 *     一致，故跨后端像素锁按「缓存开 SW vs 缓存开 GPU」比对（门禁
 *     gpu_stage_verify 的静态层段）。
 *
 * 失效协议（惰性重建）：
 *   · 自身或任一可见后代的 update()/repaint() 沿父链把启用层的祖先置
 *     m_staticLayerDirty（xwidget_addDirtyRegionEx 单点接线）；
 *   · 显式 XWidget_invalidateStaticLayer（框架不可见的外部状态变化）；
 *   · 控件尺寸变化 / 层画布尺寸不符；
 *   · 命中/重建都发生在下次绘制，set/invalidate 不同步重绘。
 * 预算：进程级 XGUI_STATIC_LAYER_BUDGET_BYTES（缺省 32MB，CPU 画布
 *   4B/px）。超预算的新建/扩容请求被拒绝并回退直画（不阻塞、不换页），
 *   已持有层不受影响。XGUI_STATIC_LAYER=0 进程级关闭（逐位回退直画）。 */

/** @brief 静态层当前占用字节（进程级记账；仅在 UI 线程读写）。 */
static size_t s_staticLayerBytes;
/** @brief 建层次数 / 命中次数（回归与门禁用；XWidget_staticLayerStats）。 */
static unsigned long s_staticLayerBuilds;
static unsigned long s_staticLayerIncrementalBuilds;
static long long s_staticLayerLastRebuildPixels;
static unsigned long s_staticLayerHits;

/** @brief XGUI_STATIC_LAYER 环境开关（缺省开；=0 关闭整条缓存链）。 */
static bool xwidget_staticLayerEnabledByEnv(void)
{
    static int enabled = -1;
    if (enabled < 0)
    {
        const char* value = XSystem_environment("XGUI_STATIC_LAYER");
        enabled = (value && *value && value[0] == '0' && value[1] == 0) ? 0 : 1;
    }
    return enabled != 0;
}

/** @brief 进程级静态层预算（XGUI_STATIC_LAYER_BUDGET_BYTES，缺省 32MB）。 */
static size_t xwidget_staticLayerBudget(void)
{
    static size_t budget = 0;
    if (budget == 0)
    {
        const char* value =
            XSystem_environment("XGUI_STATIC_LAYER_BUDGET_BYTES");
        size_t parsed = 0;
        if (value && *value)
        {
            long v = XStrtol(value, NULL, 10);
            if (v > 0) parsed = (size_t)v;
        }
        budget = parsed > 0 ? parsed : (size_t)32u * 1024u * 1024u;
    }
    return budget;
}

/** @brief 释放层画布并归还预算（idempotent；不改变 enabled 位）。 */
static void xwidget_staticLayerFree(XWidget* self)
{
    if (!self || !self->m_staticLayer) return;
    {
        int bytes = XImage_sizeInBytes(self->m_staticLayer);
        if (bytes > 0 && (size_t)bytes <= s_staticLayerBytes)
            s_staticLayerBytes -= (size_t)bytes;
        else
            s_staticLayerBytes = 0; /* 记账失真兜底：不让负数回绕。 */
    }
    XClassDelete(self->m_staticLayer);
    self->m_staticLayer = NULL;
    self->m_staticLayerDirty = true;
    XRegion_clear(&self->m_staticLayerDirtyRegion);
}

/** @brief 该控件本帧是否允许走静态层（命中或重建）。 */
static bool xwidget_staticLayerApplicable(const XWidget* self)
{
    if (!self || !self->m_staticLayerEnabled) return false;
    if (!xwidget_staticLayerEnabledByEnv()) return false;
    /* 顶层窗口的像素归平台呈现链（后备存储/交换链）管理，层缓存只服务
       普通子树控件。 */
    if (self->m_isWindow) return false;
    /* 重建进行中：renderSubtree 会重入 paintTree，必须直画（否则
       「重建 → 命中自己 → 用旧/空画布」自锁）。 */
    if (self->m_staticLayerBuilding) return false;
    if (self->m_inPaintEvent || !self->m_updatesEnabled) return false;
    /* 图形效果自己会 g grab 源快照并回贴；层缓存与效果链叠加会让效果
       作用域不清（缓存的是效果后结果还是源），显式互斥。 */
    if (self->m_graphicsEffect) return false;
    /* grab/render 的离屏重定向要求直画当前像素（截图/像素锁语义），
       缓存命中会掩盖失效协议缺陷。 */
    if (xwidget_redirectRoot(self)) return false;
    if (XWidget_width(self) <= 0 || XWidget_height(self) <= 0) return false;
    /* 层画布恒 1:1 逻辑像素：物理后备图（dpr>1）下回贴会被基变换放大，
       清晰度与像素锁都不成立，直接回退直画（GPU 窗口会话本身在
       dpr>1 时已禁用，见 flushBackingStore 的 DPR 门禁）。 */
    {
        XImage* target = XWidget_paintImage(self);
        if (target && XImage_devicePixelRatio(target) != 1.0f) return false;
    }
    return true;
}

/**
 * @brief 重建层画布（全透明起画 + 子树离屏重定向）。
 * @return true 画布已就绪（可回贴）；false 预算拒绝/尺寸非法/绘制失败
 *         （调用方回退直画，脏位保留供下次重试）。
 */
static bool xwidget_staticLayerRebuild(XWidget* self)
{
    int width;
    int height;
    size_t need;
    size_t budget;
    size_t prevBytes = 0;
    bool drawn;
    if (!self) return false;
    width = XWidget_width(self);
    height = XWidget_height(self);
    if (width <= 0 || height <= 0) return false;
    need = (size_t)width * (size_t)height * 4u;
    budget = xwidget_staticLayerBudget();
    if (self->m_staticLayer)
        prevBytes = (size_t)XImage_sizeInBytes(self->m_staticLayer);
    /* 预算判定按「替换后的净占用」：扩容超出剩余额度拒绝，同尺寸重建
       不重复占用。超预算的单对象直接拒绝（不淘汰别人的层：静态层是
       显式 opt-in，淘汰会让已启用控件抖动）。 */
    if (need > budget ||
        (need > prevBytes && s_staticLayerBytes > budget - (need - prevBytes)))
        return false;
    if (!self->m_staticLayer)
    {
        self->m_staticLayer = XImage_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
        if (!self->m_staticLayer) return false;
    }
    if (XImage_isNull(self->m_staticLayer) ||
        XImage_width(self->m_staticLayer) != width ||
        XImage_height(self->m_staticLayer) != height ||
        XImage_format(self->m_staticLayer) !=
            XImageFormat_ARGB32_Premultiplied)
    {
        if (!XImage_reinit_ex(self->m_staticLayer, width, height,
                              XImageFormat_ARGB32_Premultiplied))
            return false;
    }
    if (prevBytes <= s_staticLayerBytes)
        s_staticLayerBytes -= prevBytes;
    else
        s_staticLayerBytes = 0; /* 记账失真兜底（同 free）。 */
    {
        int actual = XImage_sizeInBytes(self->m_staticLayer);
        if (actual > 0) s_staticLayerBytes += (size_t)actual;
    }
    /* 重渲染语义是「重画整个子树」：必须从全透明画布开始，否则同尺寸
       失效重建时半透明外观会叠在旧内容上（同 XWidget_drawContentCached
       的清理口径；fillRect 同时把 XImage 内容版本推进一代，GPU 纹理身份
       缓存据此丢弃旧纹理——见 XImage_contentVersion）。 */
    XImage_fillRect(self->m_staticLayer, NULL, 0u);
    self->m_staticLayerBuilding = true;
#if XPLATFORMINTEGRATION_ON && XGPU_ON
    /* 限定软件光栅：层画布尺寸通常与窗口 FBO 不同，见段头「为什么用
       CPU 画布」。作用域严格配对，弹出后窗口帧保持原状态。 */
    XGpuRenderBackend_pushSoftwareOnly();
#endif
    /* 层画布是「整棵可见子树」的缓存 ⇒ 渲染含子控件；重定向根的自身遮罩
       参与求交（层内容与回贴同口径被遮罩裁剪）。
       【DrawWindowBackground 2026-11-26】层画布是**子树输出 over 透明**
       （增量重建先清透明再逐矩形重画），不能把窗口背景烘进缓存——否则
       回贴会把「父级/顶层已铺的底」覆盖成本控件 Window 色（透明子控件
       在异色父容器上变窗色）。故内部取图不带 DrawWindowBackground 位，
       与 Qt 效果源 pixmap() 的 `render(..., DrawChildren)` 同口径
       （qwidget.cpp:5872-5873）。 */
    drawn = xwidget_renderSubtree(self, self->m_staticLayer, 0, 0,
                                  (XWidgetRenderFlags)
                                      XWidgetRenderFlag_DrawChildren,
                                  false);
#if XPLATFORMINTEGRATION_ON && XGPU_ON
    XGpuRenderBackend_popSoftwareOnly();
#endif
    self->m_staticLayerBuilding = false;
    if (!drawn) return false;
    self->m_staticLayerDirty = false;
    XRegion_clear(&self->m_staticLayerDirtyRegion);
    ++s_staticLayerBuilds;
    s_staticLayerLastRebuildPixels = (long long)width * (long long)height;
    return true;
}

/**
 * @brief 增量重建：只清/重画层的局部失效矩形。
 * @details 失效来源是**后代控件**的可见更新（自身更新走整层失效）。每个
 *          矩形先清透明再按该矩形派发子树——paintTree 逐矩形派发 +
 *          表面裁剪保证矩形外像素不被触碰，层其余部分保持上一版内容。
 *          与部分重绘的裁剪纪律同源（控件不得越出事件矩形；越界绘制在
 *          正常重绘里同样会被框架裁剪）⇒ 增量结果与整层重建逐位一致。
 *          任一矩形绘制失败即升级为整层失效（下一帧全量重建），本帧回退
 *          直画（不产出半更新层）。GPU 会话下按段限定软件光栅（同全量）。
 * @return true 已增量更新；false 失败（整层已置脏，调用方回退直画）。
 */
static bool xwidget_staticLayerRebuildIncremental(XWidget* self)
{
    int i;
    long long pixels = 0;
    bool ok = true;
    XRegion work; /**< 本次要重建的矩形（快照）；绘制期间新到的失效进入
                   *   已清空的 m_staticLayerDirtyRegion，构建完成后再拼接，
                   *   不会被"清空失效区"误删（漏掉会在下一帧表现为陈旧）。 */
    if (!self || !self->m_staticLayer) return false;
    if (self->m_staticLayerDirtyRegion.count <= 0) return true;
    work = self->m_staticLayerDirtyRegion;
    XRegion_init(&self->m_staticLayerDirtyRegion);
    self->m_staticLayerBuilding = true;
#if XPLATFORMINTEGRATION_ON && XGPU_ON
    XGpuRenderBackend_pushSoftwareOnly();
#endif
    for (i = 0; i < work.count; ++i)
    {
        XRect r = work.rects[i];
        XRect bounds;
        XRect_init(&bounds, 0, 0, XImage_width(self->m_staticLayer),
                   XImage_height(self->m_staticLayer));
        r = XRect_intersected(&r, &bounds);
        if (r.width <= 0 || r.height <= 0) continue;
        /* 清透明再重画：层是子树输出 over 透明，局限重画必须从透明底起，
           否则半透明外观会叠在旧内容上（同全量重建的清理口径）。
           flags/回填与全量重建同款（层画布不烘窗口背景）。 */
        XImage_fillRect(self->m_staticLayer, &r, 0u);
        if (!xwidget_renderSubtreeRegion(self, self->m_staticLayer, 0, 0, &r,
                                         (XWidgetRenderFlags)
                                             XWidgetRenderFlag_DrawChildren,
                                         false))
        {
            ok = false;
            break;
        }
        pixels += (long long)r.width * (long long)r.height;
    }
#if XPLATFORMINTEGRATION_ON && XGPU_ON
    XGpuRenderBackend_popSoftwareOnly();
#endif
    self->m_staticLayerBuilding = false;
    XRegion_deinit(&work);
    if (!ok)
    {
        /* 失败升级整层：绘制期新到的失效由下一帧全量重建兜住。 */
        self->m_staticLayerDirty = true;
        XRegion_clear(&self->m_staticLayerDirtyRegion);
        return false;
    }
    ++s_staticLayerBuilds;
    ++s_staticLayerIncrementalBuilds;
    s_staticLayerLastRebuildPixels = pixels;
    return true;
}

/** @brief 把层画布整块回贴到本控件在目标中的位置（裁剪到本帧脏矩形）。 */
static bool xwidget_staticLayerBlit(XWidget* self, const XRect* clip)
{
    XImage* target;
    XPainter painter;
    XPoint offset;
    bool drawn = false;
    if (!self || !self->m_staticLayer) return false;
    target = XWidget_paintImage(self);
    if (!target || XImage_isNull(target)) return false;
    offset = XWidget_paintOffset(self);
    XPainter_init(&painter, NULL);
    if (XPainter_begin_image(&painter, target))
    {
        /* 坐标顺序：先平移后设裁剪（裁剪在逻辑域按子控件本地坐标给出，
           平移后自动映射到目标设备坐标）。表面裁剪仍叠加生效，回贴不会
           越出 flush 的脏区/父客户区。 */
        XPainter_translate(&painter, (float)offset.x, (float)offset.y);
        if (clip)
            XPainter_setClipRect(&painter, clip,
                                 XPainterClipOperation_ReplaceClip);
        drawn = XPainter_drawImage(&painter, self->m_staticLayer, 0, 0);
        XPainter_end(&painter);
    }
    XPainter_deinit(&painter);
    return drawn;
}

/** @brief 本控件及启用层的祖先全部置脏（update 链单点调用）。
 *  @details 逐层语义：
 *           · 失效者**就是**启用层控件：自身内容可能整体变化（自绘/几何/
 *             属性），置整层失效；
 *           · 失效者是后代：把它的当前矩形（映射到层坐标、与层边界求交）
 *             并入该层的局部失效区，下一次绘制只清/重画这些矩形（增量）。
 *             该口径与框架部分重绘的裁剪纪律同源：paintTree 逐矩形派发 +
 *             表面裁剪，事件矩形外像素不被触碰。
 *           局部区超过 XW_STATIC_LAYER_DIRTY_RECT_MAX 个矩形时升级为整层
 *           重建（区域运算成本/像素局部性都不再划算）。
 *           层尚未建成（整层已脏/无画布）时无需累积局部矩形（全量重建会
 *           覆盖）。 */
#define XW_STATIC_LAYER_DIRTY_RECT_MAX 16
static void xwidget_staticLayerInvalidateAncestors(XWidget* self)
{
    XWidget* node;
    bool anyLayer = false;
    for (node = self; node; node = XWidget_parentWidget(node))
    {
        if (node->m_staticLayerEnabled) { anyLayer = true; break; }
    }
    if (!anyLayer) return; /* 未启用静态层：热路径零额外成本（仅比较）。 */
    for (node = self; node; node = XWidget_parentWidget(node))
    {
        XRect rect;
        XRect bounds;
        XPoint local;
        XPoint origin;
        if (!node->m_staticLayerEnabled) continue;
        if (node == self)
        {
            node->m_staticLayerDirty = true;
            XRegion_clear(&node->m_staticLayerDirtyRegion);
            continue;
        }
        if (node->m_staticLayerDirty || !node->m_staticLayer) continue;
        XPoint_init(&local, 0, 0);
        origin = XWidget_mapTo(self, node, &local);
        XRect_init(&rect, origin.x, origin.y, XWidget_width(self),
                   XWidget_height(self));
        XRect_init(&bounds, 0, 0, XWidget_width(node), XWidget_height(node));
        rect = XRect_intersected(&rect, &bounds);
        if (rect.width <= 0 || rect.height <= 0) continue;
        XRegion_addRect(&node->m_staticLayerDirtyRegion, &rect);
        if (node->m_staticLayerDirtyRegion.count >
            XW_STATIC_LAYER_DIRTY_RECT_MAX)
        {
            XRegion_clear(&node->m_staticLayerDirtyRegion);
            node->m_staticLayerDirty = true;
        }
    }
}

void XWidget_setStaticLayerEnabled(XWidget* self, bool enabled)
{
    if (!self) return;
    if (!enabled)
    {
        if (!self->m_staticLayerEnabled && !self->m_staticLayer) return;
        self->m_staticLayerEnabled = false;
        xwidget_staticLayerFree(self);
        /* 恢复直画：本控件全幅重绘一次（层内容不再参与呈现）。 */
        XWidget_update(self);
        return;
    }
    if (self->m_staticLayerEnabled) return;
    if (self->m_isWindow) return; /* 顶层窗口像素归平台呈现链。 */
    self->m_staticLayerEnabled = true;
    self->m_staticLayerDirty = true;
    XRegion_clear(&self->m_staticLayerDirtyRegion);
    /* 启用即刻排一次重绘：首帧建立层画布（惰性，不在本调用内绘制）。 */
    XWidget_update(self);
}

bool XWidget_isStaticLayerEnabled(const XWidget* self)
{
    return self && self->m_staticLayerEnabled;
}

void XWidget_invalidateStaticLayer(XWidget* self)
{
    if (!self) return;
    if (!self->m_staticLayerEnabled && !self->m_staticLayer) return;
    self->m_staticLayerDirty = true;
    XRegion_clear(&self->m_staticLayerDirtyRegion);
    XWidget_update(self);
}

void XWidget_staticLayerStats(XWidgetStaticLayerStats* out)
{
    if (!out) return;
    out->m_builds = s_staticLayerBuilds;
    out->m_incrementalBuilds = s_staticLayerIncrementalBuilds;
    out->m_lastRebuildPixels = s_staticLayerLastRebuildPixels;
    out->m_hits = s_staticLayerHits;
    out->m_bytes = s_staticLayerBytes;
}

void XWidget_resetStaticLayerStats(void)
{
    s_staticLayerBuilds = 0;
    s_staticLayerIncrementalBuilds = 0;
    s_staticLayerLastRebuildPixels = 0;
    s_staticLayerHits = 0;
}

/* ---- 整树帧耗时（性能悬浮层「帧耗时」口径）----
 * paintTree 是「本控件 + 全部可见子控件」的唯一绘制入口：顶层 paintEvent
 * 只覆盖顶层自身的绘制，子控件随后在递归里画。性能悬浮层若在顶层
 * paintEvent 前后取时，读数只含顶层自身背景填充（实测恒 0.00ms），无法
 * 反映组合界面的真实绘制成本。这里在**最外层根调用**两端取时，把耗时留给
 * 下一次顶层 paintEvent 读取（XWidget_lastPaintTreeUsecs）；顶层
 * paintEvent 发生在本次树起点，读到的必然是上一帧的完整耗时。
 * 只对原生顶层窗口的根调用记账：离屏 grab/render 经 redirectRoot 重定向的
 * 子树绘制不是上屏帧，不参与统计（其 m_isWindow 根虽真，但 redirect 非空）；
 * 子控件级的 repaint/离屏渲染根调用也不记账（m_isWindow=0），避免把局部
 * 重绘成本误当成整窗帧耗时。 */
static int            s_paintTreeDepth;
static const XWidget* s_lastPaintTreeRoot;
static int64_t        s_lastPaintTreeUsecs;

static void XWidget_paintTree(XWidget* widget, const XRegion* region)
{
    int64_t startUsecs = 0;
    int64_t startMs = 0;
    bool record = false;
    if (!widget || !region || region->count <= 0) return;
    if (s_paintTreeDepth == 0) {
        record = widget->m_isWindow && !xwidget_redirectRoot(widget);
        if (record) {
            /* 起点先记；getter 在树绘制期间读到的仍是上一帧值。 */
            startUsecs = XDateTime_currentNSecsSinceEpoch() / 1000;
            startMs = XDateTime_currentMSecsSinceEpoch();
            s_lastPaintTreeRoot = widget;
        }
    }
    ++s_paintTreeDepth;
    xwidget_paintTreeRec(widget, region);
    --s_paintTreeDepth;
    if (record) {
        int64_t endMs = XDateTime_currentMSecsSinceEpoch();
        s_lastPaintTreeUsecs =
            XDateTime_currentNSecsSinceEpoch() / 1000 - startUsecs;
        s_lastPaintTreeRoot = widget;
        {
            static int s_ptTrace = -1;
            static long s_ptSerial;
            if (s_ptTrace < 0)
                s_ptTrace = XSystem_environment("XHSF_PTREE_TRACE") ? 1 : 0;
            if (s_ptTrace)
                XPrintf("[ptree] #%ld root=0x%p %dx%d rects=%d r0=%d,%d %dx%d %lldus ms=%lld\n",
                        ++s_ptSerial, (void*)widget,
                        XWidget_width(widget), XWidget_height(widget),
                        (int)region->count,
                        region->rects ? region->rects[0].x : -1,
                        region->rects ? region->rects[0].y : -1,
                        region->rects ? region->rects[0].width : -1,
                        region->rects ? region->rects[0].height : -1,
                        (long long)s_lastPaintTreeUsecs,
                        (long long)(endMs - startMs));
        }
    }
}

int64_t XWidget_lastPaintTreeUsecs(const XWidget* self)
{
    if (!self || s_lastPaintTreeRoot != self) return 0;
    return s_lastPaintTreeUsecs;
}

/**
 * @brief 离屏重定向根的窗口背景回填（对标 Qt
 *        QWidgetPrivate::paintBackground 的 DrawAsRoot 分支，
 *        qwidget.cpp:2288-2303）。
 * @details Qt 的 render/grab 把 QWidget::DrawWindowBackground 映射为
 *          DrawWidgetFlags::DrawAsRoot（qwidget.cpp:5724-5725），drawWidget
 *          在派发 paintEvent **之前**对该根控件用 palette Window 刷
 *          fillRegion(toBePainted)（qwidget.cpp:2288-2303）——与
 *          autoFillBackground 无关，autoFillBackground=false 时同样生效
 *          （qwidget.cpp:5084-5086 的枚举文档）。X 侧把填充放在
 *          paintTreeRec 的 paintEvent 派发点，`region` 已经过重定向根的
 *          遮罩求交（IgnoreMask 例外）与多矩形拆分 ⇒ 填充范围与 Qt 的
 *          toBePainted 同域。
 * @param      self 重定向根控件；不可为 NULL。
 * @param      region 控件本地坐标的本次绘制区域（paintRegion）。
 * @note       只对**重定向根**调用：Qt 递归子控件时传 `flags & ~DrawAsRoot`
 *             （qwidget.cpp:5655），子控件不参与该回填；效果分支在
 *             paintBackground 之前返回（qwidget.cpp:5488-5521），因此带启用
 *             中效果的根不走到本函数（与 Qt 同域）。
 *             Qt 在 autoFillBackground 且 backgroundRole 刷不透明时跳过
 *             Window 回填（随后 autoFill 填充铺满同一区域，qwidget.cpp:
 *             2288-2293）；跳过判定由调用点按同一条件做。
 *             X 调色板存纯色（无 QBrush 纹理），等价于 Qt 的纯色刷。
 */
static void xwidget_fillRedirectWindowBackground(XWidget* self,
                                                 const XRegion* region)
{
#if !XPALETTE_ON
    (void)self;
    (void)region;
#else
    XImage* image;
    XPalette palette;
    XColor color;
    XPoint offset;
    float fillDpr;
    int i;
    if (!self || !region || region->count <= 0) return;
    image = XWidget_paintImage(self);
    if (!image || XImage_isNull(image)) return;
    palette = XWidget_palette(self);
    color = XPalette_color(&palette, XPaletteColorGroup_Active,
                           XPaletteColorRole_Window);
    /* 与默认绘制槽/顶层预填底同源：paintOffset 把控件局部坐标换算到
       绘制目标（离屏期间 = m_offscreenOrigin），DPR 感知画布再 ×dpr 映射到
       物理像素（dpr=1 的公开 render 画布逐位不变）。 */
    offset = XWidget_paintOffset(self);
    fillDpr = XImage_devicePixelRatio(image);
    if (!(isfinite((double)fillDpr) && fillDpr > 0.0f)) fillDpr = 1.0f;
    for (i = 0; i < region->count; ++i)
    {
        XRect r = region->rects[i];
        r.x += offset.x;
        r.y += offset.y;
        if (fillDpr != 1.0f)
            r = xwidget_mapRectToDevice(&r, fillDpr);
        XImage_fillRect(image, &r, XColor_rgba(&color));
    }
#endif /* XPALETTE_ON */
}

/**
 * @brief 递归绘制控件树：region 为控件本地坐标脏区，裁剪后平移递归子控件。
 * @details Qt 语义根修（14.122）：PAINT 事件携带的矩形 R 是脏区外接框
 *          （XPaintEvent_init 取 boundingRect），凡按自身 paint rect 涂写
 *          的父级（样式面板、autoFillBackground、demo 静态 tile memcpy）
 *          都会把 R 内后代旧像素一并抹掉；因此与 R 相交的后代必须以
 *          R∩自身 为裁剪完整重绘，否则被抹像素残缺到其后代下次自我更新。
 *          多矩形区域先逐矩形拆分派发：每棵子树的 PAINT 只携带单一矩形，
 *          外接框==矩形本身，父级可涂写范围与后代重绘范围严格闭合。 */
static void xwidget_paintTreeRec(XWidget* widget, const XRegion* region)
{
    const XVector* children;
    XRegion maskClipped;
    XRegion clipped;
    const XRegion* paintRegion;
    const XWidget* redirectRoot;
    XWidgetRenderFlags redirectFlags;
    bool isRedirectRoot;
    size_t n;
    size_t i;
    if (!widget || !region || region->count <= 0) return;
    /* 控件自身遮罩参与所有绘制裁剪：遮罩外像素不进入 paintEvent 与后代。
     * 【RenderFlags 2026-11-26】对标 Qt 6.8 的触发面是**重定向根自身**
     * 的 IgnoreMask（qwidget.cpp:5404-5405 `if (!(renderFlags &
     * QWidget::IgnoreMask) && extra && extra->hasMask) toBePainted &=
     * extra->mask;` —— prepareToRender 只对传入的控件求交一次）；**后代**
     * 遮罩恒生效（QWidgetPrivate::paintSiblingsRecursive qwidget.cpp:
     * 5774/5791 每次 `wRegion &= wd->extra->mask`；效果源 qwidget.cpp:
     * 5824 同款）。此前实现「离屏重定向生效（任意后代）即跳过遮罩」既
     * 漏掉 render 缺省按遮罩裁剪，又让 grab 连后代遮罩一起忽略。
     * grab/grab_2 显式传 IgnoreMask（qwidget.cpp:5246）⇒ 抓图仍是整幅。 */
    redirectRoot = xwidget_redirectRoot(widget);
    isRedirectRoot = (redirectRoot == widget);
    redirectFlags = xwidget_redirectFlags(redirectRoot);
    paintRegion = region;
    XRegion_init(&maskClipped);
    XRegion_init(&clipped);
    if (widget->m_mask.count > 0 && widget->m_mask.rects &&
        !(isRedirectRoot &&
          (redirectFlags & (XWidgetRenderFlags)XWidgetRenderFlag_IgnoreMask))) {
        XRegion_intersectInto(region, &widget->m_mask, &maskClipped);
        if (maskClipped.count <= 0) {
            XRegion_deinit(&maskClipped);
            XRegion_deinit(&clipped);
            return;
        }
        paintRegion = &maskClipped;
    }
    if (paintRegion->count > 1) {
        XRegion single;
        int r;
        XRect savedClip;
        XImage* clipImg;
        int hadSaved = 0;
        XPoint devOff;
        float clipDpr;
        /* 遮罩求交可能重新引入多矩形：此处再拆，保证进入本控件的
           PAINT 恒携带单一矩形（递归重入遮罩裁剪为幂等交集）。
           擦白家族根修（2026-09-28）：拆分期间每个矩形组都会重发一次
           本控件的 paintEvent。paintEvent 的绘制契约是"只画事件区域"
           （对标 Qt systemClip 语义），但控件若越界重绘（如以自身全幅
           背景/整窗基底清屏，demo_paintScene 无缓存路径即如此），后一
           矩形组的重绘会把前一矩形组刚画好的内容整片抹掉；该抹除落在
           本帧持续的后备存储里，flush 又按全部矩形提交，最终表现为
           「切页/滚动后内容区+状态栏整片擦白且空闲不自愈」。修法：拆
           分期间把表面裁剪收窄到当前矩形，任何越界绘制都被钳制在本次
           事件区域内；拆分完成后恢复区域并集，后续矩形组各自再收窄。
           [逐矩形上屏 2026-10-30] 拆分派发成为**常态路径**（多矩形脏
           区不再收拢为包围盒）：表面裁剪逐块收窄 ⇒ 矩形间隙像素不被触
           碰 ⇒ 「绘制像素集 == 提交像素集」恒等（提交亦按 region 逐块
           提交），双缓冲两块内容不分叉。 */
        clipImg = g_paintTargetImage;
        /* [RenderFlags 2026-11-26] 离屏渲染也要按区域收窄表面裁剪：重定向
           根的遮罩求交（或后代遮罩）产生多矩形时，若仍按「上屏派发」取
           g_paintTargetImage（离屏期间为空）就不装裁剪 ⇒ 越界自绘的控件
           会把遮罩外像素写进快照（Qt 的 systemClip=toBePainted 语义缺
           失）。回落到重定向目标图像（XWidget_paintImage 对重定向根与后代
           都返回它，devOff 同源于 XWidget_paintOffset，dpr 取该图像标签）
           ——非重定向的非上屏派发保持原样（clipImg 仍为空 ⇒ 不装裁剪）。 */
        if (!clipImg && xwidget_redirectRoot(widget))
            clipImg = XWidget_paintImage(widget);
        /* 保存调用方的表面裁剪并原样恢复（不重算包围盒：重算会丢掉
           调用方更紧的裁剪，且旧口径在深层拆分时用的是**局部坐标**的
           包围盒，与表面裁剪的设备坐标口径不同源）。 */
        if (XPainter_surfaceClipRect()) {
            savedClip = *XPainter_surfaceClipRect();
            hadSaved = 1;
        }
        /* 逐块裁剪矩形须是**设备坐标**：paintRegion 的矩形是本控件的
           局部坐标，设备坐标 = 局部 + 本控件绘制偏移（离屏重定向时
           XWidget_paintOffset 给出目标图像内的原点）。 */
        devOff = XWidget_paintOffset(widget);
        /* [DPR 对齐 2026-11-09] 逐块裁剪矩形 = 逻辑局部 + 逻辑 paintOffset
         * （paintOrigin 已 ÷dpr 归逻辑），后备图像物理尺寸时须 ×dpr 才是
         * 设备像素。dpr 取目标图像标签：DPR 感知的 grab 快照画布
         * （2026-11-12）同式成立；离屏重定向期间本函数从 g_paintTargetImage
         * 取图（仅上屏 flush 派发期间非空），grab/render 的重定向画布
         * 不经此路径。savedClip 恢复不经映射——它是上一次
         * setSurfaceClipRect 存下的设备域原值。 */
        clipDpr = clipImg ? XImage_devicePixelRatio(clipImg) : 1.0f;
        XRegion_init(&single);
        for (r = 0; r < paintRegion->count; ++r) {
            XRect devRect;
            XRegion_clear(&single);
            XRegion_addRect(&single, &paintRegion->rects[r]);
            if (clipImg) {
                devRect = paintRegion->rects[r];
                devRect.x += devOff.x;
                devRect.y += devOff.y;
                if (clipDpr != 1.0f)
                    devRect = xwidget_mapRectToDevice(&devRect, clipDpr);
                XPainter_setSurfaceClipRect(&devRect, clipImg);
            }
            XWidget_paintTree(widget, &single);
        }
        if (clipImg) {
            if (hadSaved)
                XPainter_setSurfaceClipRect(&savedClip, clipImg);
            else
                XPainter_clearSurfaceClipRect();
        }
        XRegion_deinit(&single);
        XRegion_deinit(&clipped);
        XRegion_deinit(&maskClipped);
        return;
    }
    /* 子树静态层（M6）：命中/重建成功后整块回贴并跳过本控件 paintEvent
       与全部后代派发——这是「静态子树零原语提交」的唯一入口。条件与
       预算/DPR/重定向口径统一在 xwidget_staticLayerApplicable 内。 */
    if (xwidget_staticLayerApplicable(widget))
    {
        bool layerOk;
        bool needFull = widget->m_staticLayerDirty ||
            !widget->m_staticLayer ||
            XImage_width(widget->m_staticLayer) !=
                XWidget_width(widget) ||
            XImage_height(widget->m_staticLayer) !=
                XWidget_height(widget);
        if (needFull)
        {
            layerOk = xwidget_staticLayerRebuild(widget);
        }
        else if (widget->m_staticLayerDirtyRegion.count > 0)
        {
            /* 后代局部更新：只清/重画失效矩形（整层其余像素保持）。 */
            layerOk = xwidget_staticLayerRebuildIncremental(widget);
        }
        else
        {
            ++s_staticLayerHits;
            layerOk = true;
        }
        if (layerOk &&
            xwidget_staticLayerBlit(widget, &paintRegion->rects[0]))
        {
            XRegion_deinit(&clipped);
            XRegion_deinit(&maskClipped);
            return;
        }
        /* 重建/回贴失败：本帧回退直画（层画布与脏位保留，下次重试）；
           直画路径与未启用静态层逐位一致。 */
    }
    /* 效果挂接渲染段（对标 Qt drawWidget 的 graphics effect 分支）：控件
       携带启用中的效果时，本控件+可见子树改走离屏效果管线（source 快照
       →效果处理→回贴），成功即完成本子树绘制并跳过常规派发；失败（无
       绘制目标/快照失败等）回退常规路径。
       【RenderFlags 2026-11-26】重定向根缺 DrawChildren 时**绕开**本快
       路径：效果源快照按 DrawChildren 渲染整棵子树（含子控件），回贴会把
       子控件一并带入，与「只画控件自身」矛盾（与静态层回贴在
       xwidget_staticLayerApplicable 的 `xwidget_redirectRoot` 早退同款
       理由）。仅本控件 paintEvent 的常规派发保留。 */
    if (widget->m_updatesEnabled && !widget->m_inPaintEvent &&
        widget->m_graphicsEffect &&
        !(isRedirectRoot &&
          !(redirectFlags &
            (XWidgetRenderFlags)XWidgetRenderFlag_DrawChildren)) &&
        xwidget_drawWithGraphicsEffect(widget, paintRegion)) {
        XRegion_deinit(&clipped);
        XRegion_deinit(&maskClipped);
        return;
    }
    /* 【DrawWindowBackground 2026-11-26】对标 Qt drawWidget 的 paintBackground
     * 调用（qwidget.cpp:2288-2303）：重定向根在 paintEvent **之前**按
     * DrawAsRoot 用 palette Window 刷回填本次绘制区域。触发链与 Qt 同源：
     *   - DrawWindowBackground 位由公开 render 入口映射（qwidget.cpp:
     *     5724-5725；缺省开启，qwidget.cpp:5084-5086）；
     *   - 只有重定向根参与（Qt 递归子控件时 `flags & ~DrawAsRoot`，
     *     qwidget.cpp:5655；此处 isRedirectRoot 判据同域）；
     *   - 内部取图（grab 快照/静态层/效果源）不带内部位 ⇒ 不回填
     *     （见 XWIDGET_RENDER_FLAG_INTERNAL_FILL_WINDOW 注）；
     *   - 效果分支已在上面 return（Qt 同：效果分支在 paintBackground 前
     *     返回），静态层为 X 独有的子树缓存且对重定向根早退；
     *   - Qt 的跳过条件同式：autoFillBackground 且 backgroundRole 刷不透明
     *     时不再铺 Window 底（autoFill 填充随后铺满同一区域，qwidget.cpp:
     *     2288-2293）；WA_OpaquePaintEvent / WA_NoSystemBackground 同样
     *     不铺底（drawWidget 的 paintBackground 调用闸，qwidget.cpp:5562）。
     * 填充范围用 paintRegion（已按重定向根遮罩求交/多矩形拆分）⇒ 遮罩外
     * 像素与 IgnoreMask 语义保持既有 render 用例的断言口径。 */
    if (isRedirectRoot &&
        (redirectFlags &
         (XWidgetRenderFlags)XWIDGET_RENDER_FLAG_INTERNAL_FILL_WINDOW) &&
        (redirectFlags &
         (XWidgetRenderFlags)XWidgetRenderFlag_DrawWindowBackground) &&
        widget->m_updatesEnabled && !widget->m_inPaintEvent &&
        !XWidget_attrTest(&widget->m_attributes,
                          XWidgetAttribute_OpaquePaintEvent) &&
        !XWidget_attrTest(&widget->m_attributes,
                          XWidgetAttribute_NoSystemBackground)) {
        if (!(widget->m_autoFillBackground &&
              xwidget_roleColorOpaque(widget,
                                      XWidget_backgroundRole(widget)))) {
            xwidget_fillRedirectWindowBackground(widget, paintRegion);
        }
    }
    if (widget->m_updatesEnabled && !widget->m_inPaintEvent) {
        XPaintEvent event;
        const XWidget* outerDispatch = g_paintDispatchWidget;
        widget->m_inPaintEvent = 1;
        /* [绘制期标脏归属 2026-11-08] 记录「当前正在派发 paintEvent 的控件」：
         * 其严格后代在此期间标脏 ⇒ 本帧稍后会被重画（伪脏），见
         * g_paintCoveredDirty 注。栈式保存/复原以支持嵌套派发。 */
        g_paintDispatchWidget = widget;
        /* 借用 paintRegion 初始化栈上事件（不深拷贝区域）：paintRegion
           在整个 paintTree 递归期间稳定，控件 paintEvent 同步返回，事件
           随即析构——每个控件一次深拷贝是软件增量帧的固定分配开销（N 控件
           = N 次 malloc/free），实测借用化是本轮帧率提升的最大单项之一
           （默认页 4430→9063 FPS）。 */
        XPaintEvent_initBorrow(&event, XEVENT_TYPE_PAINT, paintRegion);
        {
            static int s_ptTrace = -1;
            int64_t t0 = 0;
            /* [effect 源提示继承 2026-11-17 / fxhints] 本控件声明集合成为
             * 绘制期环境提示（0=不干预）：控件自建绘制器可经
             * XWidget_currentPaintHints 取值并 XWidget_applyPaintHints
             * 应用；效果源快照重绘走同一 paintTree 派发，故源内容的提示
             * 与控件自身绘制一致。栈式保存/复原支持嵌套派发（父 paintEvent
             * 内 render 子控件）。 */
            uint32_t outerPaintHints = g_paintHints;
            g_paintHints = widget->m_paintHints;
            if (s_ptTrace < 0)
                s_ptTrace = XSystem_environment("XHSF_PTREE_TRACE") ? 1 : 0;
            if (s_ptTrace) t0 = XDateTime_currentMSecsSinceEpoch();
            XWidget_paintEvent_base(widget, (XEvent*)&event);
            g_paintHints = outerPaintHints;
            if (s_ptTrace) {
                int64_t dt = XDateTime_currentMSecsSinceEpoch() - t0;
                if (dt >= 5) {
                    const char* cn = XVTABLE_GET_NAME(
                        XClassGetVtable(widget));
                    XPrintf("[ptree-own] %s %dx%d rect=%d,%d %dx%d pn=%d %lldms\n",
                            cn ? cn : "?", XWidget_width(widget),
                            XWidget_height(widget),
                            paintRegion->rects[0].x, paintRegion->rects[0].y,
                            paintRegion->rects[0].width,
                            paintRegion->rects[0].height,
                            (int)paintRegion->count, (long long)dt);
                }
            }
        }
        XClassDeinit(&event);
        g_paintDispatchWidget = outerDispatch;
        widget->m_inPaintEvent = 0;
    }
    /* 对标 Qt 6.8 drawWidget（qwidget.cpp:5724-5727）：`if (renderFlags &
       QWidget::DrawChildren) flags |= DrawRecursive; else flags |=
       DontSubtractOpaqueChildren;` —— 缺 DrawChildren 时**不递归**子控件，
       只画控件自身 paintEvent。只对重定向根生效（后代在缺位时根本不会
       被走到；缺位不改变正常上屏绘制的行为）。 */
    if (isRedirectRoot &&
        !(redirectFlags & (XWidgetRenderFlags)XWidgetRenderFlag_DrawChildren)) {
        XRegion_deinit(&clipped);
        XRegion_deinit(&maskClipped);
        return;
    }
    children = XObject_children((XObject*)widget);
    n = children ? XVector_size_base((const XContainer*)children) : 0;
    for (i = 0; i < n; ++i) {
        XObject* child = *(XObject**)XVector_at_base(children, (int64_t)i);
        XWidget* w;
        XRect childRect;
        if (!child || !child->m_is_widget) continue;
        w = (XWidget*)child;
        if (!w->m_visible || !w->m_updatesEnabled) continue;
        /* 原生/弹出子窗口（isWindow）不随父级 paintTree 绘制：它们
         * 拥有独立后备存储并经自身 repaint/flush 上屏（对标 Qt 跳过
         * 原生子窗口）；混入父级遍历会以父链平移重写其自存储，导致
         * Popup 弹层被覆盖为纯背景色（14.114 弹层文字消失根因）。 */
        if (w->m_isWindow) continue;
        childRect = w->m_windowRect;
        /* 子控件绘制必须裁剪到本控件客户区内（对标 Qt：子控件只在父的
         * 客户区可见，paintEvent 的 systemClip 恒被父链 rect 收窄）。
         *
         * [父客户区求交 2026-10-27] 此前此处只做 childRect ∩ 污区，
         * 不与父的 m_contentsRect 求交 ⇒ 脏区路径（XWidget_addDirtyRegion
         * 沿父链求交）与绘制路径对「子控件在哪可见」判定不一致。
         * 补齐后两条路径一致。
         *
         * 【勘误 2026-10-27】本处曾把越界绘制归因于「带内嵌子件的控件
         * （XLineEdit 内嵌于 XAbstractSpinBox）」，该归因**已被证伪**：
         * 实测通道下拉是**非 editable** 的 XComboBox（无内嵌子件）、
         * 端口输入框 XLineEdit 同样无子控件，二者照样越界；而
         * XPushButton 无子控件却正常——它恰好消费了 PAINT 事件矩形
         * （XPainter_setClipRect）。真判据是「**是否消费 PAINT 裁剪
         * 矩形**」，与内嵌子件无关。真根修见下方「框架层父容器裁剪」
         * （surface clip 逐层收窄，对全类控件生效）。
         *
         * childRect 与 m_contentsRect 同在父坐标空间可直接求交；求交后
         * 再转成子局部坐标下发子树（translateInline 语义不变）。 */
        {
            XRect visibleRect = XRect_intersected(&childRect,
                                                  &widget->m_contentsRect);
            if (visibleRect.width > 0 && visibleRect.height > 0) {
                XRegion_intersectRectInto(paintRegion, &visibleRect, &clipped);
                /* [绘制期遮挡裁剪 2026-10-31] 对标 Qt
                 * QWidgetPrivate::paintSiblingsRecursive（qwidget.cpp:5742）：
                 * 倒序遍历兄弟，遇到不透明者把它的矩形从「下层的绘制区域」
                 * 里减掉（Qt: `wr -= wd->crect`）。这里正序遍历，等价做法=
                 * 每个子件扣掉「Z 序在它之上（下标更大）的不透明兄弟」的
                 * 覆盖区；扣空即整块跳过（不派发它的 PAINT）。
                 * 只扣不透明的是 Qt 的同款纪律：非不透明兄弟不构成遮挡，
                 * 它们内部的不透明后代由它们自己的子树循环处理。 */
                if (clipped.count > 0 && i + 1 < n &&
                    !xwidget_dirtyOcclusionDisabled()) {
                    XRegion occl;
                    size_t j;
                    XRegion_init(&occl);
                    for (j = i + 1; j < n; ++j) {
                        XObject* sc = *(XObject**)XVector_at_base(children,
                                                                 (int64_t)j);
                        if (!sc || !sc->m_is_widget) continue;
                        if (!xwidget_isOpaque((XWidget*)sc)) continue;
                        xwidget_appendOpaqueCoverage((const XWidget*)sc, &occl, 0);
                    }
                    if (occl.count > 0) {
                        XRegion remain;
                        XRegion_init(&remain);
                        XRegion_subtracted(&clipped, &occl, &remain);
                        XRegion_deinit(&clipped);
                        clipped = remain;
                    }
                    XRegion_deinit(&occl);
                }
                if (clipped.count > 0) {
                    /* [框架层父容器裁剪 2026-10-27 根修] 子控件**部分**
                     * 伸出父客户区时，把 surface clip（表面裁剪）收窄到
                     * 「该子控件在本父客户区内的可见区」，并在该子树绘制
                     * 期间生效 ⇒ 子控件**及其后代**的像素一律不得写到父客
                     * 户区之外。
                     *
                     * 为什么必须框架层做：paintTree 只把「可见区」以
                     * PAINT 事件矩形的形式下发给控件，**是否消费由各控件
                     * 自己决定**——XLabel/XPushButton 等少数控件调了
                     * XPainter_setClipRect 才被正确裁剪，而 XComboBox /
                     * XLineEdit / XSpinBox 等把事件矩形 `(void)event;`
                     * 丢弃、整幅自绘，于是它们滚出滚动视口的部分照画，
                     * 压到窗口顶部标题栏/品牌条上（桌面 + 安卓双端实证）。
                     * 治本口径 = Qt 绘制引擎的 **systemClip 逐层收窄**
                     * （QWidgetPrivate::drawWidget → setSystemClip），
                     * 一次收窄即对全类控件生效，无需逐个控件 opt-in。
                     *
                     * 坐标口径：surface clip 是**后备存储（设备）像素
                     * 坐标**；clipped 此刻是**父局部坐标**，加父控件的
                     * XWidget_paintOffset（= accumulateOffset − paintOrigin，
                     * 与控件 painter 的 translate 同一原点）即换算到设备
                     * 坐标。与外层 surface clip 取交，保证「越界更严」而非
                     * 放宽。
                     *
                     * 与 Qt 的两处**有意偏离**（勿照抄）：
                     * ① 基准用父的 **m_contentsRect**（Qt 的 clipRect()
                     *    用祖先整块 rect()，不含边框内缩）——XGui 更严格，
                     *    边框内缩区不画子控件。
                     * ② **离屏渲染例外**：Qt 的 render()/grab() 带
                     *    DrawInvisible 标志时**故意跳过** clipRect
                     *    （qwidget.cpp:5534），允许子控件画到被渲染控件
                     *    rect 之外；本实现对齐该语义——离屏重定向生效
                     *    （xwidget_redirectRoot 非空）时不收窄 surface
                     *    clip，否则控件快照会把越界后代裁掉（与 Qt 不符）。 */
                    bool clippedToParent =
                        (visibleRect.x != childRect.x ||
                         visibleRect.y != childRect.y ||
                         visibleRect.width != childRect.width ||
                         visibleRect.height != childRect.height) &&
                        !xwidget_redirectRoot(widget);
                    XRect savedClip;
                    XImage* savedTarget = NULL;
                    int hadSaved = 0;
                    if (clippedToParent) {
                        XRect clipImg;
                        XImage* clipTarget = XWidget_paintImage(widget);
                        float childClipDpr = XImage_devicePixelRatio(clipTarget);
                        XPoint off = XWidget_paintOffset(widget);
                        XRegion_boundingRect(&clipped, &clipImg);
                        clipImg.x += off.x;
                        clipImg.y += off.y;
                        /* [DPR 对齐 2026-11-09] 平移后是逻辑域的"设备坐标
                         * 旧口径"值；表面裁剪是**设备像素**，物理后备图像
                         * 上先 ×dpr 映射、再与设备域 savedClip 求交（顺序
                         * 不可颠倒——求交两矩形必须同域）。dpr 取目标图像
                         * 标签：离屏重定向例外分支（redirectRoot 时
                         * clippedToParent 已为假）不进入本路径，dpr=1
                         * 图像自动落回旧直通数学。 */
                        if (childClipDpr != 1.0f)
                            clipImg = xwidget_mapRectToDevice(&clipImg,
                                                              childClipDpr);
                        if (XPainter_surfaceClipRect()) {
                            savedClip = *XPainter_surfaceClipRect();
                            savedTarget = XPainter_surfaceClipTarget();
                            hadSaved = 1;
                            clipImg = XRect_intersected(&clipImg, &savedClip);
                        }
                        XPainter_setSurfaceClipRect(&clipImg, clipTarget);
                    }
                    XRegion_translateInline(&clipped,
                                            -childRect.x, -childRect.y);
                    XWidget_paintTree(w, &clipped);
                    if (clippedToParent) {
                        if (hadSaved) {
                            XPainter_setSurfaceClipRect(&savedClip, savedTarget);
                        } else {
                            XPainter_clearSurfaceClipRect();
                        }
                    }
                }
            }
        }
    }
    XRegion_deinit(&clipped);
    XRegion_deinit(&maskClipped);
}

/* ==================== 控件快照与离屏渲染（对标 QWidget grab/render） ==================== */

/**
 * @brief 创建指定尺寸的全透明快照画布（ARGB32_Premultiplied）。
 * @details grab/render 的临时目标图像统一走此入口：ARGB32_Premultiplied
 *          与后备存储内部缓冲同格式，软件光栅与 XPainter_drawImage 混合
 *          无需转换。画布从全透明开始——只含控件自身与可见子树内容；
 *          未覆盖像素保持 0（autoFillBackground/paintEvent 未涂写的区域）。
 *          DrawWindowBackground 的回填**不在此处**做：公开 render/grab 入口在
 *          xwidget_paintTreeRec 的 paintEvent 派发点按 DrawAsRoot 语义用
 *          palette Window 刷铺底（xwidget_fillRedirectWindowBackground，对标
 *          Qt qwidget.cpp:2288-2303），因此：
 *            - XWidget_render/render_2/render_3/render_device 的缺省 flags
 *              产物背景不透明（autoFillBackground=false 亦然）；
 *            - XWidget_grab/grab_2 的 flags 含 DrawWindowBackground
 *              （qwidget.cpp:5246）⇒ 同样先回填 palette Window 底（2026-11-26
 *              补齐；此前登记为缺口、快照全透明）；
 *            - 两族的带启用中图形效果的根都不回填外层目标：效果分支在
 *              paintBackground 之前返回（Qt qwidget.cpp:5488-5521；X 侧
 *              xwidget_paintTreeRec 的效果分支同域），效果源快照按 Qt
 *              pixmap() 口径只带 DrawChildren（qwidget.cpp:5872-5873）
 *              ⇒ 效果输出以外的像素保持透明（与 Qt 实测同）。
 * @param      width 画布宽度；须大于 0。
 * @param      height 画布高度；须大于 0。
 * @return     新建 XImage（堆对象，调用方 XClassDelete 释放）；
 *             失败返回 NULL。
 */
static XImage* xwidget_createSnapshotImage(int width, int height)
{
    XImage* image = XImage_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    if (!image) return NULL;
    if (!XImage_reinit_ex(image, width, height,
                          XImageFormat_ARGB32_Premultiplied)) {
        XClassDelete(image);
        return NULL;
    }
    /* 与 XWidget_drawContentCached 相同的语义：重渲染从全透明画布开始，
       防止复用/实现变化时残留旧像素。 */
    XImage_fillRect(image, NULL, 0u);
    return image;
}

/**
 * @brief 创建 DPR 感知快照画布（物理尺寸 + dpr 标签，对标 Qt
 *        QWidget::grab 的 res 分配，qwidget.cpp:5260-5262）。
 * @details Qt grab：`QPixmap res((QSizeF(r.size()) * dpr).toSize());
 *          res.setDevicePixelRatio(dpr);` —— 画布按**物理**像素分配并
 *          回挂 dpr 标签（逻辑尺寸=像素/dpr）。width/height 入参是
 *          **逻辑**尺寸；物理尺寸按本文件统一取整口径
 *          floorf(v*dpr+0.5)（路径 1 尺寸匹配同式）。画布先建（dpr=1
 *          裸画布）再挂标签——reinit 会复位元数据，标签必须在 reinit
 *          之后挂；新建画布 refCount==1，setDevicePixelRatio 同值早退、
 *          dpr=1 零副作用、dpr≠1 不触发整幅克隆。标签在 renderSubtree
 *          之前挂好 ⇒ 各控件 paintEvent 的 XPainter_begin_image 从图像
 *          标签载入状态 dpr（XPainter.c begin_image），逻辑坐标经
 *          effectiveTransform ×dpr 落到物理画布。
 * @param      width 逻辑宽度；须大于 0。
 * @param      height 逻辑高度；须大于 0。
 * @param      dpr 目标设备像素比；须有限且 >0。
 * @return     新建 XImage（堆对象，调用方 XClassDelete 释放）；
 *             失败返回 NULL。
 */
static XImage* xwidget_createSnapshotImageDpr(int width, int height,
                                              float dpr)
{
    int physW = (int)floorf((float)width * dpr + 0.5f);
    int physH = (int)floorf((float)height * dpr + 0.5f);
    XImage* image;
    if (physW <= 0 || physH <= 0) return NULL;
    image = xwidget_createSnapshotImage(physW, physH);
    if (!image) return NULL;
    if (dpr != 1.0f)
        XImage_setDevicePixelRatio(image, dpr);
    return image;
}

/**
 * @brief 把 self 子树同步绘制到 target 图像（离屏重定向核心）。
 * @details 登记重定向后走 XWidget_paintTree 正常绘制闭环：paintEvent
 *          经虚表分派到各控件实现，其内部经 XWidget_paintImage 取到
 *          target、经 XWidget_paintOffset 取到"相对 self 局部原点 +
 *          (originX,originY)"的平移量，从而把整棵子树画进 target。
 *          登记与复位严格成对；绘制复用 paintTree 的遮罩/裁剪/可见性
 *          语义（隐藏子控件不绘制，updatesEnabled 关闭的控件跳过）。
 *          派发给 paintTree 的绘制区域是**逻辑**域（paintTree/PAINT
 *          事件矩形的既有口径）：从 target 图像的 dpr 标签把物理画布
 *          尺寸折回逻辑尺寸（四边各自 ÷dpr round，与
 *          xwidget_mapRectFromDevice 同式）；dpr=1（XWidget_render/
 *          效果源快照的画布）时即像素尺寸，逐位保持旧行为。
 * @param      self 重定向控件（子树根）；不可为 NULL。
 * @param      target 目标图像；须为已初始化的有效图像。
 * @param      originX self 局部 (0,0) 在 target 中的映射横坐标（逻辑域）。
 * @param      originY self 局部 (0,0) 在 target 中的映射纵坐标（逻辑域）。
 * @param      deviceClip 目标设备坐标裁剪矩形（局部重建用）；可为 NULL。
 * @param      flags Qt RenderFlags 位组合（XWidgetRenderFlag_*）。登记到
 *             self->m_offscreenFlags 供 xwidget_paintTreeRec 消费：重定向
 *             根自身遮罩按 IgnoreMask 决定是否求交、子控件按 DrawChildren
 *             决定是否递归。嵌套重定向保存/恢复（与 m_offscreenTarget
 *             同款，内层 flags 生效）。
 * @param      windowBackgroundFill 本次重定向是否由**公开入口**发起（true
 *             时把内部位 XWIDGET_RENDER_FLAG_INTERNAL_FILL_WINDOW 并入登记
 *             的 flags，paintTreeRec 据此对重定向根按 DrawWindowBackground
 *             回填 Window 底）。公开 render 入口（XWidget_render/render_2/
 *             render_3/render_device）与 grab 入口（XWidget_grab/grab_2 的
 *             flags 显式含 DrawWindowBackground，qwidget.cpp:5246）一律传
 *             true；内部取图——静态层画布（子树输出 over 透明）与效果源
 *             快照（Qt pixmap() 取源口径，qwidget.cpp:5872-5873）一律传
 *             false，内部取图不得把窗口背景烘进中间画布。
 * @return     派发成功返回 true；参数非法返回 false。
 */
static bool xwidget_renderSubtreeCore(XWidget* self, XImage* target,
                                      int originX, int originY,
                                      const XRect* deviceClip,
                                      XWidgetRenderFlags flags,
                                      bool windowBackgroundFill)
{
    XRegion region;
    XRect rect;
    XRect devRect;
    float targetDpr;
    XImage* savedTarget;
    XPoint savedOrigin;
    XWidgetRenderFlags savedFlags;
    XRect savedClip;
    XImage* savedClipTarget = NULL;
    int hadSavedClip = 0;
    if (!self || !target || XImage_isNull(target)) return false;
    targetDpr = XImage_devicePixelRatio(target);
    if (!(isfinite((double)targetDpr) && targetDpr > 0.0f))
        targetDpr = 1.0f;
    if (deviceClip)
    {
        devRect = *deviceClip;
    }
    else
    {
        devRect.x = 0;
        devRect.y = 0;
        devRect.width = XImage_width(target);
        devRect.height = XImage_height(target);
    }
    rect = xwidget_mapRectFromDevice(&devRect, targetDpr);
    if (rect.width <= 0 || rect.height <= 0) return false;
    /* 【2026-11-22 根修】region 是**控件本地坐标**脏区（见
     * xwidget_paintTreeRec 头注）。grab_2 按子矩形抓图时传
     * origin=(-source.x,-source.y)（绘制侧 XWidget_paintOffset 用它把
     * 控件坐标 (source.x,source.y) 平移到画布 (0,0)），脏区必须反向平移
     * 回控件坐标 = 源矩形左上角；此前恒用 {0,0,w,h}（控件左上角）⇒
     * 凡是**消费 PAINT 矩形**的控件（XTreeView/XTableView/XListView/
     * XTreeWidget 等自绘视图）在非零原点子矩形抓图时只画左上角块
     * ⇒ 空白/错位。整控件抓图（origin=0,0）与旧行为逐位一致。 */
    rect.x -= originX;
    rect.y -= originY;
    XRegion_init(&region);
    XRegion_addRect(&region, &rect);
    /* 局部重建（deviceClip 非空）必须在绘制期间把表面裁剪收窄到该矩形：
       单矩形 paintTree 不会自动装表面裁剪（只有多矩形拆分分支才装），
       控件越界绘制会污染矩形外的层内容。设备坐标=目标图像坐标（静态层
       dpr=1；DPR 感知快照同样先 mapFromDevice 到逻辑再乘回，语义一致）。 */
    if (deviceClip)
    {
        if (XPainter_surfaceClipRect())
        {
            savedClip = *XPainter_surfaceClipRect();
            savedClipTarget = XPainter_surfaceClipTarget();
            hadSavedClip = 1;
        }
        XPainter_setSurfaceClipRect(&devRect, target);
    }
    /* 嵌套 render/grab 必须**保存并恢复**外层重定向（不是一律清空）：
     * 效果挂接控件的 XWidget_grab 流程是「外层 grab 登记 target →
     * xwidget_drawWithGraphicsEffect 对本控件再做一次 renderSubtree 取
     * source 快照 → 效果处理 → 回贴外层 target」。内层 call 若把
     * m_offscreenTarget 置 NULL，回贴时 XWidget_paintImage 已找不到外层
     * target ⇒ 效果输出无处落地、整幅抓图保持全透明（2026-11-11 对齐
     * 测试 XGraphicsBlurEffect ⑤ 实测：挂任意效果后 grab 全透明；无效果
     * 基线正常）。保存/恢复与 QWidget::render 可重入语义一致。 */
    savedTarget = self->m_offscreenTarget;
    savedOrigin = self->m_offscreenOrigin;
    savedFlags = self->m_offscreenFlags;
    self->m_offscreenTarget = target;
    self->m_offscreenOrigin.x = originX;
    self->m_offscreenOrigin.y = originY;
    self->m_offscreenFlags = flags;
    if (windowBackgroundFill)
        self->m_offscreenFlags |=
            (XWidgetRenderFlags)XWIDGET_RENDER_FLAG_INTERNAL_FILL_WINDOW;
    XWidget_paintTree(self, &region);
    self->m_offscreenTarget = savedTarget;
    self->m_offscreenOrigin = savedOrigin;
    self->m_offscreenFlags = savedFlags;
    if (deviceClip)
    {
        if (hadSavedClip)
            XPainter_setSurfaceClipRect(&savedClip, savedClipTarget);
        else
            XPainter_clearSurfaceClipRect();
    }
    XRegion_deinit(&region);
    return true;
}

static bool xwidget_renderSubtree(XWidget* self, XImage* target,
                                  int originX, int originY,
                                  XWidgetRenderFlags flags,
                                  bool windowBackgroundFill)
{
    return xwidget_renderSubtreeCore(self, target, originX, originY, NULL,
                                     flags, windowBackgroundFill);
}

static bool xwidget_renderSubtreeRegion(XWidget* self, XImage* target,
                                        int originX, int originY,
                                        const XRect* deviceClip,
                                        XWidgetRenderFlags flags,
                                        bool windowBackgroundFill)
{
    return xwidget_renderSubtreeCore(self, target, originX, originY,
                                     deviceClip, flags, windowBackgroundFill);
}

double g_xgui_paintTreeMs = 0.0;
double g_xgui_flushMs = 0.0;
double g_xgui_rootPaintMs = 0.0;
long g_xgui_flushCount = 0;

/* [wprof] XGPU_W_FRAME_PROF=1 gated per-leg nanosecond profiling of
   XWidget_flushBackingStore (2026-09-28). VK backend burns 61-84ms/frame
   while the 12 driver-side sync stages measure only ~2.3ms/frame; the legs
   below attribute the remainder inside flushBackingStore/painter layer.
   Env gate is read once lazily (XGUI_FLUSH_FULLFALLBACK idiom); unset
   keeps a single int test per frame: zero behavior change, zero output,
   no clock reads. Legs:
     tot   whole call: entry -> exit (dirty repost included)
     p2w   whole-window presentToWindow passthrough leg (XGPU_PRESENT=swap)
     drb   dirty-rect readbackRect(+full-frame readback fallback)+flush leg
     soft  degraded / software commit leg (gpuWindow NULL or frameDegraded)
     fend  GPU painter frame end: XPainter_closeWindowFrame(gpuWindow)
           (keep-open keeps the frame open; vertex-pressure threshold ends
           it early — 2026-11-25 P4 parameterized to this window's session
           only; the pre-P4 text named XGpuRenderBackend_endWindowFrame)
     flush XBackingStore_flush body (entry -> exit), summed over all legs
   One XPrintf summary line per 3s wall time, then counters reset:
     [wprof] tot=N (ms) <slot>=N (ms) ...  N=hits, ms=millis per hit.
   Statement-block segments (sequential; spans + legs partition tot):
     prep    topLevel/createWindow/store ensure + XBackingStore_resize
     region  whole region pick + degraded full-window lift + wholeBbox
             collapse + attr/dirty subtraction
     acquire paintImage check + GPU passthrough session acquire + first-
             session reupdate
     begpnt  surface clip + XBackingStore_beginPaint
     paint   XWidget_paintTree + endPaint (painter layer; painterGpuEndFrame
             and its frame-end readback land here in passthrough mode)
     decide  present throttle window + XGPU_PRESENT env read
     commit  present/commit region (fine legs p2w/drb/soft + fend inside)
     tail    paintTargetImage clear + region deinit + surface clip clear
     repost  dirty retain/re-post tail
   Fine legs (p2w/drb/soft/fend/flush) unchanged, measured inside commit.
   Clock: XDateTime_currentNSecsSinceEpoch (ns; same source the present
   throttle already uses). State is a static aggregate, initialized once
   at load; gate resolves on the first flush call. */
#define XW_WPROF_LEG_TOT 0
#define XW_WPROF_LEG_P2W 1
#define XW_WPROF_LEG_DRB 2
#define XW_WPROF_LEG_SOFT 3
#define XW_WPROF_LEG_FEND 4
#define XW_WPROF_LEG_FLS 5
/* Sequential statement-block segments (2026-09-28 full-coverage pass):
   measured earlier the legs sum only ~0.5ms while tot runs 16.7ms/frame on
   VK, so each major block between statements gets a checkpoint
   (xwidget_wprof_seg): consecutive checkpoints bound a segment; segment
   spans + fine legs together partition tot. */
#define XW_WPROF_SEG_PREP 6
#define XW_WPROF_SEG_REGION 7
#define XW_WPROF_SEG_ACQUIRE 8
#define XW_WPROF_SEG_BEGPNT 9
#define XW_WPROF_SEG_PAINT 10
#define XW_WPROF_SEG_DECIDE 11
#define XW_WPROF_SEG_COMMIT 12
#define XW_WPROF_SEG_TAIL 13
#define XW_WPROF_SEG_REPOST 14
/* Frame-chain slots (fourth round): cross-function spans beyond
   flushBackingStore. They are interval legs (xwidget_wprof_add) chained by
   the file-top stamps, not sequential seg() checkpoints.
     fr    whole async frame: first dirty enqueue -> flush exit
     gap   previous flush exit -> this frame's first dirty enqueue (event
           loop idle/wait incl. other events; "after present" segment)
     disp  frame start -> PAINT dispatch (event loop queue lag; "before
           paint dispatch" segment)
     pev   PAINT dispatch -> flush entry (pre-flush part of paint handling)
   Frame period ~= gap + fr; fr ~= disp + pev + tot. */
#define XW_WPROF_SLOT_COUNT 19

typedef struct XWidgetWprofState
{
    int inited;                        /**< env gate resolved once. */
    int on;                            /**< XGPU_W_FRAME_PROF active. */
    int64_t lastPrintNs;               /**< 3s summary window start. */
    int64_t ns[XW_WPROF_SLOT_COUNT];   /**< accumulated ns per slot. */
    long hits[XW_WPROF_SLOT_COUNT];    /**< slot entries this window. */
} XWidgetWprofState;

static XWidgetWprofState xwidget_wprof;

static int xwidget_wprof_gate(void)
{
    if (!xwidget_wprof.inited)
    {
        const char* env = XSystem_environment("XGPU_W_FRAME_PROF");
        xwidget_wprof.on =
            env && *env && !(env[0] == '0' && env[1] == 0) ? 1 : 0;
        xwidget_wprofOn = xwidget_wprof.on;
        xwidget_wprof.inited = 1;
    }
    return xwidget_wprof.on;
}

static int64_t xwidget_wprof_now(void)
{
    if (!xwidget_wprof_gate()) return 0;
    return XDateTime_currentNSecsSinceEpoch();
}

static const char* xwidget_wprof_name(int slot)
{
    static const char* const names[XW_WPROF_SLOT_COUNT] = {
        "tot", "p2w", "drb", "soft", "fend", "flush",
        "prep", "region", "acquire", "begpnt", "paint",
        "decide", "commit", "tail", "repost",
        "fr", "gap", "disp", "pev"
    };
    return names[slot];
}

/* Sequential checkpoint: charge [mark, now] to slot, then slide mark to
   now. Chain of checkpoints per frame partitions the frame; a slot only
   accumulates when its checkpoint runs (skipped branches leave 0 hits).
   Gate off: no clock read, mark untouched (stays 0 from entry). */
static void xwidget_wprof_seg(int slot, int64_t* mark)
{
    int64_t nowNs;
    if (!xwidget_wprof.on) return;
    nowNs = XDateTime_currentNSecsSinceEpoch();
    if (*mark != 0)
    {
        xwidget_wprof.ns[slot] += nowNs - *mark;
        xwidget_wprof.hits[slot] += 1;
    }
    *mark = nowNs;
}

static void xwidget_wprof_add(int leg, int64_t startNs)
{
    if (!xwidget_wprof.on || startNs == 0) return;
    xwidget_wprof.ns[leg] += XDateTime_currentNSecsSinceEpoch() - startNs;
    xwidget_wprof.hits[leg] += 1;
    if (leg != XW_WPROF_LEG_TOT) return;
    if (xwidget_wprof.lastPrintNs == 0)
    {
        xwidget_wprof.lastPrintNs = XDateTime_currentNSecsSinceEpoch();
        return;
    }
    if (XDateTime_currentNSecsSinceEpoch() - xwidget_wprof.lastPrintNs >=
        3000000000LL)
    {
        double ms[XW_WPROF_SLOT_COUNT];
        int64_t nowNs = XDateTime_currentNSecsSinceEpoch();
        int i;
        for (i = 0; i < XW_WPROF_SLOT_COUNT; ++i)
        {
            ms[i] = xwidget_wprof.hits[i] > 0
                ? (double)xwidget_wprof.ns[i] / 1.0e6 /
                  (double)xwidget_wprof.hits[i]
                : 0.0;
        }
        XPrintf("[wprof] tot=%ld (%.3fms)",
                xwidget_wprof.hits[XW_WPROF_LEG_TOT],
                ms[XW_WPROF_LEG_TOT]);
        for (i = 1; i < XW_WPROF_SLOT_COUNT; ++i)
        {
            XPrintf(" %s=%ld (%.3fms)",
                    xwidget_wprof_name(i),
                    xwidget_wprof.hits[i], ms[i]);
        }
        XPrintf("\n");
        /* [rprof] 区域尺寸画像行：帧侧 frm=帧数 sumAvg/sumMax=帧区域
           矩形像素和（实际绘制+提交面积） bboxAvg/bboxMax=包围盒像素；
           入队侧 enq=失效矩形笔数 avg/max=单笔像素 max 归因到控件类名
           ——「谁在刷整件」直接读这一行。像素×4≈RGB32 字节、×2≈RGB16。 */
        XPrintf("[rprof] frm=%ld sumAvg=%llu sumMax=%llu bboxAvg=%llu bboxMax=%llu | enq=%ld avg=%llu max=%llu@%s(%dx%d)\n",
                xwidget_rprof.frmHits,
                xwidget_rprof.frmHits
                    ? xwidget_rprof.frmSumPix /
                      (unsigned long long)xwidget_rprof.frmHits : 0ull,
                xwidget_rprof.maxFrmSumPix,
                xwidget_rprof.frmHits
                    ? xwidget_rprof.frmBboxPix /
                      (unsigned long long)xwidget_rprof.frmHits : 0ull,
                xwidget_rprof.maxFrmBboxPix,
                xwidget_rprof.enqHits,
                xwidget_rprof.enqHits
                    ? xwidget_rprof.enqPix /
                      (unsigned long long)xwidget_rprof.enqHits : 0ull,
                xwidget_rprof.maxEnqPix,
                xwidget_rprof.maxEnqSrc ? xwidget_rprof.maxEnqSrc : "?",
                xwidget_rprof.maxEnqW, xwidget_rprof.maxEnqH);
        for (i = 0; i < XW_WPROF_SLOT_COUNT; ++i)
        {
            xwidget_wprof.ns[i] = 0;
            xwidget_wprof.hits[i] = 0;
        }
        xwidget_rprof.enqPix = 0;
        xwidget_rprof.enqHits = 0;
        xwidget_rprof.maxEnqPix = 0;
        xwidget_rprof.maxEnqSrc = NULL;
        xwidget_rprof.maxEnqW = 0;
        xwidget_rprof.maxEnqH = 0;
        xwidget_rprof.frmHits = 0;
        xwidget_rprof.frmSumPix = 0;
        xwidget_rprof.frmBboxPix = 0;
        xwidget_rprof.maxFrmSumPix = 0;
        xwidget_rprof.maxFrmBboxPix = 0;
        xwidget_rprof.btPrinted = 0;
        XPrintf("[rprof2] src evt=%ld dirty=%ld expose=%ld full=%ld\n",
                xwidget_rprof.srcEvt, xwidget_rprof.srcDirty,
                xwidget_rprof.srcExpose, xwidget_rprof.srcFull);
        xwidget_rprof.srcEvt = 0;
        xwidget_rprof.srcDirty = 0;
        xwidget_rprof.srcExpose = 0;
        xwidget_rprof.srcFull = 0;
        /* [入队直方图] 稳态唤醒源：按笔数降序打前 8 类。帧数≈某类笔数
         * ⇒ 该类就是节拍器（空闲无变化时尤其明显）。 */
        if (xwidget_rprof.clsCount > 0) {
            int order[XWIDGET_RPROF_CLASS_MAX];
            int n = xwidget_rprof.clsCount;
            int i;
            int j;
            int shown;
            for (i = 0; i < n; ++i) order[i] = i;
            for (i = 0; i < n; ++i)
                for (j = i + 1; j < n; ++j)
                    if (xwidget_rprof.cls[order[j]].hits >
                        xwidget_rprof.cls[order[i]].hits) {
                        int t = order[i];
                        order[i] = order[j];
                        order[j] = t;
                    }
            XPrintf("[rprof3] enq-by-class");
            shown = n < 8 ? n : 8;
            for (i = 0; i < shown; ++i) {
                const int k = order[i];
                XPrintf(" | %s/%s=%ld(%.1fKB max %dx%d)",
                        xwidget_rprof.cls[k].parentName
                            ? xwidget_rprof.cls[k].parentName : "?",
                        xwidget_rprof.cls[k].name
                            ? xwidget_rprof.cls[k].name : "?",
                        xwidget_rprof.cls[k].hits,
                        (double)xwidget_rprof.cls[k].pix / 1024.0,
                        xwidget_rprof.cls[k].maxW,
                        xwidget_rprof.cls[k].maxH);
            }
            XPrintf("\n");
            for (i = 0; i < n; ++i) {
                xwidget_rprof.cls[i].name = NULL;
                xwidget_rprof.cls[i].parentName = NULL;
                xwidget_rprof.cls[i].hits = 0;
                xwidget_rprof.cls[i].pix = 0;
                xwidget_rprof.cls[i].maxW = 0;
                xwidget_rprof.cls[i].maxH = 0;
            }
            xwidget_rprof.clsCount = 0;
        }
        /* [lprof] 布局画像行（计数在 XLayout.c，同门控）：act=activate 真
           重解算（未早退）次数 skip=幂等早退 inval=失效事件数 solveAvg=
           单次真重解算平均耗时——「谁在全量重算布局」直接读这一行；隐藏
           页 setText 若仍有布局重算会在此显形（act 应不随隐藏页轮询速率
           变化）。 */
        {
            long lprofAct;
            long lprofSkip;
            long lprofInval;
            int64_t lprofNs;
            XLayout_profilerReadAndReset(&lprofAct, &lprofSkip,
                                         &lprofInval, &lprofNs);
            XPrintf("[lprof] act=%ld skip=%ld inval=%ld solveAvg=%.3fms\n",
                    lprofAct, lprofSkip, lprofInval,
                    lprofAct > 0
                        ? (double)lprofNs / 1.0e6 / (double)lprofAct : 0.0);
        }
        xwidget_wprof.lastPrintNs = nowNs;
    }
}

/* 降级帧后的整窗恢复重present（2026-09-28）：降级帧（painterGpu 本帧
   GL 调用失败）按旧口径只提交脏区 whole，且降级帧的 FBO 内容不可信，
   屏幕上可能停留部分陈旧/垃圾行；后续普通帧又只走脏区读回+脏区提交，
   未被覆盖的区域永久停留旧内容——即「GPU 模式显示不全且不自愈」。
   [逐窗会话 2026-11-25] 挂起标志下放为会话条目字段
   （degradedFramePending，经 XGpuRenderBackend_setWindowDegradedFramePending
   /_windowDegradedFramePending 按窗读写）——弹层降级与主窗降级的整窗
   恢复互不串扰。置位/消费见 flushBackingStore 内两处（置位在降级腿
   上屏后、消费在本函数呈现区域计算处）。语义不变：置位后下一次该窗
   flushBackingStore 把呈现区域强制抬升为整窗，恢复屏幕一致性。
   XGPU_DEGRADED_FULL_REPRESENT=1 回退旧口径（排障开关）。 */

#if XPLATFORMINTEGRATION_ON && XGPU_ON && \
    XGUI_BACKINGSTORE_RENDER_MODE != XGUI_BACKINGSTORE_RENDER_MODE_PARTIAL
/* 呈现限频全腿闸（XGUI_PRESENT_MAX_FPS，2026-09-29）：返回 1=本帧允许
   提交上屏，0=限频窗口内跳帧（跳帧帧由本函数把提交矩形并回
   top->m_dirty，flush 尾部据 m_dirty 重投 PAINT——尾帧结构性必达）。
   原 GPU 直通腿私有闸（2026-09-25）上提为 GPU 直通/软件/读回兜底全部
   提交腿共用，分叉前单点决策。解析单点：env XGPU_PRESENT_MAX_FPS 未设
   用编译默认 XGUI_PRESENT_MAX_FPS（0=不限），设了覆盖宏（含 =0 显式关
   闭）；默认语义变化=GPU 直通腿「env 未设缺省 60」→「宏默认 0=不限」
   （用户裁定 2026-09-29）。两类帧【永不跳】：coversFull 整窗帧（首绘/
   EXPOSE/resize 全窗脏/降级恢复抬升——最终一致性承载）；降级帧
   （gpuWindow 且 frameDegraded，GPU 腿恢复链一环，跳帧会打乱
   degradedFramePending 整窗恢复）。FBO/后备存储内容在绘制段已持久，
   跳帧只是不上屏零丢失。默认 0 且无 env 时 throttleMinMs=0.0，本闸单
   分支短路（零时钟读零区域操作）——不做编译剔除是因 env 运行期覆盖
   必须保活。PARTIAL 攒批腿不在本闸内（自带 16ms 帧界
   XPBS_TILE_BATCH_FRAME_MS，昆仑通态/桌面两定版平台不编译该路径）。 */
static int xwidget_presentThrottleAllow(XWidget* top,
                                        XGpuRenderBackend* gpuWindow,
                                        const XRegion* whole,
                                        const XRect* wholeBbox)
{
    static int throttleInit = -1;
    static double envMinMs = 0.0;      /* env 显式间隔；<0=未显式设置。 */
    static double defaultMinMs = 0.0;  /* 编译宏 XGUI_PRESENT_MAX_FPS 换算。 */
    double throttleMinMs;
    if (throttleInit < 0)
    {
        const char* tv = XSystem_environment("XGPU_PRESENT_MAX_FPS");
        if (tv && *tv)
        {
            int fps = (int)XStrtol(tv, NULL, 10);
            envMinMs = fps > 0 ? 1000.0 / (double)fps : 0.0;
        }
        else
            envMinMs = -1.0; /* 未显式设置：按后端类型动态取缺省。 */
        defaultMinMs = XGUI_PRESENT_MAX_FPS > 0
            ? 1000.0 / (double)XGUI_PRESENT_MAX_FPS : 0.0;
        throttleInit = 1;
    }
    /* [VK 增量 42% 根修 2026-11-27] 缺省间隔按「本窗当前会话」动态取，
       不能塞进上面的 static 初始化：首次调用常发生在 GPU 会话创建前
       （gpuWindow==NULL），会把 VK 缺省误锁成 0。XGPU_VK_STAGE_PROF
       实测 vkQueuePresentKHR 单次 0.409ms（GL 0.053ms，7.8x），每 UI
       帧一次 present 把 VK 增量钉在 741 FPS；60Hz=显示器原生刷新率
       （非质量折损），跳帧并回 m_dirty 尾帧必达、整窗帧永不跳 ⇒
       最终一致性无损，实测增量 741→1050 FPS（+42%）。GL/软件后端
       缺省 0=不限保持原行为；env 显式设置（含 =0）始终优先。 */
    if (envMinMs >= 0.0)
        throttleMinMs = envMinMs;
    else if (gpuWindow &&
             XGpuRenderBackend_driverType(gpuWindow) ==
                 XGpuRenderDriver_Vulkan)
        throttleMinMs = 1000.0 / 60.0;
    else
        throttleMinMs = defaultMinMs;
    if (throttleMinMs > 0.0)
    {
        /* [逐窗会话 2026-11-25] 限频时钟随窗条目（原块域静态
           s_lastPresent 下放为条目 lastPresentMs）：GPU 窗各记各的
           过闸时刻；无条目窗口（纯软件窗，从未 acquire）无钟可读——
           闸退化为恒放行（默认 XGUI_PRESENT_MAX_FPS=0 时本闸本就是
           死分支；env 显式开启时仅纯软件窗不限频，GPU 窗口径不变）。 */
        XWindow* throttleWin = (XWindow*)top->m_windowHandle;
        int64_t lastPresent =
            throttleWin
                ? XGpuRenderBackend_windowLastPresentMs(throttleWin)
                : 0;
        int64_t nowMs = XDateTime_currentMSecsSinceEpoch();
        double elapseMs = (double)(nowMs - lastPresent);
        /* 整窗判定用收拢的 wholeBbox（两遍求法注释见收拢处）。 */
        int coversFull = (wholeBbox->x <= 0 && wholeBbox->y <= 0 &&
                          wholeBbox->width >= top->m_windowRect.width &&
                          wholeBbox->height >= top->m_windowRect.height);
        if (lastPresent != 0 && elapseMs < throttleMinMs && !coversFull &&
            !(gpuWindow &&
              throttleWin &&
              XGpuRenderBackend_windowDegraded(throttleWin)))
        {
            int r;
            for (r = 0; r < whole->count; ++r)
                XRegion_addRect(&top->m_dirty, &whole->rects[r]);
            return 0;
        }
        if (throttleWin)
            XGpuRenderBackend_setWindowLastPresentMs(throttleWin, nowMs);
    }
    return 1;
}
#endif /* GPU && !PARTIAL */

/** @brief  整窗退化逃生门（XGUI_FLUSH_FULLFALLBACK=1 生效）。
 *  @details 帧区域计算在 FULL / DIRECT / PARTIAL 三腿共用同一套三级
 *           回退（region → m_dirty 包围盒 → 整窗 contentsRect），本 helper
 *           供三腿共用第 ② 级的「是否退化为整窗」判定：置任意非 "0" 值
 *           时脏区回退改走整窗 contentsRect（诊断/对拍用）。
 *           static 缓存，进程内只读一次环境变量（同 XGPU_PRESENT_MICRO /
 *           XGPU_DEGRADED_FULL_REPRESENT 惯用法）。 */
static bool xwidget_flushFullFallbackRequested(void)
{
    static int requested = -1;
    if (requested < 0)
    {
        const char* value = XSystem_environment("XGUI_FLUSH_FULLFALLBACK");
        requested = (value && *value &&
                     !(value[0] == '0' && value[1] == 0)) ? 1 : 0;
    }
    return requested != 0;
}

/** @brief 是否把多矩形脏区收拢为外接矩形（旧口径，诊断回退用）。
 *  @details 默认 0（新口径：逐矩形绘制 + 逐矩形提交）。置 1 恢复 2026-10-27
 *           口径（绘制区/提交区双双退化为脏区外接矩形）。 */
static bool xwidget_flushBboxMergeRequested(void)
{
    static int requested = -1;
    if (requested < 0)
    {
        const char* value = XSystem_environment("XGUI_FLUSH_BBOX_MERGE");
        requested = (value && *value &&
                     !(value[0] == '0' && value[1] == 0)) ? 1 : 0;
    }
    return requested != 0;
}

/**
 * @brief 是否把脏区入队回退到「按控件自身客户区」（旧口径，诊断回退用）。
 * @details 默认 0（新口径：按 XWidget_visibleRegion 裁剪，滚动容器内容件
 *          的视口外像素不入队）。置 1 恢复旧口径（只按自身客户区裁剪），
 *          用于对照测量与异常回退。
 */
static bool xwidget_dirtyVisibleClipDisabled(void)
{
    static int disabled = -1;
    if (disabled < 0)
    {
        const char* value = XSystem_environment("XGUI_DIRTY_NO_VISIBLE_CLIP");
        disabled = (value && *value &&
                    !(value[0] == '0' && value[1] == 0)) ? 1 : 0;
    }
    return disabled != 0;
}

volatile unsigned long g_flushBsCount;
volatile unsigned long g_exposeEvtCount;
volatile unsigned long g_postPaintCount;

void XWidget_flushBackingStore(XWidget* self, const XRegion* region)
{
    ++g_flushBsCount;
#if XBACKINGSTORE_ON && XPLATFORMBACKINGSTORE_ON && XPLATFORMINTEGRATION_ON
    XWidget* top;
    XBackingStore* store;
    XRegion whole;
    XRect contents;
    XRect wholeBbox;
    XSize size;
    int64_t wprofT0;
    int64_t wprofMark;
    /* [抑制账本按帧隔离 2026-11-08] 本次 flush 的绘制段内发生的「被抑制
     * 标脏」次数。原先直接读全局 g_paintSuppressedDirty，而该全局只在
     * 「本帧确要绘制」的分支里清零 ⇒ ① 不绘制的 flush（region 空/脏区
     * 不命中）会读到**上一帧甚至别的顶层**的残留值，凭空强制补投一帧；
     * ② 绘制段内嵌套别的顶层的 flush（弹层同步重绘）会把它清零，外层
     * 帧的抑制计数被吃掉 ⇒ 该补投的没补投（2026-10-26「画面冻结」同
     * 类风险）。改成「进入绘制段前保存、清零、退出时取自己的值再复原」
     * 的栈式记账：计数严格等于本帧本顶层的绘制期标脏次数。
     * coveredThisFrame/outerCovered 同法管理「他人绘制期标脏」计数
     * （g_paintCoveredDirty，见其定义注）：本帧内被本帧覆盖的伪脏在尾部
     * 从 m_dirty 扣掉，不再强制补投。
     * presentSkipped=本帧提交被 present 限频闸跳过（该闸会把提交矩形并回
     * top->m_dirty 等尾部重投）。伪脏扣减会扫掉这些刚并回的矩形 ⇒ 跳过的
     * present 永不上屏；故 presentSkipped 置位时一律不做扣减（见扣减处注）。 */
    int suppressedThisFrame = 0;
    int outerSuppressed = 0;
    int coveredThisFrame = 0;
    int outerCovered = 0;
    int presentSkipped = 0;
    if (!self) return;
    wprofT0 = xwidget_wprof_now();
    wprofMark = wprofT0;
    /* [wprof] frame chain H3: PAINT dispatch -> flush entry (pre-flush
       slice of paint handling; the paintEvent body itself runs inside). */
    if (xwidget_wprofOn && xwidget_wprofPaintDispNs != 0)
    {
        xwidget_wprof_add(XW_WPROF_SEG_PEV, xwidget_wprofPaintDispNs);
        xwidget_wprofPaintDispNs = 0;
    }
    top = self->m_isWindow ? (XWidget*)self : XWidget_topLevel(self);
    if (!top || !top->m_isWindow) return;
    /* 可见性闸门（2026-10-04 关闭残影根修）：隐藏前入队的 PAINT 在
     * hide→主窗恢复之后才被处理时，本 flush 会把陈旧内容重新 blit 到
     * 已恢复的画面上（真机拖动对话框后关闭，标题条带残留实证）。隐藏
     * 窗口的 flush 无展示语义直接丢弃；重新 show 时 setVisible→整窗
     * update 会重新入队 PAINT，不丢首帧。
     * [最小化不 paint 2026-11-07] 对标 Qt 6.8：最小化窗口 isVisible()
     * 仍为真，但合成器不产出 paint 事件。已在途 PAINT（最小化前投递）
     * 也必须在这里挡下，否则投递侧的三道最小化闸只挡住「新投递」，
     * 在途事件仍会驱动整窗 paintTree+上屏。脏区保留 m_dirty，show
     * 时由既有 show 补画路径重新入队，不丢首帧。
     * [2026-11-08] 判据=窗口侧事实（xwidget_paintSuppressedByMinimize），
     * 不读控件镜像：镜像可能被 overrideWindowState 纯逻辑改写。 */
    if (!top->m_visible || xwidget_paintSuppressedByMinimize(top)) return;
    if (!top->m_windowHandle)
        XWidget_createWindow(top);
    store = top->m_backingStore;
    if (!store) {
        store = XBackingStore_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                        (XWindow*)top->m_windowHandle);
        if (!store) return;
        top->m_backingStore = store;
    }
    XSize_init(&size, top->m_windowRect.width, top->m_windowRect.height);
    XBackingStore_resize(store, &size);
    xwidget_wprof_seg(XW_WPROF_SEG_PREP, &wprofMark);
    XRegion_init(&whole);
 #if XGUI_BACKINGSTORE_RENDER_MODE == XGUI_BACKINGSTORE_RENDER_MODE_FULL
    {
        /* FULL 模式按 LVGL v9 定义为「整帧光栅 + 全屏刷」：帧区域恒为
           整窗（丢弃传入 region）——lv_refr.c 在 FULL 分支把失效区主动
           扩成整屏（disp->inv_areas[0] = scr_area），flush 回调收到的
           也是整屏。桌面若要脏区化提交，请走 DIRECT 模式（LVGL 的高效
           增量路径），不要改 FULL 的语义。
           m_contentsRect 已被 m_contentsMargins 扣掉 CSD 标题栏条带；
           换角整帧覆盖统一在下方「整帧脏闩」单点完成（FULL/DIRECT 同点，
           见 g_xwidgetForceFullFrameFor 注）。 */
        contents = top->m_contentsRect;
        XRegion_addRect(&whole, &contents);
    }
 #else
    /* [rprof] 帧区域来源分账（XGPU_W_FRAME_PROF 门控）：expose=EXPOSE
       整窗，evt=PAINT 携带区域，dirty=脏区包围盒回退，full=脏区空整窗
       兜底（首显/resize 域），gpu=降级整窗抬升。稳态出现 expose/full
       高占比即「区域生产侧没活干、flush 侧自造整窗」的直接证据。 */
    if (xwidget_wprof.on)
    {
        extern volatile int g_xgui_rprofFlushSrc;
        if (g_xgui_rprofFlushSrc == 1)
        {
            xwidget_rprof.srcExpose += 1;
            g_xgui_rprofFlushSrc = 0;
        }
        else if (region && region->count > 0)
            xwidget_rprof.srcEvt += 1;
        else if (top->m_dirty.count > 0)
            xwidget_rprof.srcDirty += 1;
        else
            xwidget_rprof.srcFull += 1;
    }
    if (region && region->count > 0)
    {
        XRegion_copy(region, &whole);
        /* [Qt update 合并语义：PAINT 快照 ∪ 当前脏区 2026-11-08]
         * 对标 Qt 6.8 QWidgetWindow::handleUpdateRequest —— 它**忽略**
         * QUpdateLaterEvent 携带的区域，按控件此刻累积的 dirty 区一次画完
         * （qwidgetwindow.cpp：`toClean = dirty; dirty = QRegion();`）。
         * 本框架此前直接信 PAINT 事件入队时的**快照**：一次推送里连续
         * 标脏 N 个单元格 ⇒ 首个事件只含第 1 格，其余 N-1 格要等尾部重投
         * 再画，**N 笔标脏 = N 帧**（数字量页 16 点 × 10Hz 实测 159.8fps）。
         * 取并集后同一轮事件循环内的标脏合并进本帧，一次画完；绘制期间
         * 新产生的脏区仍落 m_dirty，由 flush 尾部重投（语义不变）。
         * 事件快照仍要并进来：EXPOSE 区域可能不在 m_dirty 里（老内容已被
         * 平台丢弃），只画脏区会漏掉暴露块。
         * 诊断回退：XGUI_FLUSH_DIRTY_UNION=0 恢复「只信快照」旧口径。 */
        {
            static int unionInit = -1;
            static int unionOn = 1;
            if (unionInit < 0) {
                const char* uv = XSystem_environment("XGUI_FLUSH_DIRTY_UNION");
                unionOn = !(uv && *uv && uv[0] == '0' && uv[1] == 0);
                unionInit = 1;
            }
            if (unionOn && top->m_dirty.count > 0)
            {
                XRegion merged;
                XRegion_init(&merged);
                XRegion_united(&whole, &top->m_dirty, &merged);
                XRegion_deinit(&whole);
                whole = merged;
            }
        }
    }
    else if (top->m_dirty.count > 0)
    {
        /* P0-4（2026-09-25）脏区限绘：region 未携带时优先用当前脏区
           回退（弹窗/菜单 flush(NULL) 只刷真实脏区），不再整窗
           contentsRect 退化——整窗重绘在 GPU 直通持久 FBO 上表现为
           全页帧对闪变与覆盖层（FPS 面板）被整帧重排的可见抖动。
           回退链尾部仍保留整窗（m_dirty 空且无 region=首显/resize）。
           XGUI_FLUSH_FULLFALLBACK=1 恢复整窗退化（诊断用）。 */
        if (xwidget_flushFullFallbackRequested())
        {
            contents = top->m_contentsRect;
            XRegion_addRect(&whole, &contents);
        }
        else
        {
            /* [逐矩形 2026-10-30] 脏区回退**保留多矩形**：与 PAINT 事件
               携带的区域同口径（绘制/提交都按真实脏矩形走），不再退化
               成外接矩形。旧口径下「几个分散小块」的外接框几乎覆盖整
               窗 ⇒ 每次 popup/menu 的 flush(NULL) 都放大成整窗重绘 +
               整窗上屏（板端 3.8MB/s 的另一条来源）。
               慢路顾虑（O(控件×矩形)）已被「拆分派发时表面裁剪收窄到
               单块矩形」化解：每块的实际绘制量∝该块面积，与整块 bbox
               反复重画相比反而更省。 */
            XRegion_copy(&top->m_dirty, &whole);
        }
    }
    else {
        contents = top->m_contentsRect;
        XRegion_addRect(&whole, &contents);
    }
 #endif
    /* 降级帧恢复：上一帧提交了降级 GPU 帧时，本帧呈现区域强制抬升为
       整窗（重绘+读回+提交都覆盖整窗），保证屏幕最终一致（详见
       degradedFramePending 处注释）。[逐窗会话 2026-11-25] 挂起标志
       按窗读写（条目字段）——只消费/清零**本窗**的挂起，弹层与主窗
       互不串扰。整窗帧天然免于呈现限频跳帧（coversFull 判定）。
       XGPU_DEGRADED_FULL_REPRESENT=1 回退。
       [2026-12-08 必须含 CSD 条带] 降级粘性期（软腿）每帧都置位挂起
       ⇒ 每帧抬升。抬升矩形此前用 m_contentsRect（**扣掉 CSD 标题栏
       条带**）——但软腿提交腿的 flush 是整窗 BitBlt（含条带），条带
       区域 paint 没画（快照图该区域=初始化/残留）⇒ 空白/重影条带被
       糊上屏 = 标题栏闪烁。抬升改用含条带的整窗矩形（对齐下方
       「整帧脏闩」的 m_windowRect 口径：paintTree+装饰都吃 whole）。 */
    if (top->m_windowHandle &&
        XGpuRenderBackend_windowDegradedFramePending(
            (XWindow*)top->m_windowHandle))
    {
        static int degradedRecoveryInit = -1;
        static int degradedRecoveryOff = 0;
        if (degradedRecoveryInit < 0)
        {
            const char* dr =
                XSystem_environment("XGPU_DEGRADED_FULL_REPRESENT");
            degradedRecoveryOff =
                dr && *dr && !(dr[0] == '0' && dr[1] == 0) ? 1 : 0;
            degradedRecoveryInit = 1;
        }
        if (!degradedRecoveryOff)
        {
            XRegion_clear(&whole);
            contents = top->m_contentsRect;
            XRegion_addRect(&whole, &contents);
            /* 含 CSD 条带的整窗（见上方 2026-12-08 注）：条带也进
               paint 范围，装饰条带重画，软腿整窗 flush 才不糊空白。 */
            XRegion_addRect(&whole, &top->m_windowRect);
            XGpuRenderBackend_setWindowDegradedFramePending(
                (XWindow*)top->m_windowHandle, 0);
        }
    }
    /* 【整帧脏闩·统一点 2026-10-18】换角（0↔180 几何不变、无 Expose）后
       必须整帧重画，否则旧角像素长留。此处**必须在 region/脏区分支与降级
       帧块之后**覆盖：
        - FULL 分支丢传入 region 重置为 m_contentsRect（已扣掉 CSD 标题栏
          条带），DIRECT 分支 region 非空时原样复制 region——两条路都画不到
          条带；只靠 XWidget_updateRect 入脏也不行（PAINT region 未必含
          条带，实测 build-direct=RENDER_MODE_1(DIRECT) 下 region 恒非空，
          分支内闩点永远不命中 → 标题栏留旧角内容且持久不重绘）；
        - 降级帧块会把 whole 改回 contentsRect，同样不能压过整帧诉求。
       闩按窗口归属（别的顶层 flush 不消费）、单次消费。
       入脏用的 m_windowRect 是含条带的整窗矩形：paintTree+装饰都吃 whole，
       随后 present 在 FULL 模式恒整窗提交、DIRECT 模式按本 region 提交。 */
    if (g_xwidgetForceFullFrameFor == top)
    {
        g_xwidgetForceFullFrameFor = NULL;
        XRegion_clear(&whole);
        /* 窗口**局部**整窗矩形（whole 域为局部，见 setContentRotation 注）。 */
        XRect_init(&contents, 0, 0, top->m_windowRect.width,
                   top->m_windowRect.height);
        XRegion_addRect(&whole, &contents);
    }
    /* 【旋转态强制整帧 2026-10-19】top 有效角≠0 时本 flush 抬升为整帧
       （与上方换角闩同点覆盖，位于降级帧块之后）：90/180/270 的局部提
       交链（present 旋转映射按 region 逐矩形出设备矩形）在弹层开合/
       局部失效场景实测三症——①弹层开态拼接撕裂（FPS 面板/状态文本多
       副本、新旧 FPS 值同屏、静止不自愈，目验⑤a/⑤c 实锚）；②弹层收
       起后弹窗区残影持久不回绘（⑤c）；③旋转态主窗控件局部重绘呈现丢
       失（「窗口方向」combo 旋转态呈现区空白、paintEvent 完整执行而像
       素不落，目验 B 组主诉）。rot≠0 属特殊显示模式（横竖屏切换），
       正确性优先，交互驱动的 flush 频率下整帧代价可接受（换角闩同口
       径）；paintTree 整帧重绘+present 整幅映射后屏幕恒为纯新帧，三症
       同源消除。0° 直通零改动（不走本分支，恒原路局部提交）。 */
    if (top->m_windowHandle &&
        XWindow_contentRotationDegrees(
            (XWindow*)top->m_windowHandle) != 0)
    {
        XRegion_clear(&whole);
        XRect_init(&contents, 0, 0, top->m_windowRect.width,
                   top->m_windowRect.height);
        XRegion_addRect(&whole, &contents);
    }
    /* 本帧呈现区域包围盒（whole 定稿后一次收拢，三处共用）：两遍求
       bbox——单遍增量版在后续矩形把 sc.x/sc.y 左/上拉走时 x+width
       随之左移，右/下边界被静默收窄（多矩形脏区表面裁剪错误根因，
       远端第五轮修复，2026-09-25 合并重放）。消费点：表面裁剪、呈现
       限频整窗判定、脏区读回矩形（readbackRect）；逻辑与原先三处
       逐矩形展开逐位一致，仅消去重复。 */
    {
        int r;
        int maxRx1 = 0;
        int maxRy1 = 0;
        wholeBbox.x = 0;
        wholeBbox.y = 0;
        wholeBbox.width = 0;
        wholeBbox.height = 0;
        for (r = 0; r < whole.count; ++r) {
            const XRect* rc = &whole.rects[r];
            int rx1 = rc->x + rc->width;
            int ry1 = rc->y + rc->height;
            if (r == 0) {
                wholeBbox = *rc;
                maxRx1 = rx1;
                maxRy1 = ry1;
                continue;
            }
            if (rc->x < wholeBbox.x) wholeBbox.x = rc->x;
            if (rc->y < wholeBbox.y) wholeBbox.y = rc->y;
            if (rx1 > maxRx1) maxRx1 = rx1;
            if (ry1 > maxRy1) maxRy1 = ry1;
        }
        wholeBbox.width = maxRx1 - wholeBbox.x;
        wholeBbox.height = maxRy1 - wholeBbox.y;
    }
    /* 【逐矩形绘制 + 逐矩形提交 2026-10-30 框架根修】多矩形脏区**不再**
     * 收拢为包围盒。
     *
     * 旧口径（2026-10-27 引入）把 whole 收拢成单个外接矩形，代价是：
     * 「绘制区」与「提交区」双双退化成**脏区外接矩形**——分散的小脏区
     * （顶栏时钟 + 右下悬浮层 + 页内读数）外接框几乎覆盖整窗，于是每帧
     * 整窗重绘 + 整窗上屏。RK3568 板端实测（Modbus 从站页，DIRECT 模式）：
     * 稳态每帧 paint≈35ms + flush≈60~80ms ≈ 100ms，2 帧/秒 ⇒ 事件循环
     * 每 0.5~1s 空洞 150~240ms ⇒ 485 应答出现 2% 的 149~250ms 尖刺
     * （pyserial 直连 p50=2.9ms / p99=235ms），上屏量 3.8MB/s。
     *
     * 新口径：保留多矩形。
     *   ① 绘制：paintTree 的多矩形分支**逐矩形派发**（XWidget_paintTree
     *      的 count>1 拆分分支），每块把表面裁剪收窄到该矩形 ⇒ 矩形之间
     *      的间隙像素**不被触碰**；
     *   ② 提交：平台 present 按 region **逐矩形**提交（X11 每块一次
     *      XPutImage，Drive/Posix/Graphics/XPlatformNativeWindow_posix.c
     *      的 present 已是逐矩形循环），上屏量回落到真实脏区量级；
     *   ③ 不变量「绘制像素集 == 提交像素集」恒等 ⇒ 双缓冲两块内容不再
     *      分叉（提交区同步到另一块缓冲的也是同一批矩形），间隙像素既
     *      不被重画也不被上屏 ⇒ 无残影/无陈旧像素上屏。
     *
     * 口径变化（须知）：① 顶层控件的 paintEvent 变为**每矩形一次**
     *    （原为每 flush 一次）——「绘制活动率」口径（每 paintEvent 计
     *    一帧）随之按矩形数放大，HUD 的 FPS 读数不再等于 flush 率；这是
     *    「绘制活动」的真实计数，不是回归。② 2026-10-27 记录的「重绘
     *    节奏闸被整倍架空」担忧同步缓解：拆分派发时表面裁剪收窄到单块
     *    矩形，每块的实际绘制量∝该块面积（原先是整块 bbox 反复重画）。
     * 诊断回退：XGUI_FLUSH_BBOX_MERGE=1 恢复旧口径（收拢为包围盒）。 */
    if (whole.count > 1 && xwidget_flushBboxMergeRequested())
    {
        XRegion_clear(&whole);
        XRegion_addRect(&whole, &wholeBbox);
    }
    /* [rprof] 帧侧画像：矩形像素和=本帧实际绘制/提交面积，包围盒=
       带宽上限（多矩形拆分前的表面裁剪口径）。两值差距大即「同帧
       多点失效」，包围盒接近整窗即「触摸阵发提交税」的直接证据。 */
    if (xwidget_wprof.on && whole.count > 0)
    {
        unsigned long long sumPix = 0;
        unsigned long long bboxPix =
            (unsigned long long)wholeBbox.width *
            (unsigned long long)wholeBbox.height;
        int r;
        for (r = 0; r < whole.count; ++r)
            sumPix += (unsigned long long)whole.rects[r].width *
                      (unsigned long long)whole.rects[r].height;
        xwidget_rprof.frmSumPix += sumPix;
        xwidget_rprof.frmBboxPix += bboxPix;
        xwidget_rprof.frmHits += 1;
        if (sumPix > xwidget_rprof.maxFrmSumPix)
            xwidget_rprof.maxFrmSumPix = sumPix;
        if (bboxPix > xwidget_rprof.maxFrmBboxPix)
            xwidget_rprof.maxFrmBboxPix = bboxPix;
    }
    /*
     * paint 事件携带的是入队时的脏区快照。先从当前脏区移除本次将要
     * 绘制的部分，避免把事件入队后新增的区域一并清掉。repaint() 直接
     * 传入 top->m_dirty 时无需计算差集；绘制期间产生的新 update 会重新
     * 进入 top->m_dirty，并在函数末尾继续排队。
     */
    XWidget_attrSet(&top->m_attributes, XWidgetAttribute_PendingUpdate, false);
    if (whole.count > 0)
    {
        if (region == &top->m_dirty || top->m_dirty.count <= 0)
        {
            XRegion_clear(&top->m_dirty);
        }
        else
        {
            XRegion_subtracted(&top->m_dirty, &whole, &top->m_dirty);
            /* FULL 模式 whole 仅覆盖当前 contentsRect；PAINT 事件携带的
             * 入队时脏区快照可能含有几何收缩前（顶层默认 640x480 几何
             * 期）的历史矩形——它永远画不到、也扣不掉，flush 尾部据
             * m_dirty.count>0 永久重投，形成「弹层打开期间按重绘耗时
             * 倒数自续」的重绘风暴（昆仑通态 A33 真机 2026-09-28：工
             * 具按钮菜单打开即 ~30Hz/76% CPU，关闭即恢复）。按事件语义
             * 消费这份快照：DIRECT/PARTIAL 下 region ⊆ whole，此扣减
             * 为恒等空操作，桌面行为逐位不变。 */
            if (top->m_dirty.count > 0 && region && region->count > 0)
                XRegion_subtracted(&top->m_dirty, region, &top->m_dirty);
        }
    }
    xwidget_wprof_seg(XW_WPROF_SEG_REGION, &wprofMark);
    if (whole.count > 0) {
        /* [绘制期标脏抑制 2026-10-25] 整段绘制（含 GPU/PARTIAL 各腿）
         * 期间禁止 addDirtyRegion 重投 PAINT：paintEvent 内部改控件状态
         * （性能悬浮层每帧 setText）会自激成环，安卓真机大面积重绘时
         * 卡死在定时器红黑树旋转。脏区仍照常并入 m_dirty，尾部统一收口。 */
        ++g_paintDispatching;
        /* [2026-10-26 回归根修] 本次绘制期的抑制计数归零：flush 尾部
         * 据此判断「本次绘制是否发生过被抑制的标脏」，决定是否强制
         * 补投（见 g_paintSuppressedDirty 注）。
         * [按帧隔离 2026-11-08] 清零前先把外层（嵌套 flush）的值存到
         * outerSuppressed/outerCovered，绘制段退出时取本帧值存
         * suppressedThisFrame/coveredThisFrame 再还原外层值——全局计数器
         * 只承载「当前正在绘制的这一帧」的计数，不跨帧、不跨顶层残留。 */
        outerSuppressed = g_paintSuppressedDirty;
        outerCovered = g_paintCoveredDirty;
        g_paintSuppressedDirty = 0;
        g_paintCoveredDirty = 0;
        /* [顶层预填底 2026-10-27 框架根修] 对标 Qt
         * QWidgetPrivate::paintBackground 的 **asRoot 分支**
         * （qwidget.cpp:2290-2303）：顶层控件上屏绘制前**总是**先用
         * Window 角色色回填本次绘制区域（autoFillBackground 且其刷子
         * 不透明时除外），不论该控件是否开了自动填充。
         * 这是子控件局部重绘**不留残影**的根防线——Qt 的重画从顶层开
         * 始（顶层先填底，再遍历子树画子控件），任何不透明白底的子控件
         * （如 XLabel 缺省 autoFillBackground=false）其旧像素都由顶层
         * 这一次回填覆盖。XGui 此前**无此环节**：paintTree 只派发
         * paintEvent、背景由各控件自行决定是否填 ⇒ 不透明白底子控件局部
         * 重绘必留旧像素（XLabel 多行动态文本的「渲染残影」即此，2026-10-07
         * 立案项的框架根因；此前仅在 demo 侧拆单行缓解，属绕行）。
         * 口径：只填**本次绘制区域**（Qt fillRegion 语义同款），不整页
         * 铺底——整页铺底的像素成本（最大化约 250 万像素/帧）由各控件
         * 自己的背景负责。 */
#if !(XPLATFORMINTEGRATION_ON && XGPU_ON && \
      XGUI_BACKINGSTORE_RENDER_MODE != XGUI_BACKINGSTORE_RENDER_MODE_PARTIAL)
        /* 非 GPU 直通构建（PARTIAL/GPU 裁剪）：直写后备存储像素。
           GPU 直通构建的同名逻辑在下方会话获取之后（P1-3），那里才能
           知道本帧是否真的拿到窗口会话。 */
        {
            XImage* fillImage = XBackingStore_paintImage(store);
            if (fillImage) {
                XPalette fillPal = XWidget_palette(top);
                XColor bg = XPalette_color(&fillPal,
                                           XPaletteColorGroup_Active,
                                           XPaletteColorRole_Window);
                uint32_t argb = XColor_rgba(&bg);
                float fillDpr = XImage_devicePixelRatio(fillImage);
                int fi;
                /* [DPR 对齐 2026-11-09] whole 保持逻辑域（与 PAINT 事件/
                 * 脏区账本同域），XImage_fillRect 直写的是**后备存储像素**
                 * ——物理后备图像上逐矩形 ×dpr 映射后再填（对标 Qt
                 * qbackingstore.cpp:117-149 beginPaint 对 region ×factor
                 * 的合域语义；边坐标取整保相邻矩形无缝）。dpr=1 旧链
                 * 逐位不变。 */
                for (fi = 0; fi < whole.count; ++fi) {
                    if (fillDpr != 1.0f) {
                        XRect devRect =
                            xwidget_mapRectToDevice(&whole.rects[fi],
                                                    fillDpr);
                        XImage_fillRect(fillImage, &devRect, argb);
                    }
                    else {
                        XImage_fillRect(fillImage, &whole.rects[fi], argb);
                    }
                }
            }
        }
#endif /* !(GPU 直通构建) */
        /* 后端或平台集成被裁剪/尚未建立时，repaint 仍必须同步派发
           paintEvent；区别仅是没有 XImage 可供绘制、也不会执行上屏。 */
        if (!XBackingStore_paintImage(store)) {
            XWidget_paintTree(top, &whole);
        }
        else {
        int64_t wprofFls0;
#if XPLATFORMINTEGRATION_ON && XGPU_ON && \
    XGUI_BACKINGSTORE_RENDER_MODE != XGUI_BACKINGSTORE_RENDER_MODE_PARTIAL
        /* GPU 直通（阶段 2）：请求 GPU 时获取窗口直通会话；失败自动回退
           软件/阶段 1。PARTIAL 模式保持离屏 readback（tile 缓冲语义）。 */
        XGpuRenderBackend* gpuWindow = NULL;
        int64_t wprofLeg0;
        /* 呈现限频闸判定值（分叉前由 xwidget_presentThrottleAllow 统一
           决策，见该函数注）；0=本帧跳过提交（GPU/软件腿同闸）。 */
        int presentThisFrame = 1;
        /* [DPR 门禁 2026-11-09] GPU 快路全是恒等变换假设：fillRect 的
           GPU 快径遇非平移基变换即逐原语 painterGpuFallback 整帧降级，
           字形图集键亦不含 dpr 维度——DPR 模式下后备图像带 scale(dpr)
           基变换，直通会话会把整帧退化成逐原语软回退。与旋转支持闸
           （win32/posix 平台层 dpr>1 判 unsupported）同一 gating 套路：
           dpr>1 不 acquire，NULL 干净落回软件腿（XBackingStore_flush
           已在公共层 ×dpr 合域）。开关关闭时放行（旧链无基变换）；
           XGUIAPPLICATION_ON=0 裁剪构建恒放行（与 XBackingStore.c
           xbs_backingStoreDpr 同款守卫，声明在该开关内）。 */
        int gpuDprAllowed = 1;
#if XGUIAPPLICATION_ON
        gpuDprAllowed = !XGuiApplication_highDpiRenderingEnabled() ||
            XWindow_devicePixelRatio((XWindow*)top->m_windowHandle) <= 1.0f;
#endif /* XGUIAPPLICATION_ON */
        /* [GPU 门禁：无原生窗不 acquire 2026-10-25] 子控件形态对话框
           （XInputDialog/XFileDialog 等）的顶层桥接窗无自有原生窗——
           winId 回落虚拟自增 id（XWindow_createHandle 的 fbdev 风格
           兜底），拿去做 GL 会话的 HWND 必败（IsWindow 拒）。放行则
           双重损伤：acquire 失败烧掉失败预算+冷却（XGPU_WINDOW_RETRY_
           MAX_FAILURES=3/500ms），且先拆掉既有主窗会话（尺寸不匹配
           即 destroy）——主窗下一帧又被 360x140 虚拟窗重探，日志里
           反复 "[xgpu] session retry: failed twice (window=… 360x140)"
           由此而来（probe 实测 hwnd=0x17 虚拟 id；诊断工作流复核：
           会话单例跨窗口拆建是失败放大器）。门禁：仅真实挂接了原生
           窗的顶层（XWindow_isNativeWindowAttached）才允许 acquire，
           其余走软件腿，预算留给真窗口。 */
        /* [逐窗会话 2026-11-25] 门禁删 gpuPrimary：会话已按窗归属（每窗
         * 独立 GL/VK 上下文，acquire 不再触碰别窗条目），combo/menu 弹层、
         * 对话框等次级顶层 acquire 自己的会话，不再拆建主窗会话——旧
         * 「弹窗白屏根治」的拆建根因（全局单例按尺寸复用）已结构性消除，
         * 该注释与 XWindowType_Window 闸一并作废。保留 requested + 原生
         * 窗挂接 + DPR 三闸；首建成本（VK ~76ms/窗一次性）随窗摊销。
         * [A/B 归属 2026-11-26] 曾临时恢复本闸（弹层回软件腿）做归属
         * 判定：VK 弹窗门禁仍黑（overall=31.2），且 HEAD 态（撤全部
         * 本轮改动）同黑（overall=3.3）——整屏黑为既有 VK 显示栈问题
         * （AGENTS.md 挂账「VK 长跑黑屏」家族），与本轮逐窗化无关，
         * 闸维持删除态。 */
        {
            if (XGpuRenderBackend_requested() && top->m_windowHandle &&
                XWindow_isNativeWindowAttached((XWindow*)top->m_windowHandle) &&
                gpuDprAllowed)
                gpuWindow = XGpuRenderBackend_acquireForWindow(
                    (XWindow*)top->m_windowHandle,
                    top->m_windowRect.width, top->m_windowRect.height);
        }
        if (gpuWindow)
        {
            /* 会话首帧补绘（2026-09-25）：激活会话实测启动首次全绘的
               上屏不完整（此后任何一次全窗重绘内容即完整），GPU 会话
               首次挂接后强制再排一次全窗更新，由下一帧补齐。
               [逐窗会话 2026-11-25] 逐窗一次性（reupdateDone 随条目）：
               每个窗的首帧各补一次，不再「静态单次仅首窗受益」。 */
            XWindow* reupdateWin = (XWindow*)top->m_windowHandle;
            if (!XGpuRenderBackend_windowReupdateDone(reupdateWin))
            {
                XGpuRenderBackend_setWindowReupdateDone(reupdateWin, true);
                XWidget_update(top);
            }
        }
        /* [P1-3 GPU 唯一渲染器 2026-11-21] 顶层预填底色：GPU 会话下必须
           经 XPainter 走 GPU 原语。原实现直写后备存储像素（XImage_fillRect），
           而窗口直通换链上屏的可见性真相源是 FBO —— CPU 侧的底色不会出现
           在屏幕上（背景残留上一帧/花屏）。软件腿（gpuWindow==NULL）保持
           原直写路径，逐位零变化。
           位置必须在会话获取之后：只有这里才知道本帧是否真拿到窗口会话，
           acquire 失败时仍能落到直写兜底。 */
        {
            XImage* fillImage = XBackingStore_paintImage(store);
            if (fillImage) {
                XPalette fillPal = XWidget_palette(top);
                XColor bg = XPalette_color(&fillPal,
                                           XPaletteColorGroup_Active,
                                           XPaletteColorRole_Window);
                uint32_t argb = XColor_rgba(&bg);
                float fillDpr = XImage_devicePixelRatio(fillImage);
                int fi;
                if (gpuWindow) {
                    XPainter bgPainter;
                    bool bgBegun = false;
                    XPainter_init(&bgPainter, NULL);
                    if (XPainter_begin_image(&bgPainter, fillImage))
                        bgBegun = true;
                    for (fi = 0; fi < whole.count; ++fi) {
                        if (bgBegun) {
                            /* [2026-12-07 体检三订正] painter 分支传**逻辑
                               域** rect：begin_image 已从图像挂 dpr 基变换
                               （XPainter_begin_image 读 imageDpr 折入基变
                               换），手工 ×dpr 再传 = 双重映射（与子控件
                               autoFill 填充同款口径）。gpuWindow 下 DPR
                               门禁保证 fillDpr==1，两写法今日重合，属
                               潜在订正。 */
                            XPainter_fillRect(&bgPainter, &whole.rects[fi],
                                              argb);
                        }
                        else {
                            /* 直写后备像素：无 painter 基变换可依，保持
                               手工 ×dpr 映射。 */
                            XRect devRect = (fillDpr != 1.0f)
                                ? xwidget_mapRectToDevice(&whole.rects[fi],
                                                          fillDpr)
                                : whole.rects[fi];
                            XImage_fillRect(fillImage, &devRect, argb);
                        }
                    }
                    if (bgBegun)
                        XPainter_end(&bgPainter);
                    XPainter_deinit(&bgPainter);
                }
                else {
                    for (fi = 0; fi < whole.count; ++fi) {
                        XRect devRect = (fillDpr != 1.0f)
                            ? xwidget_mapRectToDevice(&whole.rects[fi],
                                                      fillDpr)
                            : whole.rects[fi];
                        XImage_fillRect(fillImage, &devRect, argb);
                    }
                }
            }
        }
#endif /* GPU && !PARTIAL */
        xwidget_wprof_seg(XW_WPROF_SEG_ACQUIRE, &wprofMark);
        g_paintTargetImage = XBackingStore_paintImage(store);
        /* 表面裁剪：按刷区域外接矩形设置（对标 Qt drawWidget →
           setSystemClip(toBePainted)，设备坐标）。paintTree 递归期间
           所有像素写入限幅在脏区内，控件 setClipRect 不可绕过。
           矩形用上方收拢的 wholeBbox（两遍求法注释见收拢处）。
           [DPR 对齐 2026-11-09] 表面裁剪是**设备像素**坐标，DPR 模式下
           后备图像已是物理尺寸 ⇒ wholeBbox ×dpr 映射后下发（Qt 侧
           toBePainted 本就在设备域）。**不回写 wholeBbox**：呈现限频
           coversFull 判定与 GPU 脏区读回 readbackRect 仍消费逻辑域
           wholeBbox（与 top->m_windowRect 同域比较；GPU 会话已被上方
           DPR 门禁关闭，读回腿只在 dpr=1 生效）。 */
        {
            XImage* surfaceImage = XBackingStore_paintImage(store);
            float surfaceDpr = XImage_devicePixelRatio(surfaceImage);
            if (surfaceDpr != 1.0f) {
                XRect surfaceBbox =
                    xwidget_mapRectToDevice(&wholeBbox, surfaceDpr);
                XPainter_setSurfaceClipRect(&surfaceBbox, surfaceImage);
            }
            else {
                XPainter_setSurfaceClipRect(&wholeBbox, surfaceImage);
            }
        }
        XBackingStore_beginPaint(store, &whole);
        xwidget_wprof_seg(XW_WPROF_SEG_BEGPNT, &wprofMark);
#if XGUI_BACKINGSTORE_RENDER_MODE == XGUI_BACKINGSTORE_RENDER_MODE_PARTIAL
        {
            XRect tile;
            XRegion tileRegion;
            /* [DPR 对齐 2026-11-09] nextTile 返回**设备域** tile（平台
               缓冲已是物理尺寸）：flushTileBatched 直接消费设备 tile
               （攒批/上屏都是像素域，正确），但 XWidget_paintTree 与
               窗口装饰消费逻辑域——painter 基变换自带 scale(dpr) 会把
               逻辑绘制再映射到物理，设备域直传会双倍放大。dpr 取绘制
               图像标签，1.0 恒等（÷/× 互逆，tile 恢复原值）。 */
            float tileDpr = XImage_devicePixelRatio(
                XBackingStore_paintImage(store));
            /* 攒批入口经平台句柄直达（XBackingStore 公共包装不在本模块
               所有权内；present 决策全部由平台层攒批策略触发）。 */
            XPlatformBackingStore* platform = XBackingStore_handle(store);
            XRegion_init(&tileRegion);
            while (XBackingStore_nextTile(store, &tile)) {
                /* XWidget_paintTree 接收的是区域集合。不能把 XRect 直接
                 * 强转传入，否则第二个 tile 的 x/y 会被解释为 count/指针。 */
                XRegion_clear(&tileRegion);
                if (tileDpr != 1.0f) {
                    XRect logicalTile = xwidget_mapRectFromDevice(&tile,
                                                                  tileDpr);
                    XRegion_addRect(&tileRegion, &logicalTile);
                }
                else {
                    XRegion_addRect(&tileRegion, &tile);
                }
                XWidget_paintTree(top, &tileRegion);
                /* 请求攒批（对标 Qt 高频局部更新按帧合批）：本调用只把
                   tile 内容并入攒批缓冲，present 由攒批决策触发（相邻
                   合并/超 1/4 屏预算/16ms 帧界）；攒批关闭时退化为逐片
                   即时上屏。 */
                XPlatformBackingStore_flushTileBatched(
                    platform, (XWindow*)top->m_windowHandle, &tile, NULL);
            }
            XRegion_deinit(&tileRegion);
            /* 帧末显式边界强制收批：所有已请求攒批的 tile 在本帧内终究
               上屏（最终一致性，不丢帧）。 */
            XPlatformBackingStore_flushPendingTiles(
                platform, (XWindow*)top->m_windowHandle);
            XBackingStore_endPaint(store);
        }
#else
        XWidget_paintTree(top, &whole);
        XBackingStore_endPaint(store);
        xwidget_wprof_seg(XW_WPROF_SEG_PAINT, &wprofMark);
#if XPLATFORMINTEGRATION_ON && XGPU_ON && \
    XGUI_BACKINGSTORE_RENDER_MODE != XGUI_BACKINGSTORE_RENDER_MODE_PARTIAL
        /* 呈现限频全腿闸：决策先于 GPU/软件分叉（跳帧帧不再区分腿）。 */
        presentThisFrame = xwidget_presentThrottleAllow(top, gpuWindow,
                                                        &whole, &wholeBbox);
        if (!presentThisFrame)
            presentSkipped = 1; /* 提交矩形已并回 top->m_dirty，伪脏扣减须让路 */
        if (gpuWindow &&
            !XGpuRenderBackend_windowDegraded(
                (XWindow*)top->m_windowHandle))
        {
            /* GPU 上屏双通道。默认=回读+BitBlt：SwapBuffers 换链在
               RDP/远程显示栈下帧不可达——FBO 内容经逐点探针证实正确
               稳定，但屏幕停帧/闪烁（2026-09-24 实测，远端作者登记的
               「GPU 直通默认开交互白屏」同源）。回读 +0.5ms 换取任何
               显示环境下的确定性可见；XGPU_PRESENT=swap 切回换链
               （物理显示/真机驱动栈零拷贝更快）。
               framePresented 诚实上报（XGUI_PRESENT_HONEST 默认 1）：
               按后端真实返回值置位，供截图选择内容来源（谎报会让截图
               读到错误通道）；置 0 回退旧「无条件置 true」谎报行为。 */
            const char* presentMode = NULL;
#if !defined(XGUI_PRESENT_HONEST)
#define XGUI_PRESENT_HONEST 1
#endif
#if XGUI_PRESENT_HONEST
            bool presented;
            bool gpuPresented;
#endif
            /* 呈现限频（2026-09-25 引入，2026-09-29 上提）：原 GPU 腿私
               有闸已上提为全提交腿共用（xwidget_presentThrottleAllow，
               GPU/软件分叉前统一决策），本腿只消费 presentThisFrame。
               历史动机：重绘循环 ~250Hz 时每帧全窗读回+BitBlt 上传
               （800x600≈1.9MB/帧）在远程/虚拟显示栈（RDP/OrayIdd）上
               泛滥成持续闪烁；FBO 内容持久，跳帧无损失（下一周期整帧
               补上）；绘制帧率不受影响（仅限上屏）。 */
            if (presentThisFrame)
            {
                presentMode = XSystem_environment("XGPU_PRESENT");
                /* [P1-1 GPU 唯一渲染器 2026-11-21] 缺省腿由 readback 翻转为
                   swap：目标是「FBO 直接换链上屏、零 CPU 像素回读」。
                   历史默认 readback 的成因是 RDP/虚拟显示栈下 SwapBuffers
                   帧不可达（2026-09-24 白屏/闪烁实锤）——那是**显示栈**的
                   限制，不该成为默认口径；远程/异常显示环境用显式
                   `XGPU_PRESENT=readback` 回退（原默认行为原样保留）。
                   代价：本腿不再产出 paintImage 内容，依赖 CPU 侧像素的
                   消费者（截图/软件腿兜底）需自行走 readback。 */
                if (!presentMode || !*presentMode)
                    presentMode = "swap";
                /* [2026-12-07 swap 不可达粘性降级] 驱动侧报「acquire 反复
                   超时 ⇒ 换链不可达」（windowAcquireStalled，驱动连续
                   计数 ≥3 或 32 帧滚动均值 >20ms）后，本会话粘性改走
                   readback：虚拟显示栈下
                   swap 图像不被消费，每帧 acquire 都阻塞 60~100ms（拖动
                   = 高频整窗重绘 = 每帧都赌一次 acquire，实测 Intel vk
                   驱动内部 SleepConditionVariableSRW 阻塞），界面卡死/
                   拖动不跟随。readback 通道实测 acquire 0.14ms/85FPS。
                   计数在 acquire 真恢复（连续成功）后清零自动回 swap。
                   [2026-12-07 注释订正] 本转换对 **env 显式 "swap" 同样
                   生效**（保护性行为：显式 swap 在虚拟显示栈上一样每帧
                   阻塞；原注「env 显式不抢」与代码不符）。诊断对照请改
                   用 XGPU_PRESENT=readback 显式回退，勿写 swap。 */
                if (presentMode &&
                    presentMode[0] == 's' && presentMode[1] == 'w' &&
                    presentMode[2] == 'a' && presentMode[3] == 'p' &&
                    presentMode[4] == '\0' &&
                    XGpuRenderBackend_windowAcquireStalled(
                        (XWindow*)top->m_windowHandle))
                {
                    presentMode = "readback";
                }
            }
            xwidget_wprof_seg(XW_WPROF_SEG_DECIDE, &wprofMark);
            if (presentThisFrame && presentMode &&
                presentMode[0] == 's' &&
                presentMode[1] == 'w' && presentMode[2] == 'a' &&
                presentMode[3] == 'p' && presentMode[4] == '\0')
            {
                wprofLeg0 = xwidget_wprof_now();
#if XGUI_PRESENT_HONEST
                presented = XGpuRenderBackend_presentToWindow(gpuWindow);
                /* [任务 C 2026-11-01] gpuPresented = 「GPU 已把整幅窗口内容
                   呈现到屏幕」：presentToWindow 内部是 FBO→默认帧缓冲整幅
                   blit + swapBuffers（xgld_present_to_window），窗口直通
                   会话的 FBO 是持久缓冲、始终持有整窗内容 ⇒ 这一次呈现
                   已覆盖全窗，框架提交腿再 XPutImage 同一片区域即为
                   重复搬运（板端实测：swap 腿 CPU 反而比回读腿高 1.3%
                   单核，根因即此处多出的 XPutImage）。
                   画面无损：板端 xwd 逐像素比对，swap 腿与回读腿输出
                   逐像素一致（剔除时钟噪声后模式差异行 = 0）。
                   例外：软件双缓冲形态（SoftwareDouble）需把提交区同步
                   进另一块缓冲，跳过 flush 会破坏双帧配对 ⇒ 仍走 flush。 */
                gpuPresented = presented;
                if (!presented)
                {
                    /* swap 失败回退 BitBlt flush 通道（保底可见性）：窗口
                       直通模式帧末不读回（painterGpuEndFrame），backing
                       image 没有本帧内容，先 readback 合并才可提交。 */
                    presented = XGpuRenderBackend_readback(
                        gpuWindow, XBackingStore_paintImage(store));
                    /* [2026-12-07 swap 不可达粘性降级] swap 不可达（驱动侧
                       acquire 连续超时上报 false）⇒ 本会话粘性 degraded，
                       后续帧直接走 readback，不再每帧赌 swap。 */
                    XGpuRenderBackend_setSessionDegraded(gpuWindow, true);
                }
                /* XBackingStore_flush 为 void 无结果可查：平台后备存储
                   不在位时 flush 是静默空操作，此时按实不置位。 */
                if (presented && !XBackingStore_handle(store))
                    presented = false;
                wprofFls0 = xwidget_wprof_now();
                if (!gpuPresented ||
                    XPlatformBackingStore_bufferMode(
                        XBackingStore_handle(store)) ==
                        XPlatformBackingStoreMode_SoftwareDouble)
                {
                    XBackingStore_flush(store, &whole,
                                        (XWindow*)top->m_windowHandle, NULL);
                }
                xwidget_wprof_add(XW_WPROF_LEG_FLS, wprofFls0);
                /* [2026-12-08 DIB 节流同步·已移除] 曾试加「present 后 100ms
                   节流把快照读回同步进 DIB」——A/B 实测（拖动风暴+最大化
                   往返，60fps 逐帧差分）：同步开=标题文字 AA 每 4~5s 尖峰
                   28 次（读回字节与 swapchain 呈现字节在文字 AA 边缘差
                   ±1-2，DWM 周期采样 DIB 即文字闪）；同步关=0 尖峰。且
                   拖动黑闪的真根因是孤儿交换链图泄漏（已修）+ IMMEDIATE
                   tearing（已改 FIFO），均不需要 DIB 同步。维持 P1-3 原
                   设计：swap 直通模式帧末不读回、不同步 DIB。
                   [2026-12-08 残留实现删除] 上面注释宣称「已移除」，实际
                   该 100ms 节流 readback 一直在跑（注释与实现相反）：
                   最大化 resize 后 DIB 按契约清零/白底，节流同步把旧布局
                   内容错位读回，WM_PAINT 期间的 DIB 消费路径提交空/错位
                   标题栏 ⇒ 标题栏「正常→空白→重影→正常」三段瞬态
                   （ValveCycleGui 连接+最大化 60s 探针实测 7 组间歇尖峰，
                   空帧持续 ~83ms 肉眼可见）。删掉后 DIB 只在真实需要处
                   更新：swap 失败保底 flush 前已有全帧 readback，不依赖
                   后台节流同步。A/B 判据不变：同步关=0 尖峰。 */
                XGpuRenderBackend_setSessionPresented(gpuWindow, presented);
#else /* XGUI_PRESENT_HONEST=0：旧谎报行为，忽略后端结果。 */
                XGpuRenderBackend_presentToWindow(gpuWindow);
                XGpuRenderBackend_setSessionPresented(gpuWindow, true);
#endif
                xwidget_wprof_add(XW_WPROF_LEG_P2W, wprofLeg0);
            }
            else if (presentThisFrame)
            {
                wprofLeg0 = xwidget_wprof_now();
#if XGUI_PRESENT_HONEST
                /* 脏区读回（P-dirty-readback 2026-09-25）：默认通道只把
                   本帧呈现区域（whole 的单包围盒——多矩形区域沿项目
                   「单包围盒」纪律取 bbox，见上方 wholeBbox 收拢处）从
                   FBO 读回到后备图像，替代每帧全窗读回（800x600≈1.9MB/
                   帧是 GPU 提交链最大单项开销）；全窗帧（首绘/resize/
                   全窗失效）bbox 即整窗，自然退化为原全帧读回，行为
                   等价。flush 仍按 whole 逐矩形 BitBlt，读回 bbox ⊇
                   whole，提交内容与整帧读回逐位一致；后备图像其余区域
                   保持上一帧内容不参与本次 flush。
                   XGPU_DIRTY_READBACK=1 回退全帧读回（排障开关，沿
                   XGUI_FLUSH_FULLFALLBACK 先例：默认新行为，置 1 回退）；
                   readbackRect 失败（非 GL 驱动等）自动回退整帧读回。 */
                static int dirtyReadbackFallback = -1;
                if (dirtyReadbackFallback < 0)
                {
                    const char* dr =
                        XSystem_environment("XGPU_DIRTY_READBACK");
                    dirtyReadbackFallback =
                        dr && *dr && !(dr[0] == '0' && dr[1] == 0) ? 1 : 0;
                }
                /* readback 失败即 FBO→image 未发生，flush 只能提交陈旧
                   帧，按实置 false；flush 照常执行，保底可见性不回退。
                   限频跳帧时整分支跳过：FBO 内容持久，屏幕保留上一
                   呈现帧，下一周期整帧补上。 */
                presented = false;
                if (!dirtyReadbackFallback)
                    presented = XGpuRenderBackend_readbackRect(
                        gpuWindow, XBackingStore_paintImage(store),
                        wholeBbox.x, wholeBbox.y,
                        wholeBbox.width, wholeBbox.height);
                if (!presented)
                    presented = XGpuRenderBackend_readback(
                        gpuWindow, XBackingStore_paintImage(store));
                if (presented && !XBackingStore_handle(store))
                    presented = false;
                wprofFls0 = xwidget_wprof_now();
                XBackingStore_flush(store, &whole,
                                    (XWindow*)top->m_windowHandle, NULL);
                xwidget_wprof_add(XW_WPROF_LEG_FLS, wprofFls0);
                /* [P1 双轨 2026-11-25] presented 置本窗会话。 */
                XGpuRenderBackend_setSessionPresented(gpuWindow, presented);
#else
                XGpuRenderBackend_readback(
                    gpuWindow, XBackingStore_paintImage(store));
                wprofFls0 = xwidget_wprof_now();
                XBackingStore_flush(store, &whole,
                                    (XWindow*)top->m_windowHandle, NULL);
                xwidget_wprof_add(XW_WPROF_LEG_FLS, wprofFls0);
                XGpuRenderBackend_setSessionPresented(gpuWindow, true);
#endif
                xwidget_wprof_add(XW_WPROF_LEG_DRB, wprofLeg0);
            }
        }
        else
        {
            /* 软件模式（gpuWindow=NULL）与降级帧的提交腿（2026-09-25
               修复：present 诚实化重构时 flush 被收进 gpuWindow 分支，
               软件模式从此零提交=整窗白屏，激活会话实测复现）。
               降级帧额外先补读回：窗口直通模式帧末无读回，backing
               image 停在陈旧内容，直接 flush 会把陈旧/空白帧糊上屏
               ——这正是 GPU 模式闪烁的来源（降级标志逐帧翻转时，
               新鲜帧与陈旧帧交替上屏）。
               呈现限频（2026-09-29）：本腿纳入全腿闸——presentThisFrame=0
               的跳帧帧整段跳过（提交矩形已由闸并回 top->m_dirty，flush
               尾部重投 PAINT 保尾帧）；降级帧闸内永不跳（见
               xwidget_presentThrottleAllow 注），恢复链语义不变。 */
            if (presentThisFrame)
            {
                wprofLeg0 = xwidget_wprof_now();
                if (gpuWindow)
                    XGpuRenderBackend_readback(
                        gpuWindow, XBackingStore_paintImage(store));
                /* [2026-12-07 体检五·软腿必须收口驱动帧] 本腿不走
                   presentToWindow（VK 唯一的帧收口+present 点），帧保持
                   开放；closeWindowFrame 只清画家槽不收帧 ⇒ 下一 flush
                   begin_frame_impl 走「异常残留丢弃」腿把开放帧整帧废弃
                   ——健康帧（探测恢复后 avg>20ms 衰减窗内 windowDegraded
                   仍真，软腿连跑）名下已 acquire 未 present 的交换链图
                   就此孤儿化（Vulkan 无归还通道），2~3 张即耗尽池 ⇒
                   acquire 全超时 ⇒ 立刻再粘性化 ⇒ 5s timeout=0 探测
                   （粘性期无 present ⇒ 无图归还）永远拿不到闲置图，
                   「探测成功自动回 swap」设计承诺被打破、永久降级。
                   收口后：降级帧=提交不 present（不碰图，无孤儿）；
                   健康帧=提交+present（图归还显示队列，无孤儿）；
                   帧已关（GL/逐 painter 收口）时 endFrame 对
                   !recording 早退，零副作用。 */
                if (gpuWindow)
                    XGpuRenderBackend_endFrame(gpuWindow);
                wprofFls0 = xwidget_wprof_now();
                XBackingStore_flush(store, &whole,
                                    (XWindow*)top->m_windowHandle, NULL);
                xwidget_wprof_add(XW_WPROF_LEG_FLS, wprofFls0);
                /* [P1 双轨 2026-11-25] 软件提交腿按实置 false（本窗会话）。 */
                XGpuRenderBackend_setSessionPresented(gpuWindow, false);
                /* [2026-12-08 删除置位·自激根修] 此前本腿每帧置位
                   degradedFramePending ⇒ 下一帧呈现区域强制抬升整窗 ⇒
                   粘性软腿期任何周期 repaint（光标/心跳日志/轮询状态）
                   都变成整窗帧 ⇒ 永久自激循环（ValveCycleGui 连接+
                   最大化实测每 600ms 一次整窗 flush）。设计本意
                   （2026-09-28「降级帧后整窗恢复」）针对的是「GL 调用
                   失败帧 FBO 内容不可信」——该情形如今走 swap 分支的
                   readback 保底 flush（全帧内容完整上屏），不需要也不
                   依赖本置位；粘性软腿帧内容健康，局部脏区足够。
                   置位点全框架仅此一处 ⇒ 删除即打断自激。整窗正确性
                   仍由 resize/expose 全窗帧 + 抬升含条带口径保证。 */
                xwidget_wprof_add(XW_WPROF_LEG_SOFT, wprofLeg0);
            }
        }
            if (gpuWindow)
            {
                wprofLeg0 = xwidget_wprof_now();
                /* 帧边界收口：keep-open 保持，或顶点压力达阈值时提前
                   endFrame 并让下一 flush 重开帧（见 XPainter_closeWindowFrame
                   注释）。旧路径只清活动标记，VK 上会跨 flush 累积到
                   顶点容量上限后逐原语软件回退。[P4 2026-11-25] 参数化：
                   只收本窗（gpuWindow 会话）条目。 */
                XPainter_closeWindowFrame(gpuWindow);
                xwidget_wprof_add(XW_WPROF_LEG_FEND, wprofLeg0);
            }
#else
        wprofFls0 = xwidget_wprof_now();
        XBackingStore_flush(store, &whole, (XWindow*)top->m_windowHandle, NULL);
        xwidget_wprof_add(XW_WPROF_LEG_FLS, wprofFls0);
#endif /* GPU && !PARTIAL */
#endif
        xwidget_wprof_seg(XW_WPROF_SEG_COMMIT, &wprofMark);
        }
        /* 绘制段结束，恢复标脏重投（与上方 ++g_paintDispatching 配对）。
         * [按帧隔离 2026-11-08] 先取出本帧的两个计数，再把全局还原成
         * 外层帧（若有嵌套 flush）的值，见函数首部 suppressedThisFrame 注。 */
        suppressedThisFrame = g_paintSuppressedDirty;
        coveredThisFrame = g_paintCoveredDirty;
        g_paintSuppressedDirty = outerSuppressed;
        g_paintCoveredDirty = outerCovered;
        /* [自激环收窄 2026-11-08] 他人绘制期产生的脏区（coveredThisFrame）
         * 若落在本帧绘制区 whole 内，像素已由本帧（paintTree 先父后子，
         * 该子件随后以新状态重画）更新，属伪脏：就地扣掉，避免尾部据它
         * 再强制补投一帧——这就是「绘制→标脏→补投→再绘制」反馈链的
         * 闭合点。未被本帧覆盖的部分保留，仍按「脏区未清即补投」补投，
         * 不丢更新（2026-10-26 冻结根因不复发）。存在自脏（①：控件在
         * 自己的 paintEvent 里改自己、像素已画旧值）时不做扣减，照旧补投。
         * 【两道让路条件 2026-11-08 三轮复审】扣减只是「省一帧」的优化，
         * 任何可能让像素丢失的帧一律放弃扣减、走保守补投：
         *  ① presentSkipped：提交限频闸把本帧提交矩形并回了 top->m_dirty
         *     （xwidget_presentThrottleAllow 跳帧分支），扣减会把它们扫掉
         *     ⇒ 被跳过的 present 永无补投、画面停在陈旧帧；
         *  ② whole.count != 1（多矩形拆分派发）：paintTree 对多矩形逐趟
         *     重发顶层 paintEvent，子件可能已在**更早一趟**以旧状态画完，
         *     用并集 whole 扣减会连它的脏区一起扫掉 ⇒ 旧像素滞留。单矩形
         *     帧内「先父后子」的覆盖关系才是成立的。 */
        if (coveredThisFrame > 0 && suppressedThisFrame == 0 &&
            !presentSkipped && whole.count == 1 &&
            top->m_dirty.count > 0)
            XRegion_subtracted(&top->m_dirty, &whole, &top->m_dirty);
        --g_paintDispatching;
    }
        g_paintTargetImage = NULL;
    XRegion_deinit(&whole);
    XPainter_clearSurfaceClipRect();
    xwidget_wprof_seg(XW_WPROF_SEG_TAIL, &wprofMark);
    /* 保留绘制期间或本次快照未覆盖的脏区，并确保它最终会再次派发。 */
    if (top->m_dirty.count > 0)
    {
        /* [2026-10-26 回归根修] 本次绘制期若发生过被抑制的标脏，必须
         * **强制补投**：抑制路径已把 PendingUpdate 置真，若仍按旧条件
         * 「!alreadyPending」判断则该条件恒假，本次绘制产生的脏区永久
         * 滞留 m_dirty 而不再派发 PAINT——真机症状即「触摸后画面不刷新、
         * 只有光标跟随」。强制补投走事件队列（非绘制栈内递归），既补回
         * 丢失的更新，又保留绘制期抑制门。
         * [按帧隔离 2026-11-08] 判据取本帧局部值（不再读全局残留）：
         * 不绘制的 flush 不会因上一帧/别顶层的计数而凭空多补一帧。
         * [自激环收窄 2026-11-08] 触发条件仍是「本帧绘制期发生过标脏」，
         * 但能走到这里说明 m_dirty 仍有内容——他人绘制期产生的伪脏已在
         * 上面按本帧绘制区扣减；全被覆盖时 m_dirty 为空、外层 if 不成立、
         * 不补投（反馈链闭合），只有未覆盖部分才补投（不丢更新）。 */
        bool suppressed = (suppressedThisFrame > 0 || coveredThisFrame > 0);
        bool alreadyPending = XWidget_attrTest(
            &top->m_attributes, XWidgetAttribute_PendingUpdate);
        XWidget_attrSet(&top->m_attributes,
                        XWidgetAttribute_PendingUpdate, true);
        if ((!alreadyPending || suppressed) &&
            top->m_windowHandle && top->m_visible)
        {
            if (!XWidget_postPaintEvent(top))
                XWidget_attrSet(&top->m_attributes,
                                XWidgetAttribute_PendingUpdate, false);
        }
    }
    else
    {
        XWidget_attrSet(&top->m_attributes,
                        XWidgetAttribute_PendingUpdate, false);
    }
    xwidget_wprof_seg(XW_WPROF_SEG_REPOST, &wprofMark);
    /* [wprof] frame chain H4: flush exit closes the async frame (fr =
       first dirty enqueue .. here) and stamps the inter-frame gap start. */
    if (xwidget_wprofOn)
    {
        int64_t nowNs = XDateTime_currentNSecsSinceEpoch();
        if (xwidget_wprofFrameStartNs != 0)
        {
            xwidget_wprof_add(XW_WPROF_SEG_FR, xwidget_wprofFrameStartNs);
            xwidget_wprofFrameStartNs = 0;
        }
        xwidget_wprofFlushEndNs = nowNs;
    }
    xwidget_wprof_add(XW_WPROF_LEG_TOT, wprofT0);
#else
    (void)self;
    (void)region;
#endif /* XBACKINGSTORE_ON && XPLATFORMBACKINGSTORE_ON && XPLATFORMINTEGRATION_ON */
}

/* ==================== 快照与离屏渲染公开入口（对标 QWidget::grab/render） ====================
 * [DPR 统一 2026-11-12] grab 两条路径的输出规格单源化（a4d9af05 合规扫描
 * 整改清单 P1#12）：路径 1（后备深拷贝）在 a4d9af05 已按物理像素+dpr 标签
 * 收口；路径 2（同步重绘）与 XWidget_grab_2 此前仍是逻辑画布+dpr=1——
 * 同一函数两条路径输出规格分叉（dpr>1 时比 Qt 少一倍像素且无标签）。
 * 现按 Qt QWidget::grab（qwidget.cpp:5260-5262 `QPixmap res(r.size()*dpr);
 * res.setDevicePixelRatio(dpr)`）把路径 2/grab_2 统一到 DPR 感知：
 * 画布 round(逻辑×dpr) 物理分配 + dpr 标签回挂，返回图像逻辑尺寸=像素/dpr
 * 与控件一致（消费侧 XPainter_drawImage 按 dpr 约定 1:1 物理落图）。
 * dpr 单源 = 绘制目标图像标签（XBackingStore_paintImage 挂载；dpr=1 时
 * 两路径与旧实现逐位一致——qt-align 既有 grab 用例的像素口径不变）。
 * XWidget_render / XWidget_render_2 与效果源快照仍为逻辑画布（恒 1.0）：
 * 两个 render 入口的输出交给调用方 painter 合成（其状态 dpr 负责缩放），
 * 效果源快照在控件本地逻辑域内完成效果管线（XGraphicsEffect_drawWidget
 * 的源/垫边/回贴全链逻辑域），均非本清单条目，维持现状并在此立此存照。 */

bool XWidget_render(XWidget* self, XPainter* painter, const XRect* targetRect)
{
    XRect target;
    XImage* image;
    bool drawn;
    int width;
    int height;
    if (!self || !painter) return false;
    width = XWidget_width(self);
    height = XWidget_height(self);
    if (width <= 0 || height <= 0) return false;
    if (targetRect) {
        target = *targetRect;
        /* 简化：仅支持与控件等尺寸的目标矩形（无平移缩放矩阵推导）。
           尺寸不一致直接拒绝，由调用方先行 XImage_scaled 等缩放。 */
        if (target.width != width || target.height != height) return false;
    }
    else
    {
        XRect_init(&target, 0, 0, width, height);
    }
    /* 离屏快照恒逻辑画布（dpr=1）：目标尺寸由调用方 painter 的状态 dpr
       在 drawImage 合成时接管（见本段头注释「XWidget_render」条）。 */
    image = xwidget_createSnapshotImage(width, height);
    if (!image) return false;
    /* 本入口不接 flags ⇒ 按 Qt 缺省 DrawWindowBackground|DrawChildren 走
       同一条离屏路径（遮罩按 Qt render 口径生效：根自身遮罩参与求交；
       DrawWindowBackground 由公开 render 入口消费 ⇒ 重定向根先回填
       palette Window 底，autoFillBackground=false 时同样生效）。 */
    if (!xwidget_renderSubtree(self, image, 0, 0,
                               XWIDGET_RENDER_FLAGS_DEFAULT, true)) {
        XClassDelete(image);
        return false;
    }
    /* 经调用方绘制器输出：目标平移/裁剪/合成属性全部由 painter 现有
       状态接管（源完全等尺寸，目标只需一个绘制原点）。 */
    drawn = XPainter_drawImage(painter, image, target.x, target.y);
    XClassDelete(image);
    return drawn;
}

bool XWidget_render_3(XWidget* self, XPainter* painter,
                      const XPoint* targetOffset, const XRect* sourceRect,
                      XWidgetRenderFlags flags)
{
    XRect source;
    XImage* image;
    bool drawn;
    int width;
    int height;
    int offsetX;
    int offsetY;
    int64_t x1;
    int64_t y1;
    int64_t x2;
    int64_t y2;
    if (!self || !painter) return false;
    width = XWidget_width(self);
    height = XWidget_height(self);
    if (width <= 0 || height <= 0) return false;
    if (sourceRect)
        source = *sourceRect;
    else
        XRect_init(&source, 0, 0, width, height);
    if (source.width <= 0 || source.height <= 0) return false;
    /* 源区域先与控件矩形求交钳位（Qt 只拒绝**交叠为空**的源矩形：
       QWidget::grab qwidget.cpp:5257 `if (!r.intersects(rect()))
       return QPixmap();`；QWidget::render 对空 paintRegion 同样直接返回，
       qwidget.cpp:5158/5682）。越界/负原点一律钳到 [0,w)×[0,h)，交叠
       为空才 false——与 XWidget_grab_2 的钳位口径一致。中间量用 int64
       防止 x+width 溢出（Qt 侧 QRect 相交用 qint64 比较，同式）。 */
    x1 = source.x;
    y1 = source.y;
    x2 = x1 + (int64_t)source.width;
    y2 = y1 + (int64_t)source.height;
    if (x1 < 0) x1 = 0;
    if (y1 < 0) y1 = 0;
    if (x2 > width) x2 = width;
    if (y2 > height) y2 = height;
    if (x1 >= x2 || y1 >= y2) return false;
    XRect_init(&source, (int)x1, (int)y1, (int)(x2 - x1), (int)(y2 - y1));
    offsetX = targetOffset ? targetOffset->x : 0;
    offsetY = targetOffset ? targetOffset->y : 0;
    /* 快照画布 = 钳位后源区域尺寸（逻辑画布 dpr=1，与 XWidget_render
       同规格：输出交给调用方 painter 的 dpr 状态合成）。origin 取
       (-source.x,-source.y) ⇒ 源区域左上角映射到画布 (0,0)，与
       XWidget_grab_2 的抓取路径同源；renderSubtree 内部把脏区反向平移
       回控件坐标（2026-11-22 根修），消费 PAINT 矩形的控件在非零原点
       源区域下同样正确。 */
    image = xwidget_createSnapshotImage(source.width, source.height);
    if (!image) return false;
    /* 公开 render 入口 ⇒ 允许按 flags 消费 DrawWindowBackground（重定向根
       先回填 palette Window 底；显式缺该位时仍从全透明起画）。 */
    if (!xwidget_renderSubtree(self, image, -source.x, -source.y, flags,
                               true)) {
        XClassDelete(image);
        return false;
    }
    /* 源区域左上角落在 painter 坐标的 targetOffset——Qt
       qwidget.cpp:5700-5702 `offset = targetOffset; offset -=
       paintRegion.boundingRect().topLeft();` 同式（源的包围框左上角
       对应 targetOffset，随后整棵子树按该偏移绘制）。 */
    drawn = XPainter_drawImage(painter, image, offsetX, offsetY);
    XClassDelete(image);
    return drawn;
}

bool XWidget_render_2(XWidget* self, XPainter* painter,
                      const XPoint* targetOffset, const XRect* sourceRect)
{
    /* Qt 缺省 RenderFlags = DrawWindowBackground|DrawChildren
       （qwidget.cpp:5112 `render(painter, targetOffset, sourceRegion,
       RenderFlags(DrawWindowBackground | DrawChildren))`）。 */
    return XWidget_render_3(self, painter, targetOffset, sourceRect,
                            XWIDGET_RENDER_FLAGS_DEFAULT);
}

bool XWidget_render_device(XWidget* self, XPaintDevice* target,
                           const XPoint* targetOffset, const XRect* sourceRect,
                           XWidgetRenderFlags flags)
{
    XPainter painter;
    bool ok;
    if (!self || !target) return false;
    /* 对标 QWidget::render(QPaintDevice*)（qwidget.cpp:5119-5122）：
       `QPainter p(target); render(&p, targetOffset, sourceRegion,
       renderFlags);`。设备未开放 begin（未注册 beginPainter）时如实失败
       ——XWidget 自身的设备属于该情形（X 无 Qt 的 active shared painter
       模型，头注已登记为不支持）。 */
    XPainter_init(&painter, NULL);
    if (!XPainter_begin(&painter, target)) {
        XPainter_deinit(&painter);
        return false;
    }
    ok = XWidget_render_3(self, &painter, targetOffset, sourceRect, flags);
    XPainter_end(&painter);
    XPainter_deinit(&painter);
    return ok;
}

XImage* XWidget_grab(const XWidget* self)
{
    XWidget* widget = (XWidget*)self;
    XImage* image;
    int width;
    int height;
    float grabDpr;
    if (!self) return NULL;
    width = XWidget_width(widget);
    height = XWidget_height(widget);
    if (width <= 0 || height <= 0) return NULL;

    /* [DPR 统一 2026-11-12] 两条路径共用的 dpr 单源：绘制目标图像标签
       （XWidget_paintImage = 后备图像 / 无后备时 NULL→1.0）。与路径 1
       原先的取值来源逐位一致（XBackingStore_paintImage 标签）；离屏
       重定向进行中时返回重定向画布标签（嵌套 grab 继承外层规格）。
       非有限/≤0 兜底 1.0（XPainter_begin_image 同式）。dpr=1 时两路径
       与旧实现逐位一致。 */
    {
        XImage* paintImage = XWidget_paintImage(widget);
        grabDpr = (paintImage && !XImage_isNull(paintImage))
                      ? XImage_devicePixelRatio(paintImage)
                      : 1.0f;
        if (!(isfinite((double)grabDpr) && grabDpr > 0.0f))
            grabDpr = 1.0f;
    }

    /* 路径 1（已绘制顶层）：后备存储持有与本控件同尺寸的有效像素时
       直接深拷贝，忠实还原最近一次上屏内容（含 PARTIAL 瓦片合成结果），
       不触发任何重绘。仅对顶层控件生效——后备存储属于顶层控件，缓冲
       覆盖整个窗口；子控件走路径 2 独立重绘。快照流程重定向期间跳过，
       避免读到正在合成的中间状态。 */
    if (widget->m_isWindow && !xwidget_redirectRoot(widget))
    {
#if XBACKINGSTORE_ON && XPLATFORMBACKINGSTORE_ON && XPLATFORMINTEGRATION_ON
        XBackingStore* store = XWidget_backingStore(widget);
        XImage* paintImage = store ? XBackingStore_paintImage(store) : NULL;

        /* [P1-3c GPU 唯一渲染器 2026-11-21] swap 上屏模式下 paintImage
           不参与呈现（缺省 present 走 FBO→换链），直接深拷贝会拿到陈旧
           内容（截图内容区全黑即此）。这里先按需把 FBO 读回后备图像，
           让路径 1 的深拷贝与后续任何 CPU 消费者都看到最新一帧。
           触发条件收紧到「窗口会话存在 + 本帧确实 GPU present 过」：
           软件帧/降级帧不经本段（paintImage 本身就是真相源）。
           readback 失败不阻断——仍是旧行为（拷贝陈旧内容），由调用方
           的尺寸/内容校验兜底。 */
#if XPLATFORMINTEGRATION_ON && XGPU_ON
        if (paintImage && !XImage_isNull(paintImage) &&
            XGpuRenderBackend_windowFramePresented(
                (XWindow*)widget->m_windowHandle))
        {
            /* [逐窗会话 P1 2026-11-25] grab 按窗：presented 查询与会话
               取得都按本窗（NULL/未知窗即无 GPU 呈现，跳过 readback）。 */
            XGpuRenderBackend* gpuSession = XGpuRenderBackend_windowSession(
                (XWindow*)widget->m_windowHandle);
            if (gpuSession && XGpuRenderBackend_isWindowMode(gpuSession))
                XGpuRenderBackend_readback(gpuSession, paintImage);
        }
#endif /* XPLATFORMINTEGRATION_ON && XGPU_ON */
        /* [DPR 对齐 2026-11-09] 后备图像是**物理**像素（逻辑×dpr）：
           尺寸匹配按物理口径 round(逻辑×dpr) 判（Qt QImage-DPR 语义 =
           物理像素 + dpr 元数据，逻辑尺寸=像素/dpr）；命中后给输出图像
           挂同一 dpr 标签，grab 结果的逻辑尺寸保持与控件一致。dpr=1
           （含离屏快照/旧链）时 round(逻辑×1)=逻辑，判定与标签显式
           1.0 与旧实现逐位一致。grabDpr 取自函数入口的单源计算
           （XWidget_paintImage 标签），与此处后备图像同源同值。 */
        if (paintImage && !XImage_isNull(paintImage) &&
            XImage_width(paintImage) ==
                (int)floorf((float)width * grabDpr + 0.5f) &&
            XImage_height(paintImage) ==
                (int)floorf((float)height * grabDpr + 0.5f))
        {
            image = XImage_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
            if (image)
            {
                if (XBackingStore_toImage(store, image))
                {
                    /* 平台深拷贝（xpbs_deepCopy reinit）不携带 dpr 元数据，
                       按绘制图像标签回挂；XImage_setDevicePixelRatio 同值
                       早退，dpr=1 零副作用。 */
                    XImage_setDevicePixelRatio(image, grabDpr);
                    return image;
                }
                XClassDelete(image);
            }
        }
#endif /* XBACKINGSTORE_ON && XPLATFORMBACKINGSTORE_ON && XPLATFORMINTEGRATION_ON */
    }

    /* 路径 2（同步重绘）：从未上屏、后备数据缺失/尺寸不匹配或子控件
       场景下，创建临时画布并同步派发一次完整 paintEvent 子树绘制。
       [DPR 统一 2026-11-12] 画布与路径 1 同规格：round(逻辑×dpr) 物理
       分配 + dpr 标签回挂（Qt qwidget.cpp:5260-5262），消除同函数内
       两条路径的输出规格分叉。dpr=1 时与旧实现逐位一致。 */
    image = xwidget_createSnapshotImageDpr(width, height, grabDpr);
    if (!image) return NULL;
    /* Qt QWidget::grab 显式传 DrawWindowBackground|DrawChildren|IgnoreMask
       （qwidget.cpp:5246）：本控件自身遮罩不参与裁剪（整幅矩形快照），
       后代遮罩恒生效（qwidget.cpp:5774/5791）。
       【DrawWindowBackground 2026-11-26】grab 快照**先回填 palette Window
       底**——Qt 的 grab 走 render 的 DrawAsRoot 分支（qwidget.cpp:5246 →
       5724-5725 → 2288-2303），autoFillBackground=false 亦然；X 侧由
       windowBackgroundFill=true 置内部位，paintTreeRec 在重定向根
       paintEvent 之前按同一条件回填（xwidget_fillRedirectWindowBackground）。
       边界：带启用中图形效果的根走效果分支（在 paintBackground 之前返回，
       qwidget.cpp:5488-5521）⇒ 外层快照不回填，效果输出以外保持透明；
       效果源快照自身按 Qt pixmap() 口径只带 DrawChildren（qwidget.cpp:
       5872-5873），两处均与 Qt 同域。 */
    if (!xwidget_renderSubtree(widget, image, 0, 0,
                               XWIDGET_RENDER_FLAGS_GRAB, true)) {
        XClassDelete(image);
        return NULL;
    }
    return image;
}

XImage* XWidget_grab_2(const XWidget* self, const XRect* rect)
{
    XWidget* widget = (XWidget*)self;
    XImage* image;
    XRect source;
    int width;
    int height;
    float grabDpr;
    if (!self || !rect) return NULL;
    /* 源矩形以控件自身坐标给出。
     * 【批5 new-code#8 2026-11-06】越界改为与 rect() 求交裁剪
     * （对标 Qt QWidget::grab，qwidget.cpp:5257 `if (!r.intersects(rect()))
     * return QPixmap()`，render 前按交叠裁剪）：此前对越界/负原点
     * 直接返回 NULL，与 Qt 口径相反（Qt 只拒绝**交叠为空**的矩形）。
     * 交叠为空才返回 NULL；钳位后图像尺寸=交叠矩形尺寸。 */
    source = *rect;
    if (source.width <= 0 || source.height <= 0) return NULL;
    width = XWidget_width(widget);
    height = XWidget_height(widget);
    {
        int x1 = source.x < 0 ? 0 : source.x;
        int y1 = source.y < 0 ? 0 : source.y;
        int x2 = source.x + source.width;
        int y2 = source.y + source.height;
        if (x2 > width) x2 = width;
        if (y2 > height) y2 = height;
        if (x1 >= x2 || y1 >= y2) return NULL;
        XRect_init(&source, x1, y1, x2 - x1, y2 - y1);
    }
    /* [DPR 统一 2026-11-12] dpr 单源与 XWidget_grab 相同：绘制目标图像
       标签（XWidget_paintImage；无后备→1.0，非有限/≤0 兜底 1.0）。
       画布 round(逻辑源矩形×dpr) 物理分配 + dpr 标签回挂（Qt
       qwidget.cpp:5260-5262：res = r.size()*dpr + setDevicePixelRatio）；
       返回图像逻辑尺寸=像素/dpr=钳位后源矩形尺寸，与 dpr=1 旧实现
       的逻辑语义一致。 */
    {
        XImage* paintImage = XWidget_paintImage(widget);
        grabDpr = (paintImage && !XImage_isNull(paintImage))
                      ? XImage_devicePixelRatio(paintImage)
                      : 1.0f;
        if (!(isfinite((double)grabDpr) && grabDpr > 0.0f))
            grabDpr = 1.0f;
    }
    /* 复用现有 renderSubtree 抓取路径：把子树整体渲染到一张与源矩形
     * 等尺寸的临时画布上（渲染原点偏移到源矩形左上角，逻辑域），
     * 随后按源矩形裁出快照。 */
    image = xwidget_createSnapshotImageDpr(source.width, source.height,
                                           grabDpr);
    if (!image) return NULL;
    /* 同 XWidget_grab：IgnoreMask（qwidget.cpp:5246）——子区域抓图同样
       不受本控件自身遮罩裁剪（祖先遮罩仍由各自层的 paintTree 施加）；
       DrawWindowBackground 同 grab 口径**消费**（windowBackgroundFill=true：
       重定向根先回填 palette Window 底；带启用中效果的根走效果分支、
       不回填，与 Qt qwidget.cpp:5488-5521 同域）。 */
    if (!xwidget_renderSubtree(widget, image, -source.x, -source.y,
                               XWIDGET_RENDER_FLAGS_GRAB, true)) {
        XClassDelete(image);
        return NULL;
    }
    return image;
}

/* ==================== 事件分派（对标 QWidget::event） ==================== */

/*
 * XWidget_event_base 继承自 XObject（对标 QObject::event），按文档约定在
 * XWidget.h 中直接宏复用：XWidget_event_base(self, event) 展开为
 * XObject_event_base((XObject*)(self), (event))，经虚表 EXObject_Event 槽位
 * 分派到 VXWidget_event（按事件类型分发到 25 个控件事件虚函数）。
 */

/* ==================== 25 个公开事件槽入口（XWidget_*_base） ==================== */

/** @brief 生成公开事件槽入口：经对象虚表安全调用对应槽位。 */
#define XWIDGET_VT_DISPATCH(FuncName, SlotEnum) \
void XWidget_##FuncName##_base(XWidget* self, XEvent* event) \
{ \
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), "")) return; \
    if (!XClassGetVirtualFunc(self, SlotEnum, bool)) return; \
    XClassGetVirtualFunc(self, SlotEnum, void(*)(XWidget*, XEvent*))(self, event); \
}

/* [paintEvent 回归统一宏 2026-11-08] 此前 paintEvent 是专用实现，唯一差别
 * 是顶层控件上多一道帧节拍闸（2026-11-08 加，同日移除）。闸整体撤除后
 * 它与其余 24 个槽位逐字同构，故回归宏生成——顶层与子控件、普通窗口与
 * XWindowType_Popup 临时窗口（XComboBox 弹层/XMenu/工具提示）一律直通
 * 派发，不存在任何按窗口类型/窗口身份分叉的时间闸。 */
XWIDGET_VT_DISPATCH(paintEvent, EXWidget_PaintEvent)
XWIDGET_VT_DISPATCH(resizeEvent, EXWidget_ResizeEvent)
XWIDGET_VT_DISPATCH(moveEvent, EXWidget_MoveEvent)
XWIDGET_VT_DISPATCH(closeEvent, EXWidget_CloseEvent)
XWIDGET_VT_DISPATCH(focusInEvent, EXWidget_FocusInEvent)
XWIDGET_VT_DISPATCH(focusOutEvent, EXWidget_FocusOutEvent)
XWIDGET_VT_DISPATCH(enterEvent, EXWidget_EnterEvent)
XWIDGET_VT_DISPATCH(leaveEvent, EXWidget_LeaveEvent)
XWIDGET_VT_DISPATCH(keyPressEvent, EXWidget_KeyPressEvent)
XWIDGET_VT_DISPATCH(keyReleaseEvent, EXWidget_KeyReleaseEvent)
XWIDGET_VT_DISPATCH(inputMethodEvent, EXWidget_InputMethodEvent)
XWIDGET_VT_DISPATCH(contextMenuEvent, EXWidget_ContextMenuEvent)
XWIDGET_VT_DISPATCH(dragEnterEvent, EXWidget_DragEnterEvent)
XWIDGET_VT_DISPATCH(dragMoveEvent, EXWidget_DragMoveEvent)
XWIDGET_VT_DISPATCH(dragLeaveEvent, EXWidget_DragLeaveEvent)
XWIDGET_VT_DISPATCH(dropEvent, EXWidget_DropEvent)
XWIDGET_VT_DISPATCH(mousePressEvent, EXWidget_MousePressEvent)
XWIDGET_VT_DISPATCH(mouseReleaseEvent, EXWidget_MouseReleaseEvent)
XWIDGET_VT_DISPATCH(mouseDoubleClickEvent, EXWidget_MouseDoubleClickEvent)
XWIDGET_VT_DISPATCH(mouseMoveEvent, EXWidget_MouseMoveEvent)
XWIDGET_VT_DISPATCH(wheelEvent, EXWidget_WheelEvent)
XWIDGET_VT_DISPATCH(showEvent, EXWidget_ShowEvent)
XWIDGET_VT_DISPATCH(hideEvent, EXWidget_HideEvent)
XWIDGET_VT_DISPATCH(changeEvent, EXWidget_ChangeEvent)
XWIDGET_VT_DISPATCH(touchEvent, EXWidget_TouchEvent)
XWIDGET_VT_DISPATCH(tabletEvent, EXWidget_TabletEvent)
XWIDGET_VT_DISPATCH(touchDragEvent, EXWidget_TouchDragEvent)
XWIDGET_VT_DISPATCH(gestureEvent, EXWidget_GestureEvent)

/* ==================== 图形效果（对标 QWidget::graphicsEffect） ==================== */

XGraphicsEffect* XWidget_graphicsEffect(const XWidget* self)
{
    return self ? self->m_graphicsEffect : NULL;
}

bool XWidget_graphicsEffectDetach(XWidget* self, XGraphicsEffect* effect)
{
    if (!self || !effect || self->m_graphicsEffect != effect) return false;
    /* 只摘槽位，不释放 effect——调用方（XGraphicsEffect 的 Deinit 槽）正在
       销毁它。对标 Qt：detach 只把控件指针置空，删除动作由谁触发谁负责。 */
    self->m_graphicsEffect = NULL;
    xwidget_updateIsOpaque(self);
    XWidget_update(self);
    return true;
}

void XWidget_setGraphicsEffect(XWidget* self, XGraphicsEffect* effect)
{
    if (!self) return;
    if (self->m_graphicsEffect == effect) return;
    /* Qt：已有效果先删除再安装新效果，控件取得新效果所有权。 */
    if (self->m_graphicsEffect) {
        XGraphicsEffect* old = self->m_graphicsEffect;
        /* 卸载/切换前先经效果自身 update() 把旧效果包围盒（含模糊/
           投影外扩环）并入脏区——必须在 setSource(NULL)/删除之前：
           update 与 boundingRect 均依赖 m_source。此前删除分支零标脏，
           DIRECT 差带模式下残留的投影外溢环永不被覆写（弹层遮挡/
           脏区残环/窗口化 WM 同族第四例，昆仑通态实修点）。 */
        XGraphicsEffect_update(old);
        /* [P0-14 2026-11-11] 断源通知（对标 Qt
           QGraphicsEffectPrivate::setGraphicsEffectSource，
           qgraphicseffect_p.h:119-133：旧源存在时
           `flags |= SourceDetached` 后 `q_func()->sourceChanged(flags)`）。
           顺序必须「update → 通知 → 断源」：先让旧效果把外扩包围盒标脏，
           再告诉自定义效果"源要没了"（它们据此清缓存/脱离源），最后才
           把 m_source 置空——反过来通知里读 source() 会拿到 NULL，
           旧外扩环也可能漏标。 */
        XGraphicsEffect_sourceChanged_base(old,
                                      XGraphicsEffectChange_SourceDetached);
        /* 先断源再删：效果的 Deinit 槽会反查 m_source 做 detach，控件自己
           删效果时不需要那一步（外扩环已由上面的 update 标脏）。 */
        XGraphicsEffect_setSource(old, NULL);
        self->m_graphicsEffect = NULL;
        XClassDelete(old);
    }
    if (effect) {
        /* 同一效果不得同时挂在两个控件上（本机 Qt 6.8 实测：挂到第二个控件
           时原控件 graphicsEffect() 变 NULL）。不先摘下旧宿主，两控件会各自
           认为拥有它 ⇒ 任一控件析构 delete 后另一控件悬垂 + 二次释放。 */
        XWidget* previous = XGraphicsEffect_source(effect);
        if (previous && previous != self) {
            if (previous->m_graphicsEffect == effect)
                previous->m_graphicsEffect = NULL;
            xwidget_updateIsOpaque(previous);
            XWidget_update(previous);
            /* [P0-14 2026-11-11] 被第二个控件夺走同样是"断源"：
               对标 Qt setGraphicsEffectSource 的
               `if (source) flags |= SourceDetached; … sourceChanged(flags)`
               （qgraphicseffect_p.h:119-133）。顺序同换装分支：
               先标脏旧宿主（上面 XWidget_update）、再通知、最后断源；
               随后下方的 setSource(effect, self) 以 SourceAttached 关闭
               这一轮（Qt 一条 sourceChanged 同时带两个位）。 */
            XGraphicsEffect_sourceChanged_base(
                effect, XGraphicsEffectChange_SourceDetached);
            XGraphicsEffect_setSource(effect, NULL);
        }
        /* 对标 Qt setGraphicsEffect：挂接即建立 source() 关联，并经
           sourceChanged（基类默认转 update()，覆盖效果外扩包围盒）请求
           一次重绘，保证效果安装即呈现。 */
        self->m_graphicsEffect = effect;
        XGraphicsEffect_setSource(effect, self);
        /* 挂接语义 = 源附着（Qt 由 setGraphicsEffectSource 触发）。
           删除记（P2-22/23，台账 docs/Qt68对齐_整改台账_20261111.md:400-401）：
           此处旧写法 ContentsChanged|GeometryChanged 两个别名位或后与
           SourceAttached 同值——别名枚举项已随本批从
           XGraphicsEffectChangeFlag 删除（唯一消费者 apitest_labels 的
           别名断言同步收敛），本入口只剩规范名 SourceAttached。 */
        XGraphicsEffect_sourceChanged_base(effect,
                                      XGraphicsEffectChange_SourceAttached);
    }
    /* [遮挡裁剪 2026-10-31] 有特效一律判非不透明（Qt updateIsOpaque 首支）：
       安装/卸载效果都让缓存重算。 */
    xwidget_updateIsOpaque(self);
}

void XWidget_setGraphicsEffect_ref(XWidget* self, XGraphicsEffect* effect)
{
    if (!self) return;
    if (self->m_graphicsEffect == effect) return;
    /* 与 XWidget_setGraphicsEffect 同语义（Qt 侧 QWidget::setGraphicsEffect
     * 本身就是"指针接管"：旧效果删除、新效果所有权归控件），此处按
     *《set* 三态所有权契约》的 _ref 变体显式命名以标明所有权转移。
     * 旧名 XWidget_setGraphicsEffect 保留为兼容入口。 */
    XWidget_setGraphicsEffect(self, effect);
}

/**
 * @brief 效果挂接绘制入口（XWidget 效果段私有；对标 Qt
 *        QWidgetPrivate::drawWidget 的 graphics effect 分支）。
 * @details paintTree 常规派发前调用：控件带启用效果时，先把本控件+可见
 *          子树同步渲染到控件全幅的未施效离屏快照（对标 Qt source 绘制
 *          不含效果自身；期间临时摘除本控件效果以防 paintTree 递归重入
 *          效果分支），再交 XGraphicsEffect_drawWidget 完成"脏区∩控件
 *          区域"的效果处理与回贴。快照恒走 createSnapshotImage+
 *          renderSubtree 同步重绘路径，不读后备存储旧帧——旧帧可能已
 *          含上一轮效果输出，重复施效会逐帧加深。
 * @param      widget 目标控件；不可为 NULL。
 * @param      paintRegion 本控件局部坐标绘制区域；不可为 NULL。
 * @return true=效果路径已完成本子树绘制；false=回退常规绘制。
 */
static bool xwidget_drawWithGraphicsEffect(XWidget* widget,
                                           const XRegion* paintRegion)
{
    XGraphicsEffect* effect;
    XImage* snapshot;
    bool rendered;
    bool drawn;
    if (!widget || !paintRegion || !widget->m_graphicsEffect) return false;
    effect = widget->m_graphicsEffect;
    if (!XGraphicsEffect_isEnabled(effect)) return false;
    /* 效果源快照恒逻辑画布（dpr=1）：效果管线（boundingRectFor/垫边/
       回贴）全链在控件本地逻辑域运算，源快照必须同域；DPR 外层画布
       （grab 路径 2，2026-11-12 起 dpr 标签 >1.0）不影响本快照——
       回贴由 XGraphicsEffect_drawWidget 经目标图像标签的 painter 状态
       dpr 完成物理落图（几何正确，效果处理分辨率维持逻辑域，见
       「快照与离屏渲染公开入口」段头注释「效果源快照」条）。 */
    snapshot = xwidget_createSnapshotImage(XWidget_width(widget),
                                           XWidget_height(widget));
    if (!snapshot) return false;
    /* 临时摘除效果：source 快照绘制不得再次进入效果分支（防递归）。 */
    widget->m_graphicsEffect = NULL;
    /* 快照渲染脱离外层设备坐标表面裁剪（保存/清除/恢复）：DIRECT 模式
     * 的脏区裁剪是设备坐标，而快照是控件本地坐标图像——继承裁剪与
     * 快照坐标不相交时整帧被裁空，效果输出透明、控件呈背景平灰
     * （桌面+昆仑通态 DIRECT 实测：启用透明度/模糊/投影后样例内容
     * 丢失；FULL 模式裁剪恒整窗、相交恒成立故不触发）。 */
    {
        const XRect* savedClip = XPainter_surfaceClipRect();
        XImage* savedTarget = XPainter_surfaceClipTarget();
        XRect keep;
        if (savedClip) keep = *savedClip;
        XPainter_clearSurfaceClipRect();
        /* 效果源快照是本控件+可见子树的离屏输出。取源 flags 按 Qt
           QWidgetEffectSourcePrivate::pixmap 的口径（qwidget.cpp:5872-5873）：
           `pixmap.fill(Qt::transparent); m_widget->render(&pixmap, ...,
           QWidget::DrawChildren);` —— **不带 DrawWindowBackground**
           （pixmap 已先清透明；窗口背景由效果回贴落在外层目标上，源里不烘
           窗口底色；本框架的效果管线即该 pixmap 形态）。重定向根自身遮罩
           照常参与求交（IgnoreMask 未置位，qwidget.cpp:5404-5405），后代
           遮罩也被逐层施加（qwidget.cpp:5774/5791）。 */
        rendered = xwidget_renderSubtree(widget, snapshot, 0, 0,
                                         (XWidgetRenderFlags)
                                             XWidgetRenderFlag_DrawChildren,
                                         false);
        if (savedClip)
            XPainter_setSurfaceClipRect(&keep, savedTarget);
        else
            XPainter_clearSurfaceClipRect();
    }
    widget->m_graphicsEffect = effect;
    if (!rendered) {
        XClassDelete(snapshot);
        return false;
    }
    drawn = XGraphicsEffect_drawWidget(effect, widget, snapshot, paintRegion);
    XClassDelete(snapshot);
    return drawn;
}

/* ==================== 通知信号（对标 QWidget 信号） ==================== */

/** @brief 信号发射助手：未连接槽时释放参数列表，防止泄漏。 */
static void XWidget_emit(XWidget* self, size_t signal, XVarList* args)
{
    if (self && ((XObject*)self)->m_signalSlot)
        XObject_emitSignal((XObject*)self, signal, args, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    else if (args)
        XVarList_delete(args);
}

void* XWidget_windowTitleChanged_signal(XWidget* self, const XString* title)
{
    XString* value;
    if (!self) return (void*)(size_t)XWidget_windowTitleChanged_signal;
    value = (XString*)title;
    XWidget_emit(self, (size_t)XWidget_windowTitleChanged_signal,
                 XVarList_Create(XVar(XString*, value)));
    return (void*)(size_t)XWidget_windowTitleChanged_signal;
}

void* XWidget_windowIconChanged_signal(XWidget* self, XIcon* icon)
{
    if (!self) return (void*)(size_t)XWidget_windowIconChanged_signal;
    XWidget_emit(self, (size_t)XWidget_windowIconChanged_signal,
                 XVarList_Create(XVar(XIcon*, icon)));
    return (void*)(size_t)XWidget_windowIconChanged_signal;
}

void* XWidget_windowIconTextChanged_signal(XWidget* self, const XString* text)
{
    XString* value;
    if (!self) return (void*)(size_t)XWidget_windowIconTextChanged_signal;
    value = (XString*)text;
    XWidget_emit(self, (size_t)XWidget_windowIconTextChanged_signal,
                 XVarList_Create(XVar(XString*, value)));
    return (void*)(size_t)XWidget_windowIconTextChanged_signal;
}

void* XWidget_customContextMenuRequested_signal(XWidget* self, const XPoint* pos)
{
    XPoint value;
    if (!self) return (void*)(size_t)XWidget_customContextMenuRequested_signal;
    if (pos)
        value = *pos;
    else
        XPoint_init(&value, 0, 0);
    XWidget_emit(self, (size_t)XWidget_customContextMenuRequested_signal,
                 XVarList_Create(XVar(XPoint, value)));
    return (void*)(size_t)XWidget_customContextMenuRequested_signal;
}

/* ==================== 平台/测试接入钩子 ==================== */

void XWidget_applyWindowGeometry(XWidget* self, const XRect* geometry,
                                 const XSize* oldSize)
{
    XRect old;
    bool posChanged;
    bool sizeChanged;
    if (!self || !geometry || !self->m_isWindow) return;
    old = self->m_windowRect;
    self->m_windowRect = *geometry;
#if XPAINTER_VIEW_TRANSFORM_ON
    /* 统一坐标变换（比例刷新时机约束）：应用级视图变换激活时，设备
     * 视口尺寸必须在本几何同步链内、MOVE/RESIZE 派发之前刷新到位——
     * applyWindowGeometry 是平台几何的单一同步更新点，输入命中
     * （dispatchPointerEvent 的 mapViewportToWindow_static 逆映射）与
     * 渲染（painterViewTransform 正变换）读同一份比例状态，保证 resize
     * 当帧两链同值，不产生"旧比例命中、新比例渲染"的两源窗口；严禁
     * 推迟到 PAINT flush 才更新。未激活时函数内部即时短路（现网 1:1
     * 链零行为差异）。 */
    XPainter_refreshViewTransformViewportSize_static(geometry->width,
                                                     geometry->height);
#endif
    if (self->m_contentsRect.width != geometry->width ||
        self->m_contentsRect.height != geometry->height) {
        /* 对标 Qt 6.8（qwidget.cpp:7705-7708）：contentsRect() 每次现场
         * 计算（rect() 扣除四边边距），永不漂移。本实现此前在平台几何
         * 回填路径把 m_contentsRect 整体重置为 (0,0,w,h) → 丢弃已设的
         * 内容边距，窗口被 WM 改尺寸后 contentsRect() ≠ rect()-margins。
         * 改走 XWidget_updateContentsRect（保留边距扣减）。 */
        XWidget_updateContentsRect(self);
    }
    posChanged = (old.x != geometry->x) || (old.y != geometry->y);
    sizeChanged = (old.width != geometry->width) ||
                  (old.height != geometry->height);
    /* 平台同步同样对应 Qt 的 WA_Moved/WA_Resized 历史状态位；只置位，
     * 不因后续仅改变另一维而丢失已有状态。 */
    if (posChanged)
        XWidget_attrSet(&self->m_attributes, XWidgetAttribute_Moved, true);
    if (sizeChanged)
        XWidget_attrSet(&self->m_attributes, XWidgetAttribute_Resized, true);
    if (posChanged) {
        XEvent event;
        XEvent_init(&event, XEVENT_TYPE_MOVE);
        XWidget_sendEvent(self, &event);
    }
    if (sizeChanged) {
        XResizeEvent event;
        XSize size;
        XSize_init(&size, geometry->width, geometry->height);
#if XLAYOUT_ON
        /* [平台路径布局激活 2026-10-18] 布局激活先于 RESIZE 事件派发，
           镜像程序化路径 recomputeGeometry 的修复（XWidget.c:4704-4712，
           对标 QWidget::event(Resize) 先 layout->activate() 再进
           resizeEvent 虚槽）：本函数是平台 ConfigureNotify 路径
           （posix ConfigureNotify → handleGeometryChange → RESIZE →
           VXWidgetWindow_event:3265-3271 → 本函数）的唯一几何同步点，
           此前只写矩形+派发事件——外部 resize/最大化/复原后根布局不
           激活，子几何停在旧矩形，首个全窗 PAINT 画「旧子几何+新窗尺
           寸」，修正帧只能寄生于 HUD 悬浮层 setText→updateGeometry 的
           偶发激活链（HUD 空闲心跳 1s+统计窗 250ms ⇒ 空闲期最迟
           ~1.25s 才跟随；HUD 裁剪/冻结时更久，10-18 DDE 真机实测
           1~2s）。activate 幂等早退（XLayout.c:1140-1144）保证与
           recomputeGeometry/帧泵链双重激活无害。 */
        if (self->m_layout)
            XLayout_activate(self->m_layout);
#endif /* XLAYOUT_ON */
        XResizeEvent_init(&event, XEVENT_TYPE_RESIZE, &size, oldSize);
        XWidget_sendEvent(self, (XEvent*)&event);
        XClassDeinit(&event);
    }
#if XLAYOUT_ON
    /* [顶层跟随失效 2026-10-18] 仅 sizeChanged 时顶层自失效 旧∪新，镜
       像 recomputeGeometry 顶层分支（XWidget.c:4732-4742）：平台路径
       此前零失效，无自定义 resizeEvent 的应用顶层在根布局激活后，子
       控件各自 updateRect 之外的留白沟槽无失效者。move-only 保持不失
       效：对齐拖移免重绘直提优化（recomputeGeometry :4739 同口径）。
       可见性门控与镜像一致：隐藏顶层几何变化不产生脏区，显示路径有
       完整失效兜底。 */
    if (sizeChanged && self->m_visible) {
        XRect dirty = XRect_united(&old, &self->m_windowRect);
        XWidget_updateRect(self, &dirty);
    }
#endif /* XLAYOUT_ON */
}

void XWidget_applyWindowVisibility(XWidget* self, bool visible)
{
    bool oldVisible;
    if (!self || !self->m_isWindow) return;
    oldVisible = (self->m_visible != 0);
    self->m_explicitShow = visible ? 1 : 0;
    self->m_visible = visible ? 1 : 0;
    XWidget_attrSet(&self->m_attributes, XWidgetAttribute_WState_Hidden,
                    !visible);
    if ((self->m_visible != 0) == oldVisible) return;
    if (self->m_visible) {
        XWidget_sendShowHide(self, true);
    } else {
        if (g_focusWidget == self)
            XWidget_clearFocusBase(self, XFocusReason_Other);
        XWidget_sendShowHide(self, false);
    }
    XWidget_propagateVisibility(self, oldVisible);
}



void XWidget_setWindowTitle_2(XWidget* self, const char* utf8)
{
    XString* tmp = NULL;
    if (utf8) {
        tmp = XString_create_utf8(utf8);
        if (!tmp) return;
    }
    XWidget_setWindowTitle(self, tmp);
    if (tmp) XClassDelete(tmp);
}






































#endif /* XWIDGET_ON */

#endif /* XGUI_ON */
