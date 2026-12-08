/******************************************************************************
 * @file       XWindow.c
 * @brief      XWindow 顶层窗口类实现（对标 Qt 6.8 QWindow，实现全部公开 API）。
 * @details    本文件实现 XWindow 的全部属性、几何/尺寸约束、可见性与窗口
 *             状态、表面格式、屏幕归属、标题/图标/文件路径/模态/瞬态父窗口、
 *             键盘/鼠标抓取、全局坐标映射、19 个通知信号与 20 个事件分发
 *             入口。行为语义逐一与 Qt 6.8.3 qwindow.cpp / qsurface.cpp 对齐：
 *              - setVisible/updateVisibility 走 QWindowPrivate 同名流程：
 *                可见性变化先发 visibleChanged，再更新 visibility 并发射
 *                visibilityChanged；首次显示自动 create() 并发送 ShowEvent，
 *                隐藏发送 HideEvent（经 XCoreApplication_sendEvent 分发以便
 *                子类重载事件槽）；
 *              - setWindowStates 清除并忽略 WindowActive 位，生效状态按
 *                Minimized > FullScreen > Maximized > NoState 优先级取；
 *              - setGeometry/resize 在无平台窗口时直接更新几何并按逐字段
 *                变化发射 x/y/width/heightChanged；setFramePosition 等价
 *                setPosition；
 *              - setMinimumSize/setMaximumSize 使用 QWINDOWSIZE_MAX=16777215
 *                裁剪，并在当前几何越界时自动 resize 夹紧；
 *              - setTransientParent 只拒绝「非顶层」与「自身」；setParent
 *                只拒绝 Desktop 类型（视为 NULL），不自动隐藏、不清空瞬态
 *                父窗口；
 *              - setScreen 的 NULL 回退主屏幕、非顶层拒绝与 screenChanged
 *                发射；mapToGlobal/mapFromGlobal 为自身位置沿父链累加；
 *              - event 分发按 XEvent_type 路由到 19 个事件槽，未识别事件
 *                回退 XObject 默认 Event 实现。
 * @note       模块总开关 XWINDOW_ON 定义于 XGuiConfig.h；置 0 时本文件
 *             实现体整体裁剪。依赖子开关 XSURFACEFORMAT_ON / XSCREEN_ON /
 *             XCURSOR_ON，关闭时对应子能力按头文件回退语义退化为空实现。
 *             本模块不依赖任何平台 API，纯程序化属性窗口。
 * @author     XinYueC 团队
 ******************************************************************************/
#include "XWindow.h"
#include "XMemory.h"

#include "XAlgorithm.h"
#include "XWindow_Protected.h"
#include "XWindowRotation.h" /* 内容旋转换算（0/90/180/270 轴判定）。 */
#include "XWidget_Protected.h" /* XWidget_appFocusWidget（防 C4013 隐式声明，指针截断）。 */
#include "XObject_Protected.h"
#include "XAccessible.h"
#if XACCESSIBLE_ON
#include "XPlatformAccessibility.h"
#endif
#include "XVarList.h"
#include "XCoreApplication.h"
#if XGUIAPPLICATION_ON
#include "XGuiApplication.h"
#endif /* XGUIAPPLICATION_ON */
#if XGUIAPPLICATION_ON && XPLATFORMINTEGRATION_ON
#include "XPlatformIntegration.h"
#endif /* XGUIAPPLICATION_ON && XPLATFORMINTEGRATION_ON */
#if XPLATFORMNATIVEWINDOW_ON
#include "XPlatformNativeWindow.h"
#endif /* XPLATFORMNATIVEWINDOW_ON */
#if XPLATFORMWINDOW_ON
#include "XPlatformWindow.h"
#endif /* XPLATFORMWINDOW_ON */
#if XCURSOR_ON
#include "XCursor.h"
#endif /* XCURSOR_ON */
#if XGUI_ON && XPLATFORM_FBDEV_ON
#include "XPlatformDisplayDriver.h"
#include "XPlatformBackingStore.h" /* fbdev hide 余部铺桌面底色（关闭残影根修） */
#include "XWindowSystemInterface.h"
#include "XGeometry.h"
#endif /* XGUI_ON && XPLATFORM_FBDEV_ON */

#if XWINDOW_ON

/* ==================== 私有实现 ==================== */

/**
 * @brief XWindow 私有属性快照；仅本文件访问。
 * @details 资源字段（字符串/图标/光标/遮罩）由本对象拥有，各项 setter 均
 *          深拷贝持有；父窗口/瞬态父窗口/屏幕/平台句柄为借用指针不拥有；
 *          m_parentWindow 与 XObject 的 m_parent 保持同步，供
 *          XWindow_parent(XWindowAncestor_IncludeTransients) 语义查询。
 */
struct XWindowPrivate
{
    XString* m_title;                   /**< 窗口标题；对象拥有。 */
    XString* m_iconText;                /**< 窗口图标文本（EWMH
                                             _NET_WM_ICON_NAME 的 XWindow 侧
                                             镜像，对标 QXcbWindow::
                                             setWindowIconText 的平台属性；
                                             对象拥有；NULL=未设置）。 */
    XString* m_filePath;                /**< 文件路径；对象拥有。 */
    XIcon* m_icon;                      /**< 窗口图标；对象拥有，可为 NULL。 */
#if XCURSOR_ON
    XCursor* m_cursor;                  /**< 窗口光标；对象拥有，可为 NULL。 */
#endif
    XWindowPlatform* m_platform;        /**< 平台窗口句柄；借用不拥有。 */
    XWindow* m_parentWindow;            /**< 普通父窗口（借用，与 XObject 父同步）。 */
    XWindow* m_transientParent;         /**< 瞬态父窗口（借用）。 */
#if XSCREEN_ON
    XScreen* m_screen;                  /**< 显式关联屏幕（借用）；NULL 表示未设置。 */
#endif
    void* m_vulkanInstance;             /**< Vulkan 实例句柄（借用；对标
                                             QWindow::vulkanInstance）。 */
#if XACCESSIBLE_ON
    XAccessible* m_accessibleRoot;      /**< 窗口可访问根节点（拥有）。 */
#endif
    XWindowId m_winId;                  /**< 窗口 id；未创建为 0。 */

    XRegion m_mask;                     /**< 形状遮罩；对象拥有（值类型容器）。 */

    XRect m_geometry;                   /**< 窗口几何（设备无关像素）。 */
    XWindowFlags m_flags;               /**< 窗口标志位；默认 Window。 */

    XMargins m_frameMargins;            /**< 客户端窗口装饰保留边距（标题
                                             栏计入顶部）；仅窗口装饰模
                                             块经 XWindow_setFrameMargins
                                             落盘，桌面 WM 管理路径恒零。 */
    XRect m_normalGeometry;             /**< 最大化/全屏前的正常几何（软
                                             件窗口状态路径保存/恢复）。 */

    XSurfaceFormat m_format;/**< 请求的表面格式快照。 */

    XWindowStates m_windowStates;       /**< 窗口状态位组合。 */

    float m_devicePixelRatio;           /**< 设备像素比；默认 1.0。 */

    float m_opacity;                    /**< 不透明度；默认 1.0。 */

    XSize m_minimumSize;                /**< 最小尺寸；默认 (0,0)。 */
    XSize m_maximumSize;                /**< 最大尺寸；默认 (16777215,16777215）。 */
    XSize m_baseSize;                   /**< 基准尺寸；默认 (0,0)。 */
    XSize m_sizeIncrement;              /**< 尺寸步进；默认 (0,0）。 */

    int m_alertMsec;                    /**< 最近一次 alert() 的毫秒数。 */
    uint8_t m_surfaceType;              /**< 表面类型；存 XWindowSurfaceType（0..6），默认 Raster。 */
    uint8_t m_visibility;               /**< 可见性枚举；存 XWindowVisibility（0..5），默认 Hidden。 */
    uint8_t m_modality;                 /**< 模态；存 XWindowModality（0..2），默认 NonModal。 */
    uint8_t m_contentOrientation;       /**< 内容方向；存 XScreenOrientation（0..8），默认 Primary。 */
    int16_t m_contentRotation;          /**< 内容旋转请求角（0/90/180/270，默认 0=不转）。
                                             「有效」角度由
                                             XWindow_contentRotationDegrees
                                             内纯算（平台能力闸），本字段
                                             只存请求值、无回写。
                                             【类型更正 2026-10-18】必须是
                                             >=9 位有符号：270 装不进
                                             uint8_t（截断成 14，270° 静默
                                             变无效角且不报错）。评审稿
                                             写的 uint8_t 是错的，按可存
                                             四个合法值改为 int16_t。 */
    uint8_t m_hasMask : 1;              /**< 是否存在已设置的遮罩。 */
    uint8_t m_visible : 1;              /**< 是否可见（对标 isVisible）。 */
    uint8_t m_exposed : 1;              /**< 是否已暴露（对标 isExposed）。 */
    uint8_t m_created : 1;              /**< 平台窗口资源是否已创建（占位）。 */
    uint8_t m_platformWindowLinked : 1; /**< 已确认 m_platform 为 XPlatformWindow。 */
    uint8_t m_nativeWindowAttached : 1; /**< 是否已挂接真实原生窗口（平台后端注入）。 */
    uint8_t m_positionAutomatic : 1;    /**< 位置是否由平台自动摆放。 */
    uint8_t m_active : 1;               /**< 是否激活。 */
    uint8_t m_closing : 1;              /**< close() 重入保护。 */
    uint8_t m_inDestruct : 1;           /**< deinit 进行中（析构期复活闸）；
                                             VXWindow_deinit 入口置位，
                                             createHandle/winId/addWindow
                                             据此拒绝服务，杜绝垂死窗口
                                             在摘除登记后被复活再登记。 */
    uint8_t m_csdFrameSuppressed : 1;   /**< CSD 激活时抑制原生 WM 装饰，
                                             仅供平台层读取（经
                                             XWindow_isCsdFrameSuppressed）；
                                             由框架标题栏激活路径经
                                             XWindow_setCsdFrameSuppressed
                                             置位，平台组装装饰提示时按
                                             无边框语义抑制 WM 装饰。 */
    uint8_t m_normalGeometryValid : 1;  /**< m_normalGeometry 是否有效。 */
    uint8_t m_updateRequested : 1;      /**< requestUpdate() 待更新标志。 */
};

/** @brief 最大尺寸上限（对标 Qt QWINDOWSIZE_MAX；qwindow.cpp 同值）。 */
#define XWINDOW_MAX_SIZE 16777215

/** @brief 窗口 id 分配器；自 1 递增，0 恒表示未创建。 */
static XWindowId g_nextWinId = 0;

/** @brief 浮点近似相等判断（不透明度等变化检测）。 */
static bool XWindow_floatNear(float a, float b)
{
    float delta = a - b;
    float bound = 1e-4f;
    return delta < 0.0f ? -delta <= bound : delta <= bound;
}

/** @brief 深拷贝字符串。 @param value 源字符串；可为 NULL。 @return 深拷贝或 NULL。 */
static XString* XWindow_copyString(const XString* value)
{
    return value ? XString_create_copy(value) : NULL;
}

/** @brief 深拷贝替换字符串字段。 @param dst 目标字段。 @param value 源字符串；可为 NULL 清空。 */
static bool XWindow_setString(XString** dst, const XString* value)
{
    XString* copy;
    if (!dst) return false;
    if (!value) {
        if (*dst) XClassDelete((XClass*)*dst);
        *dst = NULL;
        return true;
    }
    copy = XWindow_copyString(value);
    /* 深拷贝失败时保留旧值，避免一次内存分配失败破坏现有状态。 */
    if (!copy) return false;
    if (*dst) XClassDelete((XClass*)*dst);
    *dst = copy;
    return true;
}

#if XCURSOR_ON
/** @brief 深拷贝光标（XCURSOR_ON 开启时）。 @param value 源光标；可为 NULL。 @return 深拷贝或 NULL。 */
static XCursor* XWindow_copyCursor(const XCursor* value)
{
    XCursor* copy;
    if (!value) return NULL;
    copy = XCursor_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    if (!copy) return NULL;
    XClassCopy(copy, value);
    return copy;
}

/** @brief 深拷贝替换光标字段。 @param dst 目标字段。 @param value 源光标；可为 NULL 清空。 */
static void XWindow_setCursorInternal(XCursor** dst, const XCursor* value)
{
    XCursor* copy;
    if (!dst) return;
    if (!value) {
        if (*dst) XClassDelete((XClass*)*dst);
        *dst = NULL;
        return;
    }
    copy = XWindow_copyCursor(value);
    /* 新光标创建失败时保留旧光标，调用方仍可继续使用窗口。 */
    if (!copy) return;
    if (*dst) XClassDelete((XClass*)*dst);
    *dst = copy;
}

/** @brief 释放光标字段。 @param data 目标私有块；可为 NULL。 */
static void XWindow_clearCursor(XWindowPrivate* data)
{
    if (data && data->m_cursor) {
        XClassDelete((XClass*)data->m_cursor);
        data->m_cursor = NULL;
    }
}
#endif /* XCURSOR_ON */

/** @brief 深拷贝图标。 @param value 源图标；可为 NULL。 @return 深拷贝或 NULL。 */
static XIcon* XWindow_copyIcon(const XIcon* value)
{
    XIcon* copy;
    if (!value) return NULL;
    copy = XIcon_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    if (!copy) return NULL;
    XClassCopy(copy, value);
    return copy;
}

/** @brief 深拷贝替换图标字段。 @param dst 目标字段。 @param value 源图标；可为 NULL 清空。 */
static void XWindow_setIconInternal(XIcon** dst, const XIcon* value)
{
    XIcon* copy;
    if (!dst) return;
    if (!value) {
        if (*dst) XClassDelete(*dst);
        *dst = NULL;
        return;
    }
    copy = XWindow_copyIcon(value);
    /* 新图标创建失败时保留旧图标，避免失败路径产生可见状态回退。 */
    if (!copy) return;
    /* 内部图标由 create_ex 堆分配，需 delete（deinit+释放结构体）。 */
    if (*dst) XClassDelete(*dst);
    *dst = copy;
}

/**
 * @brief 把区域复制到已初始化的区域，并报告复制是否完整。
 * @details XRegion_copy 没有返回值；通过元素数量检查扩容失败。
 *          XRegion_copy 会复用 out 的已有容量，并在扩容失败时保留
 *          out 的旧内容。调用方负责对临时 out 调用 XRegion_deinit。
 */
static bool XWindow_copyRegion(const XRegion* source, XRegion* out)
{
    if (!out) return false;
    if (!source) {
        XRegion_clear(out);
        return true;
    }
    if (source->count < 0) return false;
    if (source->count == 0) {
        XRegion_clear(out);
        return true;
    }
    if (!source->rects) return false;
    XRegion_copy(source, out);
    return out->count == source->count;
}

/**
 * @brief 解除窗口在 XObject 中的父关系，并同步清空私有父窗口指针。
 * @details XWindow 同时保存 XObject.m_parent 和 m_parentWindow；复制/移动
 *          清理状态前必须先让 XObject 从旧父对象的 children 列表移除，
 *          否则旧父对象会继续持有已被替换的窗口指针。
 * @return 成功解除（或原本没有父关系）返回 true；线程/对象状态拒绝时
 *         返回 false，调用方应保留原对象状态。
 */
static bool XWindow_detachObjectParent(XWindow* self)
{
    XObject* object;
    if (!self || !self->m_data) return false;
    object = (XObject*)self;
    if (object->m_parent) {
        XObject_setParent(object, NULL);
        if (object->m_parent) return false;
    }
    self->m_data->m_parentWindow = NULL;
    return true;
}

/**
 * @brief 释放 XWindow 私有块中的拥有资源，但不释放私有块本身。
 * @param self      所属窗口；平台后端销毁原生资源时需要此指针。
 * @param keepAccessibleRoot true 时保留现有无障碍根节点。
 * @details
 * 复制和移动都需要先清理目标窗口已有资源。这里不调用
 * VXWindow_deinit，避免连带析构 XObject 基类；m_platform 只是借用指针，
 * 但在窗口私有块被丢弃前必须解除平台对象对窗口的反向借用。
 */
static void XWindow_releasePrivateData(XWindow* self, bool keepAccessibleRoot)
{
    XWindowPrivate* data;
#if XPLATFORMWINDOW_ON
    XWindowPlatform* platform;
#endif /* XPLATFORMWINDOW_ON */
    if (!self || !(data = self->m_data)) return;

#if XPLATFORMWINDOW_ON
    platform = data->m_platform;
#endif /* XPLATFORMWINDOW_ON */
#if XPLATFORMNATIVEWINDOW_ON
    /* 仅销毁仍处于 created 状态的原生登记；XWindow_destroy 已经完成
       后端销毁时不再重复调用，但仍会在下面解除平台对象反向借用。 */
    if (data->m_nativeWindowAttached && data->m_created)
        XPlatformNativeWindow_destroy(self);
#endif /* XPLATFORMNATIVEWINDOW_ON */
#if XPLATFORMWINDOW_ON
    /* XPlatformIntegration 拥有 XPlatformWindow，XWindow 只负责解除反向借用。
       只有后端明确标记真实挂接后才可把 m_platform 当作
       XPlatformWindow 访问；未标记的值可能只是测试用伪句柄。 */
    if (platform && data->m_platformWindowLinked)
        XPlatformWindow_setWindow((XPlatformWindow*)platform, NULL);
#endif /* XPLATFORMWINDOW_ON */
    data->m_platform = NULL;
    data->m_platformWindowLinked = false;
    data->m_nativeWindowAttached = false;
    data->m_created = false;
    data->m_winId = 0;

#if XACCESSIBLE_ON
    if (!keepAccessibleRoot && data->m_accessibleRoot) {
        XClassDelete(data->m_accessibleRoot);
        data->m_accessibleRoot = NULL;
    }
#endif /* XACCESSIBLE_ON */
    if (data->m_title) {
        XClassDelete((XClass*)data->m_title);
        data->m_title = NULL;
    }
    if (data->m_iconText) {
        XClassDelete((XClass*)data->m_iconText);
        data->m_iconText = NULL;
    }
    if (data->m_filePath) {
        XClassDelete((XClass*)data->m_filePath);
        data->m_filePath = NULL;
    }
    if (data->m_icon) {
        XClassDelete(data->m_icon);
        data->m_icon = NULL;
    }
#if XCURSOR_ON
    XWindow_clearCursor(data);
#endif /* XCURSOR_ON */
    XRegion_deinit(&data->m_mask);
#if !XACCESSIBLE_ON
    (void)keepAccessibleRoot;
#endif /* !XACCESSIBLE_ON */
}

/** @brief 格式化（合并）请求格式与默认格式：未显式设置字段回退默认。
 * @details 无平台后端时生效格式 = 请求格式中显式设置字段 + XSurfaceFormat_
 *          defaultFormat() 的其他字段（与 QWindow::format 缺省实现一致）。
 * @param requested 请求格式。 @return 合并后的生效格式。 */
static XSurfaceFormat XWindow_mergeFormat(const XSurfaceFormat* requested)
{
    XSurfaceFormat result;
#if XSURFACEFORMAT_ON
    XSurfaceFormat def;
    def = XSurfaceFormat_defaultFormat();
    if (!requested) return def;
    result = *requested;
    if (result.m_options == 0) result.m_options = def.m_options;
    if (result.m_redBufferSize < 0) result.m_redBufferSize = def.m_redBufferSize;
    if (result.m_greenBufferSize < 0) result.m_greenBufferSize = def.m_greenBufferSize;
    if (result.m_blueBufferSize < 0) result.m_blueBufferSize = def.m_blueBufferSize;
    if (result.m_alphaBufferSize < 0) result.m_alphaBufferSize = def.m_alphaBufferSize;
    if (result.m_depthBufferSize < 0) result.m_depthBufferSize = def.m_depthBufferSize;
    if (result.m_stencilBufferSize < 0) result.m_stencilBufferSize = def.m_stencilBufferSize;
    if (result.m_samples < 0) result.m_samples = def.m_samples;
    if (result.m_swapBehavior == 0) result.m_swapBehavior = def.m_swapBehavior;
    if (result.m_renderableType == 0) result.m_renderableType = def.m_renderableType;
    if (result.m_profile == 0) result.m_profile = def.m_profile;
    if (result.m_majorVersion == 0 && result.m_minorVersion == 0) {
        result.m_majorVersion = def.m_majorVersion;
        result.m_minorVersion = def.m_minorVersion;
    }
    if (result.m_swapInterval == 0) result.m_swapInterval = def.m_swapInterval;
#else
    (void)requested;
    XMemset(&result, 0, sizeof(result));
    result.m_redBufferSize = -1;
    result.m_greenBufferSize = -1;
    result.m_blueBufferSize = -1;
    result.m_alphaBufferSize = -1;
    result.m_depthBufferSize = -1;
    result.m_stencilBufferSize = -1;
    result.m_samples = -1;
    result.m_majorVersion = 2;
    result.m_swapInterval = 1;
#endif
    return result;
}

/** @brief 计算生效窗口状态（对标 QWindow::effectiveState 优先级）。 */
static XWindowState XWindow_effectiveState(const XWindowPrivate* data)
{
    if (!data) return XWindowState_NoState;
    if (data->m_windowStates & XWindowState_Minimized)
        return XWindowState_Minimized;
    if (data->m_windowStates & XWindowState_FullScreen)
        return XWindowState_FullScreen;
    if (data->m_windowStates & XWindowState_Maximized)
        return XWindowState_Maximized;
    return XWindowState_NoState;
}

/** @brief 沿普通父链累加全局偏移（对标 QWindowPrivate::globalPosition）。 */
static XPoint XWindow_globalOffset(const XWindow* self)
{
    XPoint offset = {0, 0};
    const XWindow* walk;
    if (!self) return offset;
    for (walk = self; walk; walk = walk->m_data
                               ? walk->m_data->m_parentWindow : NULL) {
        offset.x += walk->m_data ? walk->m_data->m_geometry.x : 0;
        offset.y += walk->m_data ? walk->m_data->m_geometry.y : 0;
    }
    return offset;
}

/** @brief 判断当前可见性枚举是否需要刷新并发射 visibilityChanged。 */
static void XWindow_updateVisibility(XWindow* self)
{
    XWindowPrivate* data;
    XWindowVisibility visibility;
    if (!self || !(data = self->m_data)) return;
    if (!data->m_visible) {
        visibility = XWindowVisibility_Hidden;
    } else if (data->m_windowStates & XWindowState_Minimized) {
        visibility = XWindowVisibility_Minimized;
    } else if (data->m_windowStates & XWindowState_FullScreen) {
        visibility = XWindowVisibility_FullScreen;
    } else if (data->m_windowStates & XWindowState_Maximized) {
        visibility = XWindowVisibility_Maximized;
    } else {
        visibility = XWindowVisibility_Windowed;
    }
    if (visibility != data->m_visibility) {
        data->m_visibility = (uint8_t)visibility;
        XWindow_visibilityChanged_signal(self, visibility);
    }
}

/** @brief 发射信号并管理参数列表生命周期（与 XScreen_emit 相同模式）。 */
static void XWindow_emit(XWindow* self, size_t signal, XVarList* args)
{
    if (self && ((XObject*)self)->m_signalSlot)
        XObject_emitSignal((XObject*)self, signal, args, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    else if (args) XVarList_delete(args);
}

/** @brief 发送基础事件到窗口事件入口并释放事件对象。 */
static void XWindow_sendEvent(XWindow* self, XEventType type)
{
    XEvent* event;
    if (!self) return;
    event = XEvent_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, type);
    if (!event) return;
    XCoreApplication_sendEvent((XObject*)self, (XEvent*)event);
    XClassDelete((XEvent*)event);
}

/* ==================== 事件默认槽与前向声明 ==================== */

static bool VXWindow_event(XWindow* self, XEvent* event);
static void VXWindow_deinit(XWindow* self);
static void VXWindow_copy(XWindow* self, const XWindow* other);
static void VXWindow_move(XWindow* self, XWindow* other);

/** @brief 默认空事件槽。 */
static void XWindow_defaultEventSlot(XWindow* self, XEvent* event)
{
    (void)self;
    (void)event;
}

/** @brief 默认关闭事件槽：接受关闭（对标 QWindow::closeEvent 默认行为）。 */
static void XWindow_defaultCloseEventSlot(XWindow* self, XEvent* event)
{
    (void)self;
    XEvent_accept(event);
}

/** @brief 默认原生事件槽：未处理。 */
static bool XWindow_defaultNativeEventSlot(XWindow* self, XEvent* event)
{
    (void)self;
    (void)event;
    return false;
}

/* ==================== 类初始化与生命周期 ==================== */

XVtable* XWindow_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XWindow)
    XVTABLE_INHERIT_XCLASS(XObject);
    void* events[] = {
        XWindow_defaultEventSlot,      /* ExposeEvent */
        XWindow_defaultEventSlot,      /* ResizeEvent */
        XWindow_defaultEventSlot,      /* PaintEvent */
        XWindow_defaultEventSlot,      /* MoveEvent */
        XWindow_defaultEventSlot,      /* FocusInEvent */
        XWindow_defaultEventSlot,      /* FocusOutEvent */
        XWindow_defaultEventSlot,      /* ShowEvent */
        XWindow_defaultEventSlot,      /* HideEvent */
        XWindow_defaultCloseEventSlot, /* CloseEvent */
        XWindow_defaultEventSlot,      /* KeyPressEvent */
        XWindow_defaultEventSlot,      /* KeyReleaseEvent */
        XWindow_defaultEventSlot,      /* MousePressEvent */
        XWindow_defaultEventSlot,      /* MouseReleaseEvent */
        XWindow_defaultEventSlot,      /* MouseDoubleClickEvent */
        XWindow_defaultEventSlot,      /* MouseMoveEvent */
        XWindow_defaultEventSlot,      /* WheelEvent */
        XWindow_defaultEventSlot,      /* TouchEvent */
        XWindow_defaultEventSlot,      /* TabletEvent */
        XWindow_defaultEventSlot,      /* InputMethodEvent */
        XWindow_defaultEventSlot,      /* DragEnterEvent */
        XWindow_defaultEventSlot,      /* DragMoveEvent */
        XWindow_defaultEventSlot,      /* DragLeaveEvent */
        XWindow_defaultEventSlot,      /* DropEvent */
        XWindow_defaultNativeEventSlot, /* NativeEvent */
        XWindow_defaultEventSlot,       /* EnterEvent */
        XWindow_defaultEventSlot        /* LeaveEvent */
    };
    XVTABLE_ADD_FUNC_LIST_DEFAULT(events);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXWindow_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Copy, VXWindow_copy);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Move, VXWindow_move);
    XVTABLE_OVERLOAD_DEFAULT(EXObject_Event, VXWindow_event);
    return XVTABLE_DEFAULT;
}

void XWindow_init(XWindow* self)
{
    if (!self) return;
    XMemset(self, 0, sizeof(XWindow));
    XObject_init((XObject*)self);
    XClassSetVtable(self, XWindow);
    ((XObject*)self)->m_is_window = 1;
    self->m_data = (XWindowPrivate*)XMalloc_System(sizeof(XWindowPrivate));
    if (!self->m_data) return;
    XMemset(self->m_data, 0, sizeof(XWindowPrivate));
    XRegion_init(&self->m_data->m_mask);
#if XSURFACEFORMAT_ON
    /* Qt qwindow.cpp:216-237 initializes requestedFormat from the
       process-wide QSurfaceFormat::defaultFormat(), rather than from a new
       value object.  Keep windows created after setDefaultFormat() aligned
       with that process-level policy while preserving the crop fallback. */
    self->m_data->m_format = XSurfaceFormat_defaultFormat();
#else
    self->m_data->m_format = XWindow_mergeFormat(NULL);
#endif
    self->m_data->m_surfaceType = XWindowSurface_Raster;
    self->m_data->m_flags = XWindowType_Window;
    self->m_data->m_visibility = XWindowVisibility_Hidden;
    self->m_data->m_devicePixelRatio = 1.0f;
    self->m_data->m_contentOrientation = XScreenOrientation_Primary;
    self->m_data->m_contentRotation = 0;
    self->m_data->m_opacity = 1.0f;
    self->m_data->m_minimumSize.width = 0;
    self->m_data->m_minimumSize.height = 0;
    self->m_data->m_maximumSize.width = XWINDOW_MAX_SIZE;
    self->m_data->m_maximumSize.height = XWINDOW_MAX_SIZE;
    self->m_data->m_baseSize.width = 0;
    self->m_data->m_baseSize.height = 0;
    self->m_data->m_sizeIncrement.width = 0;
    self->m_data->m_sizeIncrement.height = 0;
    self->m_data->m_positionAutomatic = true;
    self->m_data->m_modality = XWindowModality_NonModal;
#if XACCESSIBLE_ON
    self->m_data->m_accessibleRoot = XAccessible_createForWindow(self);
#endif
#if XGUIAPPLICATION_ON
    XGuiApplication_addWindow(self);
#endif
}

void XWindow_init_parent(XWindow* self, XWindow* parent)
{
    XWindow_init(self);
    if (!self || !self->m_data) return;
    XWindow_setParent(self, parent);
}

XWindow* XWindow_create_ex(XMemoryType memory)
{
    XWindow* self = (XWindow*)XMemory_malloc(sizeof(XWindow), memory);
    if (!self) return NULL;
    XWindow_init(self);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    /* XWindow_init 可能因私有块分配失败而留下已初始化的基类对象；
       堆创建接口不能把这个不可用对象返回给调用方。虚析构会先收尾
       XObject 的线程/信号资源，再按请求的内存方法释放窗口本体。 */
    if (!self->m_data) {
        XClassDelete((XClass*)self);
        return NULL;
    }
    return self;
}

XWindow* XWindow_create_copy(const XWindow* other)
{
    XWindow* self;
    if (!other) return NULL;
    self = XWindow_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    if (!self) return NULL;
    XClassCopy(self, other);
    return self;
}

XWindow* XWindow_create_move(XWindow* other)
{
    XWindow* self;
    if (!other) return NULL;
    self = XWindow_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    if (!self) return NULL;
    XClassMove(self, other);
    return self;
}

static void VXWindow_deinit(XWindow* self)
{
    XWindowPrivate* data;
    if (!self || !(data = self->m_data)) {
        if (self) XClass_Deinit_Parent(XObject, (XObject*)self);
        return;
    }
    /* 析构期复活闸（根因修复）：removeWindow 命中 lastWindowClosed 退出
       策略时，其模态兜底/可见性同步可重入本对象（XDialog_done→close→
       setVisible(false)→StateChanged 通知→无障碍驱动 winId()→惰性
       createHandle→addWindow），在摘除登记之后、释放之前把垂死窗口
       复活再登记，注册表随即留下悬垂借用指针（下一个顶层注销扫槽即
       AV）。入口先置位，令 winId()/createHandle()/addWindow() 三点
       统一拒绝服务——任一点断链即阻断复活链，三点同设纵深防御。 */
    data->m_inDestruct = true;
#if XGUIAPPLICATION_ON
    /* XGuiApplication keeps borrowed window pointers.  Remove this window
       before releasing its private data so destruction cannot leave a stale
       entry in allWindows()/topLevelWindows(). */
    XGuiApplication_removeWindow(self);
#endif /* XGUIAPPLICATION_ON */
 #if XACCESSIBLE_ON
    /* 通知销毁前必须保留标题与平台句柄：Windows UIA 驱动会调用 winId()
       查询 HWND；若窗口已在 WM_CLOSE 中先执行 XWindow_destroy（m_created
       已为 false），此处不再重复通知，否则 winId() 会重建已销毁的原生窗口
       并读取已释放的标题（访问冲突）。 */
    if (data->m_created)
        XPlatformAccessibility_notifyWindow(XAccessibleEvent_ObjectDestroyed, self);
 #endif
    XWindow_releasePrivateData(self, false);
    XFree_System(data);
    self->m_data = NULL;
    XClass_Deinit_Parent(XObject, (XObject*)self);
}

static void VXWindow_copy(XWindow* self, const XWindow* other)
{
    XWindowPrivate* target;
    XWindowPrivate* source;
    XRegion copiedMask;
    XString* copiedTitle = NULL;
    XString* copiedIconText = NULL;
    XString* copiedFilePath = NULL;
    XIcon* copiedIcon = NULL;
#if XCURSOR_ON
    XCursor* copiedCursor = NULL;
#endif
#if XACCESSIBLE_ON
    XAccessible* oldAccessibleRoot;
#endif /* XACCESSIBLE_ON */
    if (!self || !other || self == other || !(source = other->m_data)) return;
    if (XClassIsVtableNull(self)) XWindow_init(self);
    if (!(target = self->m_data)) return;

    /*
     * 先在临时拥有者中准备完整副本。XString/XIcon/XCursor 或区域扩容
     * 失败时，目标窗口仍保留原有资源和平台绑定，避免半完成复制。
     */
    XRegion_init(&copiedMask);
    copiedTitle = XWindow_copyString(source->m_title);
    if (source->m_title && !copiedTitle) goto copy_failed;
    copiedIconText = XWindow_copyString(source->m_iconText);
    if (source->m_iconText && !copiedIconText) goto copy_failed;
    copiedFilePath = XWindow_copyString(source->m_filePath);
    if (source->m_filePath && !copiedFilePath) goto copy_failed;
    copiedIcon = XWindow_copyIcon(source->m_icon);
    if (source->m_icon && !copiedIcon) goto copy_failed;
#if XCURSOR_ON
    copiedCursor = XWindow_copyCursor(source->m_cursor);
    if (source->m_cursor && !copiedCursor) goto copy_failed;
#endif
    if (!XWindow_copyRegion(&source->m_mask, &copiedMask))
        goto copy_failed;

    /* 拷贝不继承目标旧父关系；提交前先从 XObject children 列表摘除目标。 */
    if (!XWindow_detachObjectParent(self)) goto copy_failed;
#if XACCESSIBLE_ON
    /* 根节点属于目标对象；资源提交后只需修正它指向的窗口。 */
    oldAccessibleRoot = target->m_accessibleRoot;
#endif /* XACCESSIBLE_ON */
    XWindow_releasePrivateData(self, true);
    XMemset(target, 0, sizeof(XWindowPrivate));
    target->m_mask = copiedMask;
    target->m_title = copiedTitle;
    copiedTitle = NULL;
    target->m_iconText = copiedIconText;
    copiedIconText = NULL;
    target->m_filePath = copiedFilePath;
    copiedFilePath = NULL;
    target->m_icon = copiedIcon;
    copiedIcon = NULL;
#if XCURSOR_ON
    target->m_cursor = copiedCursor;
    copiedCursor = NULL;
#endif
 #if XACCESSIBLE_ON
    target->m_accessibleRoot = oldAccessibleRoot;
    #endif
    target->m_hasMask = source->m_hasMask;
    target->m_geometry = source->m_geometry;
    target->m_surfaceType = source->m_surfaceType;
    target->m_flags = source->m_flags;
    target->m_visible = source->m_visible;
    target->m_visibility = source->m_visibility;
    target->m_exposed = source->m_exposed;
    /* A copied window owns no native resources and must receive a fresh id
       only when it is subsequently created. */
    target->m_created = false;
    target->m_winId = 0;
    target->m_platform = NULL;
    target->m_platformWindowLinked = false;
    target->m_nativeWindowAttached = false;
    target->m_modality = source->m_modality;
    target->m_windowStates = source->m_windowStates;
    target->m_positionAutomatic = source->m_positionAutomatic;
    target->m_active = source->m_active;
    target->m_closing = false;
    target->m_format = source->m_format;
    target->m_devicePixelRatio = source->m_devicePixelRatio;
    target->m_contentOrientation = source->m_contentOrientation;
    target->m_contentRotation = source->m_contentRotation;
    target->m_opacity = source->m_opacity;
    target->m_minimumSize = source->m_minimumSize;
    target->m_maximumSize = source->m_maximumSize;
    target->m_baseSize = source->m_baseSize;
    target->m_sizeIncrement = source->m_sizeIncrement;
    target->m_alertMsec = source->m_alertMsec;
    target->m_updateRequested = source->m_updateRequested;
    target->m_vulkanInstance = source->m_vulkanInstance;
 #if XACCESSIBLE_ON
    if (target->m_accessibleRoot)
        target->m_accessibleRoot->m_window = self;
    else
        target->m_accessibleRoot = XAccessible_createForWindow(self);
 #endif
    /* 借用指针：父窗口/瞬态父窗口/屏幕均不深拷贝（Qt 拷贝构造不清父）。 */
    target->m_parentWindow = NULL;
    target->m_transientParent = NULL;
#if XSCREEN_ON
    target->m_screen = source->m_screen;
#endif
    ((XObject*)self)->m_is_window = 1;
    return;

copy_failed:
    if (copiedTitle) XClassDelete((XClass*)copiedTitle);
    if (copiedIconText) XClassDelete((XClass*)copiedIconText);
    if (copiedFilePath) XClassDelete((XClass*)copiedFilePath);
    if (copiedIcon) XClassDelete(copiedIcon);
#if XCURSOR_ON
    if (copiedCursor) XClassDelete((XClass*)copiedCursor);
#endif
    XRegion_deinit(&copiedMask);
}

static void VXWindow_move(XWindow* self, XWindow* other)
{
    XWindowPrivate* sourceData;
    XWindow* targetParent;
    if (!self || !other || self == other || !other->m_data) return;
    if (XClassIsVtableNull(self)) XWindow_init(self);
    if (!self->m_data) return;
    sourceData = other->m_data;
    /* 原生后端的登记项以 XWindow* 为键，当前公共契约没有把登记项
       改绑到另一个 XWindow 的接口。直接转移 m_data 会让事件继续投递
       到 other，且 self 析构时无法注销该登记项；保持两对象原状比制造
       悬挂平台资源安全。未创建的挂接只包含可重绑的 XPlatformWindow。 */
    if (sourceData->m_nativeWindowAttached && sourceData->m_created)
        return;
    /* XObject 的父链属于目标对象本身；移动私有快照后，目标继续保留
       原父对象。先摘除源对象，避免源父对象继续保存已被消费的指针。 */
    targetParent = (XWindow*)((XObject*)self)->m_parent;
    if (!XWindow_detachObjectParent(other)) return;
#if XGUIAPPLICATION_ON
    /* 目标仍是有效 XObject，只移除其窗口注册并释放私有资源。 */
    XGuiApplication_removeWindow(self);
#endif /* XGUIAPPLICATION_ON */
    XWindow_releasePrivateData(self, false);
    XFree_System(self->m_data);
    self->m_data = NULL;
#if XGUIAPPLICATION_ON
    /* Move transfers the private state, so the application registry must
       transfer its borrowed pointer as well.  Otherwise the moved-from
       object (whose m_data becomes NULL) remains in allWindows(). */
    if (!XGuiApplication_replaceWindow(other, self))
        XGuiApplication_addWindow(self);
#endif /* XGUIAPPLICATION_ON */
    self->m_data = sourceData;
    other->m_data = NULL;
    /* 私有父窗口指针必须与未被移动的 XObject.m_parent 一致。 */
    self->m_data->m_parentWindow = targetParent;
#if XPLATFORMWINDOW_ON
    if (self->m_data->m_platformWindowLinked &&
        self->m_data->m_platform)
        XPlatformWindow_setWindow((XPlatformWindow*)self->m_data->m_platform, self);
#endif /* XPLATFORMWINDOW_ON */
 #if XACCESSIBLE_ON
    if (self->m_data->m_accessibleRoot)
        self->m_data->m_accessibleRoot->m_window = self;
    else
        self->m_data->m_accessibleRoot = XAccessible_createForWindow(self);
    #endif
    ((XObject*)self)->m_is_window = 1;
}

/* ==================== 表面与窗口标识 ==================== */

void XWindow_setSurfaceType(XWindow* self, XWindowSurfaceType surfaceType)
{ if (self && self->m_data) self->m_data->m_surfaceType = (uint8_t)surfaceType; }

XWindowSurfaceType XWindow_surfaceType(const XWindow* self)
{
    return self && self->m_data ? self->m_data->m_surfaceType
                                : XWindowSurface_Raster;
}

void XWindow_setVulkanInstance(XWindow* self, void* instance)
{
    if (self && self->m_data) self->m_data->m_vulkanInstance = instance;
}

void* XWindow_vulkanInstance(const XWindow* self)
{
    return (self && self->m_data) ? self->m_data->m_vulkanInstance : NULL;
}

XWindowSurfaceClass XWindow_surfaceClass(const XWindow* self)
{
    (void)self;
    return XWindowSurfaceClass_Window;
}

bool XWindow_supportsOpenGL(const XWindow* self)
{
    XWindowSurfaceType type;
    if (!self || !self->m_data) return false;
    type = self->m_data->m_surfaceType;
    return type == XWindowSurface_OpenGL ||
           type == XWindowSurface_RasterGL;
}

/* ==================== 可见性与创建 ==================== */

bool XWindow_isVisible(const XWindow* self)
{ return self && self->m_data && self->m_data->m_visible; }

XWindowVisibility XWindow_visibility(const XWindow* self)
{
    return self && self->m_data ? self->m_data->m_visibility
                                : XWindowVisibility_Hidden;
}

void XWindow_setVisibility(XWindow* self, XWindowVisibility visibility)
{
    if (!self || !self->m_data) return;
    switch (visibility) {
    case XWindowVisibility_Hidden:     XWindow_hide(self); break;
    case XWindowVisibility_Automatic:  XWindow_show(self); break;
    case XWindowVisibility_Windowed:   XWindow_showNormal(self); break;
    case XWindowVisibility_Minimized:  XWindow_showMinimized(self); break;
    case XWindowVisibility_Maximized:  XWindow_showMaximized(self); break;
    case XWindowVisibility_FullScreen: XWindow_showFullScreen(self); break;
    default: break;
    }
}

void XWindow_createHandle(XWindow* self)
{
    XWindowPrivate* data;
#if XGUIAPPLICATION_ON && XPLATFORMINTEGRATION_ON && XPLATFORMWINDOW_ON
    XPlatformWindow* platformWindow;
#endif
    if (!self || !(data = self->m_data) || data->m_created) return;
    /* 析构期拒绝复活：deinit 进行中不得重建句柄/补登记/发 ObjectCreated
       （复活链机理见 VXWindow_deinit 入口注释）。 */
    if (data->m_inDestruct) return;
    data->m_created = true;
#if XGUIAPPLICATION_ON && XPLATFORMINTEGRATION_ON && XPLATFORMWINDOW_ON
    /* 对齐 QWindow::create(): 应用拥有的平台集成层在此按需创建平台窗口。
       应用代码只需调用 show()/setVisible(true)，无需触及平台工厂。 */
    if (!data->m_platform) {
        XGuiApplication* app = XGuiApplication_instance();
        if (app && app->m_platformIntegration) {
            platformWindow = XPlatformIntegration_createPlatformWindow(
                app->m_platformIntegration, self);
            if (platformWindow)
                data->m_platformWindowLinked = true;
        }
    }
#endif /* XGUIAPPLICATION_ON && XPLATFORMINTEGRATION_ON && XPLATFORMWINDOW_ON */
#if XPLATFORMNATIVEWINDOW_ON
    /* 平台窗口已由应用集成层自动挂接时，创建系统窗口并接管真实 WId；
       创建失败/无平台后端则继续回落嵌入式自增虚拟 WId 行为。 */
    if (data->m_platform && data->m_nativeWindowAttached) {
        if (XPlatformNativeWindow_create(self)) {
            data->m_winId = XPlatformNativeWindow_winId(self);
            /* 初始标题同步（后端 create 内已兜底，这里按公共层状态再同步，
               保证 create 之后用户先 setTitle 的时序正确）。 */
            XPlatformNativeWindow_setTitle(self, data->m_title);
            /* 初始图标文本同步（对标 Qt qwidget.cpp:1233-1234
               QWidgetPrivate::create 在平台窗创建后补推已存 iconText）：
               create 之前 setWindowIconText 的调用只存值，此处补落地。 */
            if (data->m_iconText)
                XPlatformNativeWindow_setWindowIconText(self,
                                                        data->m_iconText);
            /* 初始图标同步（同 setTitle 时序口径：create 之前已 setIcon
               的在此补落地，供 WM 任务栏/Alt-Tab 取用；无图标跳过免
               属性 churn——清属性语义由 setIcon(NULL) 显式触发）。 */
            if (data->m_icon)
                XPlatformNativeWindow_setIcon(self, data->m_icon);
            /* 创建前已请求的状态（showMaximized/showMinimized 早于
               show() 时）在原生窗口就绪后补应用，否则状态位与原生
               几何不一致（对齐 Qt：状态在 create 后由平台窗口应用）。 */
            if (XWindow_effectiveState(data) != XWindowState_NoState)
                (void)XPlatformNativeWindow_setWindowState(
                    self, (uint32_t)XWindow_effectiveState(data));
        } else {
            /* 嵌入式 fbdev 单屏互斥（显示驱动活跃时拒绝 X11 窗口）等
               场景：创建被拒、回落虚拟 WId——必须如实摘除挂接标记。
               该标记语义是「已持有真实原生窗口」；fbdev 下它残留为
               true 会让窗口装饰层等以「是否挂接原生窗」判定窗口系统
               环境的模块全部失准（昆仑通态屏 auto 模式标题栏不渲染
               根因，2026-09-28 真机探针定位）。后续原生调用本就以
               m_created 为门槛，摘除零副作用。 */
            data->m_nativeWindowAttached = false;
        }
    }
#endif /* XPLATFORMNATIVEWINDOW_ON */
    if (data->m_winId == 0) data->m_winId = ++g_nextWinId;
#if XGUIAPPLICATION_ON
    XGuiApplication_addWindow(self);
#endif
#if XACCESSIBLE_ON
    XPlatformAccessibility_notifyWindow(XAccessibleEvent_ObjectCreated, self);
#endif
}

XWindowId XWindow_winId(const XWindow* self)
{
    XWindow* w = (XWindow*)self;
    if (!w || !w->m_data) return 0;
    /* 析构期返回 0：调用方（无障碍驱动等）以 0/NULL 为「无窗口」安全
       跳过；绝不允许此处惰性建柄复活垂死窗口。 */
    if (w->m_data->m_inDestruct) return 0;
    if (!w->m_data->m_created) XWindow_createHandle(w);
    return w->m_data->m_winId;
}

XWindowId XWindow_winIdIfCreated(const XWindow* self)
{
    const XWindow* w = self;
    if (!w || !w->m_data) return 0;
    if (w->m_data->m_inDestruct) return 0;
    /* 与框架内部「可用原生句柄」判定同口径（XWindow_setCursor 等处
     * 用 m_created && m_winId != 0）。不触发惰性建窗。 */
    if (!w->m_data->m_created || w->m_data->m_winId == 0) return 0;
    return w->m_data->m_winId;
}

bool XWindow_isDestructing(const XWindow* self)
{
    return self && self->m_data && self->m_data->m_inDestruct;
}

void XWindow_destroy(XWindow* self)
{
    XWindowPrivate* data;
    if (!self || !(data = self->m_data)) return;
#if XACCESSIBLE_ON
    /* destroy() 可重复调用；只为确实存在的平台窗口发送一次销毁通知，
       避免无障碍驱动把同一个根节点当作多个对象销毁。 */
    if (data->m_created)
        XPlatformAccessibility_notifyWindow(XAccessibleEvent_ObjectDestroyed, self);
#endif
#if XPLATFORMNATIVEWINDOW_ON
    if (data->m_created && data->m_nativeWindowAttached)
        XPlatformNativeWindow_destroy(self); /* 幂等；销毁归平台注册表。 */
    if ((data->m_flags & XWindowType_TypeMask) == XWindowType_ForeignWindow)
        data->m_nativeWindowAttached = false;
#endif /* XPLATFORMNATIVEWINDOW_ON */
#if XPLATFORMWINDOW_ON
    /* 外部窗口销毁后不再复用其平台对象，避免平台登记表继续借用 self。 */
    if ((data->m_flags & XWindowType_TypeMask) == XWindowType_ForeignWindow &&
        data->m_platform && data->m_platformWindowLinked) {
        XPlatformWindow_setWindow((XPlatformWindow*)data->m_platform, NULL);
        data->m_platform = NULL;
        data->m_platformWindowLinked = false;
    }
    /* r6-b 回归锁根修（2026-10-21）：集成层登记的平台窗口对象随窗口
     * 销毁兑现回收——此前只拆 XWindow→平台窗口方向借用指针，登记表
     * 元素滞留到集成层析构，每个「建柄→销毁」周期净泄漏一个
     * XPlatformWindow（对象+私有块+属性表共 312B，探针 12 轮线性
     * 实证）。对齐 Qt 6.8.3 QWindowPrivate::destroy（qwindow.cpp:2112
     * `delete std::exchange(platformWindow, nullptr)`）：先摘本侧借用
     * 指针再回收（防平台窗口析构重入，Qt 同序）；foreign 句柄已由上
     * 一分支摘除不入此路（QWindow::destroy 的 isForeignWindow 提前
     * 返回同款）。登记表查无此人（注入伪句柄/外部转移对象）时
     * releasePlatformWindow 不动不删，仅同步摘借用指针，所有权语义
     * 不变。销毁后再 show 由 createHandle 的 `!m_platform` 分支按需
     * 重建（对标 Qt create() after destroy()）。 */
    else if (data->m_platform && data->m_platformWindowLinked) {
        XWindowPlatform* ownedHandle = data->m_platform;
        data->m_platform = NULL;
        data->m_platformWindowLinked = false;
#if XGUIAPPLICATION_ON && XPLATFORMINTEGRATION_ON
        {
            XGuiApplication* app = XGuiApplication_instance();
            if (app && app->m_platformIntegration)
                (void)XPlatformIntegration_releasePlatformWindow(
                    app->m_platformIntegration, (XPlatformWindow*)ownedHandle);
        }
#endif /* XGUIAPPLICATION_ON && XPLATFORMINTEGRATION_ON */
    }
#endif /* XPLATFORMWINDOW_ON */
    data->m_created = false;
    data->m_winId = 0;
    data->m_exposed = false;
#if XGUIAPPLICATION_ON
    /* [焦点登记 destroy 即清 2026-10-25] 对标 Qt 6.8.3
     * QWindowPrivate::destroy()（qwindow.cpp:2112-2113
     * `if (focus_window == q) focus_window = q->parent()`）：应用级
     * 焦点窗口是**借用**登记，平台窗口拆除时即须摘除，不能等对象
     * 析构的 removeWindow 兜底——deleteLater 延迟回收的桥接窗
     * （XWidget_destroyWindow defer 路径）在兑现前的一圈内仍会被
     * handleFocusWindowChanged 选为 oldFocused 补发 FOCUS_OUT（新窗
     * ShowWindow 的 WM_SETFOCUS 同步触发），事件打进半拆窗口后经
     * VXWidgetWindow_event 转发给已释放根控件（GPU 回归 WER dump
     * 实测 AV）。Qt 析构函数里还有同款二次清理（qwindow.cpp:200，
     * QTBUG-75326）；本框架 removeWindow 已承担该角色，此处补齐
     * destroy 时机。必须走裸赋值入口（transferFocusWindowForDestroy）
     * 而非 setFocusWindow：后者发射 focusWindowChanged 并联动 IME
     * setFocusObject 链，destroy 半拆状态下信号重入即崩（dock/float
     * 循环实测）。父窗口回退与 Qt 同款：焦点交给父窗而非清空。 */
    if (XGuiApplication_focusWindow() == self)
        XGuiApplication_transferFocusWindowForDestroy(
            self, XWindow_parent(self, XWindowAncestor_ExcludeTransients));
#endif
}

/* ==================== 父窗口与顶层判断 ==================== */

void XWindow_setParent(XWindow* self, XWindow* parent)
{
    XWindowPrivate* data;
    XObject* object;
    XWindow* oldParent;
    if (!self || !(data = self->m_data)) return;
    object = (XObject*)self;
    /* Qt 6.8：Desktop 类型父窗口视为 NULL（使其成为顶层）。 */
    if (parent && XWindow_type(parent) == XWindowType_Desktop)
        parent = NULL;
    if (data->m_parentWindow == parent && object->m_parent == (XObject*)parent)
        return;
    oldParent = data->m_parentWindow;
    data->m_parentWindow = parent;
    XObject_setParent(object, (XObject*)parent);
    /* XObject_setParent 可能因线程亲和性/对象状态拒绝请求；不能只更新
       XWindow 私有副本，否则父查询与 children 列表会永久不一致。 */
    if (object->m_parent != (XObject*)parent) {
        data->m_parentWindow = oldParent;
        return;
    }
    /* 可见且（父为 NULL 或父已创建平台句柄）时重新应用可见性。 */
    if (data->m_visible && (!parent ||
        (parent->m_data && parent->m_data->m_created)))
        XWindow_setVisible(self, true);
}

XWindow* XWindow_parent(const XWindow* self, XWindowAncestorMode mode)
{
    XWindowPrivate* data;
    if (!self || !(data = self->m_data)) return NULL;
    if (mode == XWindowAncestor_IncludeTransients && !data->m_parentWindow)
        return data->m_transientParent;
    return data->m_parentWindow;
}

bool XWindow_isTopLevel(const XWindow* self)
{
    /* 对齐 Qt QWindow::isTopLevel：仅普通父窗口为 NULL 即顶层；
       瞬态父不影响顶层判定。 */
    if (!self || !self->m_data) return false;
    return self->m_data->m_parentWindow == NULL;
}

bool XWindow_isAncestorOf(const XWindow* self, const XWindow* child,
                          XWindowAncestorMode mode)
{
    const XWindow* walk;
    if (!self || !child) return false;
    for (walk = XWindow_parent(child, mode); walk;
         walk = XWindow_parent(walk, mode)) {
        if (walk == self) return true;
    }
    return false;
}

/* ==================== 模态 ==================== */

bool XWindow_isModal(const XWindow* self)
{
    return self && self->m_data &&
           self->m_data->m_modality != XWindowModality_NonModal;
}

XWindowModality XWindow_modality(const XWindow* self)
{
    return self && self->m_data ? self->m_data->m_modality
                                : XWindowModality_NonModal;
}

void XWindow_setModality(XWindow* self, XWindowModality modality)
{
    XWindowPrivate* data;
    if (!self || !(data = self->m_data) || data->m_modality == modality) return;
    data->m_modality = (uint8_t)modality;
    XWindow_modalityChanged_signal(self, modality);
}

/* ==================== 表面格式 ==================== */

void XWindow_setFormat(XWindow* self, const XSurfaceFormat* format)
{
    if (!self || !self->m_data) return;
#if XSURFACEFORMAT_ON
    self->m_data->m_format = format ? *format : XSurfaceFormat_defaultFormat();
#else
    self->m_data->m_format = XWindow_mergeFormat(format);
#endif
}

XSurfaceFormat XWindow_format(const XWindow* self)
{
    if (!self || !self->m_data) return XWindow_mergeFormat(NULL);
    return XWindow_mergeFormat(&self->m_data->m_format);
}

XSurfaceFormat XWindow_requestedFormat(const XWindow* self)
{
    if (!self || !self->m_data) return XWindow_mergeFormat(NULL);
    return self->m_data->m_format;
}

/* ==================== 窗口标志与类型 ==================== */

void XWindow_setFlags(XWindow* self, XWindowFlags flags)
{
    XWindowPrivate* data;
    if (!self || !(data = self->m_data)) return;
    data->m_flags = flags;
#if XPLATFORMINTEGRATION_ON && XPLATFORMNATIVEWINDOW_ON
    /* 对标 QWindow::setFlags：句柄已存在时同步调用平台窗口的
     * setWindowFlags（Qt 路径 QWindow::setFlags ->
     * QPlatformWindow::setWindowFlags -> QXcbWindow::setWindowFlags，
     * X11 落地 _NET_WM_STATE/_NET_WM_HINTS）。此前只改内部值，
     * 创建后改 flags 无任何平台效果；创建前仍只存值（创建期
     * override_redirect 逻辑不变），未挂接原生窗口时平台调用安全
     * no-op。 */
    if (data->m_created && data->m_nativeWindowAttached)
        (void)XPlatformNativeWindow_setWindowFlags(self, (uint32_t)flags);
#endif /* XPLATFORMINTEGRATION_ON && XPLATFORMNATIVEWINDOW_ON */
}

XWindowFlags XWindow_flags(const XWindow* self)
{ return self && self->m_data ? self->m_data->m_flags : 0; }

void XWindow_setFlag(XWindow* self, XWindowType flag, bool on)
{
    XWindowFlags flags;
    if (!self || !self->m_data) return;
    flags = self->m_data->m_flags;
    if (on)
        flags |= (XWindowFlags)flag;
    else
        flags &= (XWindowFlags)~flag;
    /* 经 setFlags 统一走平台同步（对标 QWindow::setFlag 转调
     * setFlags 的语义）。 */
    XWindow_setFlags(self, flags);
}

XWindowType XWindow_type(const XWindow* self)
{
    return self && self->m_data
        ? (XWindowType)(self->m_data->m_flags & XWindowType_TypeMask)
        : XWindowType_Widget;
}

/* ==================== 标题 ==================== */

XString* XWindow_title(const XWindow* self)
{
    const XString* value = self && self->m_data
                               ? self->m_data->m_title : NULL;
    return value ? XString_create_copy(value) : XString_create();
}

void XWindow_setTitle(XWindow* self, const XString* title)
{
    XWindowPrivate* data;
    const XString* old;
    if (!self || !(data = self->m_data)) return;
    old = data->m_title;
    if ((old == NULL) == (title == NULL)) {
        if (!old) return;
        if (XString_equals(old, title, XChar_CaseSensitive)) return;
    }
    if (!XWindow_setString(&data->m_title, title)) return;
    XWindow_windowTitleChanged_signal(self, data->m_title);
#if XACCESSIBLE_ON
    /* 设置标题通常早于 createHandle；此时不应为无障碍路径查询强制创建
       虚拟 WId，否则随后挂接平台窗口会错过真实原生句柄。 */
    if (data->m_created)
        XPlatformAccessibility_notifyWindow(XAccessibleEvent_NameChanged, self);
#endif
#if XPLATFORMNATIVEWINDOW_ON
    if (data->m_created && data->m_nativeWindowAttached)
        XPlatformNativeWindow_setTitle(self, data->m_title);
#endif /* XPLATFORMNATIVEWINDOW_ON */
}

void XWindow_setTitle_2(XWindow* self, const char* title)
{
    XString* value = title ? XString_create_utf8(title) : NULL;
    if (title && !value) return;
    XWindow_setTitle(self, value);
    if (value) XClassDelete((XClass*)value);
}

/* ==================== 图标文本（EWMH _NET_WM_ICON_NAME） ==================== */

XString* XWindow_iconText(const XWindow* self)
{
    const XString* value = self && self->m_data
                               ? self->m_data->m_iconText : NULL;
    return value ? XString_create_copy(value) : XString_create();
}

void XWindow_setIconText(XWindow* self, const XString* iconText)
{
    XWindowPrivate* data;
    const XString* old;
    if (!self || !(data = self->m_data)) return;
    old = data->m_iconText;
    /* 同 setTitle：null 与空串按「都未设置」对待早退（值与旧值相等即
       不重复下发）。 */
    if ((old == NULL) == (iconText == NULL)) {
        if (!old) return;
        if (XString_equals(old, iconText, XChar_CaseSensitive)) return;
    }
    if (!XWindow_setString(&data->m_iconText, iconText)) return;
#if XPLATFORMNATIVEWINDOW_ON
    /* 对标 QXcbWindow::setWindowIconText（qxcbwindow.cpp:1339-1349）：窗口
       已创建时把图标文本写平台属性 _NET_WM_ICON_NAME（UTF8_STRING）。
       非 xcb 后端 no-op（Qt 非 xcb 构建同款）。 */
    if (data->m_created && data->m_nativeWindowAttached)
        XPlatformNativeWindow_setWindowIconText(self, data->m_iconText);
#endif /* XPLATFORMNATIVEWINDOW_ON */
}

void XWindow_setIconText_2(XWindow* self, const char* iconText)
{
    XString* value = iconText ? XString_create_utf8(iconText) : NULL;
    if (iconText && !value) return;
    XWindow_setIconText(self, value);
    if (value) XClassDelete((XClass*)value);
}

/* ==================== 透明度与遮罩 ==================== */

void XWindow_setOpacity(XWindow* self, float level)
{
    XWindowPrivate* data;
    if (!self || !(data = self->m_data)) return;
    if (level < 0.0f) level = 0.0f;
    if (level > 1.0f) level = 1.0f;
    if (XWindow_floatNear(level, data->m_opacity)) return;
    data->m_opacity = level;
    XWindow_opacityChanged_signal(self, level);
}

float XWindow_opacity(const XWindow* self)
{ return self && self->m_data ? self->m_data->m_opacity : 1.0f; }

void XWindow_setMask(XWindow* self, const XRegion* region)
{
    XWindowPrivate* data;
    if (!self || !(data = self->m_data)) return;
    if (region) {
        /* m_mask 已在 XWindow_init 中初始化；复制会复用其矩形容量，
           扩容失败时 XRegion_copy 保留旧遮罩，故不能先清空或 deinit。 */
        if (!XWindow_copyRegion(region, &data->m_mask)) return;
        data->m_hasMask = true;
    } else {
        XRegion_clear(&data->m_mask);
        data->m_hasMask = false;
    }
}

void XWindow_mask(const XWindow* self, XRegion* out)
{
    XWindowPrivate* data;
    if (!self || !(data = self->m_data)) {
        if (out) XRegion_clear(out);
        return;
    }
    if (!out) return;
    if (data->m_hasMask) XRegion_copy(&data->m_mask, out);
    else XRegion_clear(out);
}

/* ==================== 激活 / 内容方向 / 设备像素比 ==================== */

bool XWindow_isActive(const XWindow* self)
{ return self && self->m_data && self->m_data->m_active; }

void XWindow_reportContentOrientationChange(XWindow* self,
                                            XScreenOrientation orientation)
{
    XWindowPrivate* data;
    if (!self || !(data = self->m_data) ||
        data->m_contentOrientation == orientation) return;
    data->m_contentOrientation = (uint8_t)orientation;
    XWindow_contentOrientationChanged_signal(self, orientation);
}

XScreenOrientation XWindow_contentOrientation(const XWindow* self)
{
    return self && self->m_data
        ? self->m_data->m_contentOrientation
        : XScreenOrientation_Primary;
}

float XWindow_devicePixelRatio(const XWindow* self)
{ return self && self->m_data ? self->m_data->m_devicePixelRatio : 1.0f; }

/* ==================== 内容旋转（2026-10-18 新增） ==================== */

/**
 * @brief      查询窗口是否支持软件内容旋转（框架内部能力入口）。
 * @details    能力权威在**平台层**：各原生窗口后端自持两类判据——
 *             ①上屏通道是否具备（X11 查 32 位直拷视觉；RGB16(565) 构建与
 *             真 24 位视觉无旋转实现）；②dpr 口径——present 的物理放大腿
 *             与旋转换算口径是否互斥。②与平台实现强相关，故框架层不
 *             内联平台策略：
 *               - 桌面 win32（SetDIBitsToDevice 直拷）/ X11（XPutImage
 *                 直拷）上屏不带缩放，物理放大与逐像素转置叠加会算错 →
 *                 dpr>1 判不支持，由调用方降级 0°；
 *               - 安卓相反：旋转在**逻辑空间**完成（xpad_drawImageRotated
 *                 逐像素 R⁻¹ 反查逻辑源坐标），再按实测 presentScale
 *                 （surfW/logicalW）放大到物理，两者正交，dpr 只影响
 *                 放大倍数、不影响旋转正确性 → dpr>1 仍支持。
 *             历史本函数在窗口层内联 `#if defined(__ANDROID__)` 分支自答，
 *             理由是「安卓构建里原始窗口层与 Unsupported 的桩同名、桩的
 *             恒 false 会顶掉」——该理由已过期：桩的哨兵守卫明确排除安卓
 *             （Drive/Unsupported/Graphics/XPlatformNativeWindow_unsupported.c
 *             的 `#if ... || !defined(__ANDROID__)`），安卓构建里该符号
 *             只有 Drive/Android 一处定义，无同名冲突；且安卓
 *             XPLATFORMNATIVEWINDOW_ON 为 1（原生窗口层参与编译），
 *             契约声明可见。
 * @param      self 目标窗口；可为 NULL。
 * @return     支持返回 true；入参非法或平台不支持返回 false。
 */
bool XWindow_rotationSupported(const XWindow* self)
{
    int supported;
    float dpr;
    if (!self || !self->m_data) return false;
    dpr = self->m_data->m_devicePixelRatio;
    /* 原生窗口段（win32 / X11 / 安卓）：**优先**问平台自己的实现——
       旋转能力（含各自的 dpr 口径）由该层回答；若先问驱动层，安卓会走
       fbdev 分支而拿不到自己的判据。四个平台后端都实现了该符号
       （posix 无 X11 时由 Unsupported 桩兜底），任何构建配置下链接均完整。 */
    supported = XPlatformNativeWindow_rotationSupported(self);
    if (supported)
    {
        {
            /* 诊断探针（XGUI_ROT_DEBUG=1 开启；设备能力链排查用，stderr）。 */
            static signed char dbg = -1;
            if (dbg < 0) dbg = (getenv("XGUI_ROT_DEBUG") != NULL);
            if (dbg) fprintf(stderr, "[ROT] rotationSupported: dpr=%.3f -> %d\n",
                             (double)dpr, supported);
        }
        return supported;
    }
#if XGUI_ON && XPLATFORM_FBDEV_ON
    /* fbdev 直写构建：原生窗口层整体落 Unsupported 桩（Linux 无 X11 时
       XPlatformNativeWindow_posix.c 的 X11 实现编译出局），其
       rotationSupported 恒 false 会错杀 fbdev 直写路径——能力权威在
       显示驱动+后备存储（rotationCapable 含「旋转态切带缓冲」模式
       切换），驱动在位即由存储侧回答。 */
    if (XPlatformDisplayDriver_active())
    {
        bool capable = XPlatformBackingStore_rotationCapable();
        /* fbdev 直写同为 1:1 直拷：dpr>1 与逐像素转置互斥。平台级 dpr
           闸在各自的 rotationSupported 内（win32 / X11 / 安卓），本路
           不经那些后端，故在此守同一闸（fbdev 屏 dpr 由 DPI override
           决定，可能 >1）。 */
        supported = (capable && dpr <= 1.0f) ? 1 : 0;
        {
            /* 诊断探针（XGUI_ROT_DEBUG=1；能力链排查用，stderr）。 */
            static signed char dbg = -1;
            if (dbg < 0) dbg = (getenv("XGUI_ROT_DEBUG") != NULL);
            if (dbg) fprintf(stderr,
                             "[ROT] xpwn: driver active, capable=%d dpr=%.3f -> %d\n",
                             (int)capable, (double)dpr, (int)supported);
        }
        return supported;
    }
    {
        static signed char dbg = -1;
        if (dbg < 0) dbg = (getenv("XGUI_ROT_DEBUG") != NULL);
        if (dbg) fprintf(stderr, "[ROT] xpwn: driver NULL -> canRotateDirect\n");
    }
#endif
    return false;
}

int XWindow_contentRotationDegrees(const XWindow* self)
{
    int req;
    if (!self || !self->m_data) return 0;
    req = (int)self->m_data->m_contentRotation;
    /* 有效角度纯读、无回写：0 或平台不支持时返回 0。
       [2026-10-24 安卓旋转接入] 此处**不再重复**查 XWindow_rotationSupported：
       能力判定已在 XWindow_setContentRotation 入口把关（平台不支持时角根本
       不会被写入），重复查询会引入二次判定差异，导致「写入了角、读出来
       却是 0」这种自相矛盾的现象。
       [2026-10-24 平台层归位] 原注释所据的「安卓构建里原生窗口层与
       Unsupported 桩同名（rotationSupported）、查询结果取决于静态库成员
       顺序」已不成立：桩的哨兵守卫明确排除安卓，该符号在安卓构建里只有
       Drive/Android 一处定义。 */
    return req;
}

bool XWindow_rotationSwapsAxes(int deg)
{
    return XWindow_rotationSwapsAxesInline(deg);
}

bool XWindow_setContentRotation(XWindow* self, int deg)
{
    int norm;
    XWindowPrivate* data;
    if (!self || !(data = self->m_data)) return false;
    if (!XWindow_rotationNormalize(deg, &norm)) return false;
    if (norm != 0 && !XWindow_rotationSupported(self)) return false;
    if (data->m_contentRotation == (int16_t)norm) return true;
    data->m_contentRotation = (int16_t)norm;
    XWindow_contentRotationChanged_signal(self, norm);
#if XBACKINGSTORE_ON && XPLATFORMBACKINGSTORE_ON
    /* 【旋转模式切换 2026-10-21 定稿】通知后备存储层按窗口切换实例模式：
       旋转≠0 的实例切出零拷贝（native 缓冲）进带缓冲（present 侧 R⁻¹
       行写需要逻辑朝向中间帧），回 0° 重新探测接入。fbdev 影子缓冲架
       构下实例恒不在零拷贝模式，通知为账面维护零扰动。 */
    XPlatformBackingStore_windowRotationChanged(self, norm);
#endif
    /* 刻意不同步触发重绘：层级不倒置（XWindow 低层不回调 XWidget 高层），
       由 XWidget_setContentRotation 置整帧脏闩 + 入脏区，下一帧 PAINT
       自然消费（含 CSD 标题栏条带，见 XWidget.c flushBackingStore）。 */
    return true;
}

XRect XWindow_screenFootprint(const XWindow* self)
{
    XRect out;
    int W, H;
    if (!self || !self->m_data) { XRect_init(&out, 0, 0, 0, 0); return out; }
    {
        XRect geom = XWindow_geometry(self);
        W = geom.width;
        H = geom.height;
        /* 原点不随旋转变：只对调宽高轴。 */
        XRect_init(&out, geom.x, geom.y, W, H);
    }
    if (XWindow_rotationSwapsAxes(XWindow_contentRotationDegrees(self)))
    {
        int t = out.width;
        out.width = out.height;
        out.height = t;
    }
    return out;
}

void XWindow_setDevicePixelRatio_internal(XWindow* self, float ratio)
{
    /* 框架内部推送口（screen dpr 信号→遍历 allWindows 的运行期补线）：
       等值短路保证桌面 dpr=1 下信号路径零扰动；变化时只落快照不发
       信号，重绘节奏由调用方经 XWindow_requestUpdate 统一驱动。 */
    if (!self || !self->m_data) return;
    if (self->m_data->m_devicePixelRatio == ratio) return;
    self->m_data->m_devicePixelRatio = ratio;
}

/* ==================== 窗口状态 ==================== */

XWindowState XWindow_windowState(const XWindow* self)
{
    return self && self->m_data ? XWindow_effectiveState(self->m_data)
                                : XWindowState_NoState;
}

XWindowStates XWindow_windowStates(const XWindow* self)
{ return self && self->m_data ? self->m_data->m_windowStates : 0; }

void XWindow_setWindowState(XWindow* self, XWindowState state)
{ XWindow_setWindowStates(self, (XWindowStates)state); }

#if XSCREEN_ON
/** @brief 软件窗口状态的目标屏幕矩形（可用几何优先，几何兜底）。
 *  @return 屏幕未接线或几何为空返回 false。 */
static bool xwin_screenRect(XWindow* self, XRect* out)
{
    XRect g;
    XScreen* screen = XWindow_screen(self);
    if (screen) {
        g = XScreen_availableGeometry(screen);
        if (g.width > 0 && g.height > 0) {
            *out = g;
            return true;
        }
        g = XScreen_geometry(screen);
        if (g.width > 0 && g.height > 0) {
            *out = g;
            return true;
        }
    }
#if XGUI_ON && XPLATFORM_FBDEV_ON
    /* 无窗口系统环境的几何事实源=fbdev 显示驱动（面板即屏幕）。
     * XWindow_screen 当前为恒 NULL 桩，缺此回退时软件最大化/全屏
     * 只翻状态位、几何永不落地（昆仑通态真机 2026-09-29 工作流实
     * 证：□ 点击字形翻转而窗口不动）。与窗口装饰层的面板探测同源。 */
    {
        const XPlatformDisplayDriverOps* ops = XPlatformDisplayDriver_active();
        XPlatformDisplayInfo info;
        if (ops && ops->probe && ops->probe(&info) &&
            info.m_width > 0 && info.m_height > 0) {
            XRect_init(out, 0, 0, info.m_width, info.m_height);
            return true;
        }
    }
#endif
    (void)g;
    (void)self;
    return false;
}
#else
static bool xwin_screenRect(XWindow* self, XRect* out)
{
    (void)self;
    (void)out;
    return false;
}
#endif /* XSCREEN_ON */

/** @brief 无窗口管理器环境的软件窗口状态（fbdev 直驱：原生
 *  setWindowState 是 no-op，最大化/全屏在此落地几何）。
 *  进最大化/全屏保存正常几何并铺满屏幕；退出恢复。最小化为纯状态位
 *  （Qt 语义：可见性 Minimized、窗口保持"可见"；无 shell/任务栏的
 *  单应用环境无几何效果——与桌面无 WM 时 WM 缺位的行为一致，恢复走
 *  showNormal）。 */
static void xwin_applySoftwareWindowState(XWindow* self,
                                          XWindowPrivate* data,
                                          XWindowState before,
                                          XWindowState after)
{
    XRect target;
    bool enterZoom = (after & (XWindowState_Maximized |
                               XWindowState_FullScreen)) != 0;
    bool wasZoom = (before & (XWindowState_Maximized |
                              XWindowState_FullScreen)) != 0;
    if (enterZoom && !wasZoom) {
        if (!data->m_normalGeometryValid) {
            /* 【空几何守卫 2026-10-28】当前几何为空（0×0——建窗序异常/
             * 未布局即进全屏）时不得存为 normalGeometry：Qt 的
             * normalGeometry 只在正常态持有真实 crect 时才有意义，存入
             * 0×0 会让退出全屏把窗口还原成零尺寸（输入命中全失+零重绘
             * =界面冻结）。空几何时不标记 valid，退出走「保持当前几何」
             * 兜底（restore 分支要求 valid）。 */
            if (data->m_geometry.width > 0 && data->m_geometry.height > 0)
            {
                data->m_normalGeometry = data->m_geometry;
                data->m_normalGeometryValid = true;
            }
        }
        if (xwin_screenRect(self, &target)) {
            /* 旋转感知最大化（2026-10-22 用户需求「全屏换向保持全屏」）：
               内容旋转换轴时最大化目标取对调后的逻辑矩形，footprint 恰
               铺满面板。 */
            if (XWindow_rotationSwapsAxes(XWindow_contentRotationDegrees(self))) {
                int t = target.width;
                target.width = target.height;
                target.height = t;
            }
            XWindow_setGeometry_rect(self, &target);
#if XGUI_ON && XPLATFORM_FBDEV_ON
            /* 窗口级几何变化必须回推控件层：桌面 X11 由 ConfigureNotify
             * 经 XWSI 走同一路径，无 WM 环境没人回显——不回推则封装
             * 控件（XWidgetWindow）尺寸停留旧值，无 resizeEvent、无重
             * 排、无重绘，「最大化后整屏黑仅悬浮层存活」（昆仑通态真
             * 机 2026-09-28 工作流量化 99.7% 黑像素根因）。 */
            XWindowSystemInterface_handleGeometryChange(self, &target);
#endif
        }
    } else if (!enterZoom && wasZoom && data->m_normalGeometryValid) {
        data->m_normalGeometryValid = false;
        XWindow_setGeometry_rect(self, &data->m_normalGeometry);
#if XGUI_ON && XPLATFORM_FBDEV_ON
        XWindowSystemInterface_handleGeometryChange(
            self, &data->m_normalGeometry);
#endif
    }
}

void XWindow_setWindowStates(XWindow* self, XWindowStates states)
{
    XWindowPrivate* data;
    XWindowState before;
    XWindowState after;
    if (!self || !(data = self->m_data)) return;
    /* Qt 6.8：WindowActive 位不可写，清除并忽略。 */
    if (states & XWindowState_Active) {
        states &= (XWindowStates)~XWindowState_Active;
        /* 复用一个既有告警通道：错误日志。 */
        XERROR_PRINTF("XWindow::setWindowStates: ignore WindowActive\n");
    }
    before = XWindow_effectiveState(data);
    data->m_windowStates = states;
    after = XWindow_effectiveState(data);
    /* 无原生窗（无 WM）时软件落地最大化/全屏/最小化，再走通用状态
       通知链；此时下方平台同步保持 no-op 语义。 */
    if (after != before && !data->m_nativeWindowAttached)
        xwin_applySoftwareWindowState(self, data, before, after);
    /* 状态同步到平台层（对标 QPlatformWindow::setWindowState）：
       原生窗挂接时每次调用都同步（不受 after!=before 门控）——EWMH
       状态变更是发往根窗口的 fire-and-forget ClientMessage，WM 忽略
       或竞态丢失后本地状态位已被本函数置起，若只在状态变化时发送，
       平台层将被永久跳过（本地「已最大化」与 WM 实际 Normal 永久失
       同步：桌面实测 2026-09-29，最大化钮首次点击失效后按钮在最大
       化/还原间空翻，WM 永不再收到请求）。重复 ADD 已持有状态对 WM
       幂等无害（重申语义），对标 Qt xcb 每次 setWindowState 都重发。
       平台层未创建原生窗口时该调用安全 no-op。 */
#if XPLATFORMINTEGRATION_ON && XPLATFORMNATIVEWINDOW_ON
    if (data->m_nativeWindowAttached)
        (void)XPlatformNativeWindow_setWindowState(
            self, (uint32_t)after);
#endif
    if (after != before)
        XWindow_windowStateChanged_signal(self, after);
    XWindow_updateVisibility(self);
}

void XWindow_reportWindowStateChanged(XWindow* self, XWindowState state)
{
    XWindowPrivate* data;
    XWindowState before;
    XWindowState after;
    if (!self || !(data = self->m_data)) return;
    /* 平台上报路径：与 setWindowStates 相同的「持久化 + 信号 + 可见性」
       三步，但**不**调用 XPlatformNativeWindow_setWindowState——平台是
       本状态的事实来源（WM 实测结果），回写会形成注入回环。 */
    before = XWindow_effectiveState(data);
    data->m_windowStates = (XWindowStates)state;
    after = XWindow_effectiveState(data);
    if (after != before)
    {
        XWindow_windowStateChanged_signal(self, after);
        /* 【WindowStateChange 事件补派 2026-10-28 对齐 Qt】WM 回写路径
         * 此前只发信号——XEvent WINDOW_STATE_CHANGE 只在控件侧请求路径
         * （XWidget_setWindowState 尾部）派发，平台强制改态（WM 强制
         * 还原/安卓沉浸式启动对齐）时控件树收不到 changeEvent。Qt 全部
         * 路径都会以 QEvent::WindowStateChange 送达 widget（qwidgetwindow
         * .cpp 桥接转发）。本处把事件发到**窗口对象**：普通 XWindow 无
         * 事件分支自然忽略；XWidgetWindow（XWidget.c 桥）转发给归属顶
         * 层控件——与软件路径「直派控件」在控件侧汇合为同一事件，不重
         * 不漏（软件路径不发窗口事件，无双重派发）。 */
        XWindow_sendEvent(self, XEVENT_TYPE_WINDOW_STATE_CHANGE);
    }
    /* 【批2 fix-verify#0 2026-11-06】激活上报兑现待激活焦点靶：Qt 的
     * setFocus 在窗口未激活时只把焦点诉求记在窗口上（focus_child，
     * qwidget.cpp:6668-6670 else 分支 updateFocusChild），窗口激活时
     * 由激活路径真正移焦。X 侧闸内登记（XWidget_setFocus_2 →
     * xwidget_pendingFocusRegister），此处 Active 位由无到有时兑现
     * （XWidget_pendingFocusRedeem 按平台窗口反查登记表）。 */
    if ((after & XWindowState_Active) && !(before & XWindowState_Active))
        XWidget_pendingFocusRedeem(self);
    /* 最小化上报同样要联动可见性枚举（Minimized→Minimized 可见性），
       与 setWindowStates 末尾的 updateVisibility 保持一致。 */
    XWindow_updateVisibility(self);
}

/* ==================== 瞬态父窗口 ==================== */

#if XPLATFORMNATIVEWINDOW_ON
/* 内部契约（非公开 API，原型仅本翻译单元可见；win32 真实现、posix/
 * unsupported 空实现兜底）：迟到的 setTransientParent 平台落地——
 * 双方已建柄时换原生 owner 并抬到 owner 之上；未建柄时 no-op，建柄期
 * XPlatformNativeWindow_create 以 m_transientParent 作 hWndParent 一次
 * 性建出 owned 窗。此前本函数只存账+发信号，从不向平台传播（win32 下
 * WS_POPUP 无 owner 无任何 Z 序保护：owner 激活/raise 即把弹层压到
 * 主窗之后）。 */
extern bool XPlatformNativeWindow_setTransientParent(XWindow* window,
                                                     XWindow* parent);
#endif

/* [弹窗随转·方案A 2026-10-18] 瞬态弹层旋转继承（私有，仅本翻译单元）：
   从 XWindow_setTransientParent 抽出，供 show 路径（XWindow_setVisible）
   复用。背景：弹层原生柄一次建、隐藏不销毁（XWidget_setVisible 仅
   visible && !m_windowHandle 才建柄），下拉/菜单重开不再经过
   XWidget_createWindow→setTransientParent，继承点只跑一次——owner 在
   收起期间旋转换角后重开弹层仍带首开时刻的旧角（10-18 用户实测：0°
   首开→主窗转 270°→重开，弹窗恒 170x82 正置错位）。show 路径对已建柄
   瞬态族重跑本函数后，「owner 旋转角变更以重开弹层生效」的口径才真正
   成立。角度无变化时等值短路，零扰动。 */
static void xwin_inheritTransientRotation(XWindow* self)
{
    XWindowPrivate* data;
    XWindow* parent;
    int16_t prevRot;
    if (!self || !(data = self->m_data)) return;
    parent = data->m_transientParent;
    prevRot = data->m_contentRotation;
    data->m_contentRotation =
        (int16_t)(parent && parent->m_data
                      ? parent->m_data->m_contentRotation
                      : 0);
    /* 已建柄的迟到继承：旋转角变化后重跑一次平台 resize——resize 路径
       的 applyRotationFootprint 会按新角对调原生 footprint（posix 平台
       setGeometry 去重按「逻辑几何+已应用旋转角」双维比对，角变不放
       行短路，见 XPlatformNativeWindow_posix.c 方案B），present 旋转拷
       贝/输入 UnmapPoint 均按窗现查角，同帧随新角生效。未建柄时零额外
       动作：建柄路径按现查角取 footprint，天然正确。 */
    if (data->m_created && data->m_contentRotation != prevRot)
    {
        XWindow_resize_2(self, data->m_geometry.width,
                         data->m_geometry.height);
#if XBACKINGSTORE_ON && XPLATFORMBACKINGSTORE_ON
        /* 【旋转模式切换 2026-10-21】弹层继承换角同样通知后备存储层
           （与 XWindow_setContentRotation 同口径）：已建柄弹层的既有
           实例按新角切换零拷贝/带缓冲模式。 */
        XPlatformBackingStore_windowRotationChanged(
            self, (int)data->m_contentRotation);
#endif
    }
    {
        /* 诊断探针（XGUI_ROT_DEBUG=1 开启；弹层随转链排查用，stderr）。 */
        static signed char dbg = -1;
        if (dbg < 0) dbg = (getenv("XGUI_ROT_DEBUG") != NULL);
        if (dbg)
            fprintf(stderr,
                    "[WN] inheritRot win=%p type=%d rot %d -> %d "
                    "geom=(%d,%d %dx%d)\n",
                    (void*)self, (int)XWindow_type(self), (int)prevRot,
                    (int)data->m_contentRotation, data->m_geometry.x,
                    data->m_geometry.y, data->m_geometry.width,
                    data->m_geometry.height);
    }
}

void XWindow_setTransientParent(XWindow* self, XWindow* parent)
{
    XWindowPrivate* data;
    bool changed;
    if (!self || !(data = self->m_data)) return;
    /* Qt 6.8：只拒绝「非顶层」与「自身」。 */
    if (parent && (!XWindow_isTopLevel(parent) || parent == self)) {
        XERROR_PRINTF("XWindow::setTransientParent: invalid parent\n");
        return;
    }
    changed = data->m_transientParent != parent;
    data->m_transientParent = parent;
    /* [旋转继承 2026-10-18] 弹层继承瞬态父的内容旋转角：m_contentRotation
       每窗独立（缺省 0=不转），下拉/菜单等弹窗不继承时在已旋转的主窗
       上呈正置错位（10-18 用户实测截图）。继承后弹窗自动走同一套
       footprint 对调/present 旋转拷贝/输入 UnmapPoint 链（均按窗读取
       XWindow_contentRotationDegrees）。弹层为瞬态对象：owner 旋转角
       变更以重开弹层生效，不做打开态同步。
       [弹窗随转·方案A 2026-10-18] 继承+已建柄重跑 resize 抽为
       xwin_inheritTransientRotation；「以重开生效」此前不成立——重开不
       经过本函数（柄隐藏不销毁），现由 XWindow_setVisible 的 show 路径
       对已建柄 Popup/ToolTip 补跑。 */
    xwin_inheritTransientRotation(self);
    /* Qt 6.8：无条件发射 transientParentChanged。 */
    XWindow_transientParentChanged_signal(self, parent);
    (void)changed;
#if XPLATFORMNATIVEWINDOW_ON
    /* 已建柄的窗口迟到登记：即时向平台落地（win32 GWLP_HWNDPARENT +
       抬升）；未建柄时 no-op——建柄期经 hWndParent 通路生效。 */
    if (data->m_created && data->m_nativeWindowAttached)
        (void)XPlatformNativeWindow_setTransientParent(self, parent);
#endif
}

XWindow* XWindow_transientParent(const XWindow* self)
{
    return self && self->m_data ? self->m_data->m_transientParent : NULL;
}

bool XWindow_isExposed(const XWindow* self)
{ return self && self->m_data && self->m_data->m_exposed; }

void XWindow_setExposed(XWindow* self, bool exposed)
{
    if (!self || !self->m_data) return;
    self->m_data->m_exposed = exposed;
}

/* ==================== 尺寸约束 ==================== */

XSize XWindow_minimumSize(const XWindow* self)
{
    return self && self->m_data ? self->m_data->m_minimumSize
                                : (XSize){0, 0};
}

XSize XWindow_maximumSize(const XWindow* self)
{
    return self && self->m_data ? self->m_data->m_maximumSize
                                : (XSize){0, 0};
}

XSize XWindow_baseSize(const XWindow* self)
{
    return self && self->m_data ? self->m_data->m_baseSize
                                : (XSize){0, 0};
}

XSize XWindow_sizeIncrement(const XWindow* self)
{
    return self && self->m_data ? self->m_data->m_sizeIncrement
                                : (XSize){0, 0};
}

int XWindow_minimumWidth(const XWindow* self)
{ return XWindow_minimumSize(self).width; }
int XWindow_minimumHeight(const XWindow* self)
{ return XWindow_minimumSize(self).height; }
int XWindow_maximumWidth(const XWindow* self)
{ return XWindow_maximumSize(self).width; }
int XWindow_maximumHeight(const XWindow* self)
{ return XWindow_maximumSize(self).height; }

/** @brief 设置尺寸约束共用实现（对标 QWindow::setMinimumSize/setMaximumSize）。 */
static void XWindow_setMinMaxSize(XWindow* self, const XSize* minimum,
                                  const XSize* maximum)
{
    XWindowPrivate* data;
    XSize min;
    XSize max;
    if (!self || !(data = self->m_data)) return;
    /* 未给出的维度保留当前值：setMinimumSize/setMaximumSize 互不影响
       （对标 Qt）；NULL 的公开语义由封装层展开为 (0,0)/QWINDOWSIZE_MAX。 */
    min = minimum ? *minimum : data->m_minimumSize;
    max = maximum ? *maximum : data->m_maximumSize;
    /* expandedTo(0,0) 语义：负值裁剪为 0；boundedTo(max) 语义。 */
    if (min.width < 0) min.width = 0;
    if (min.height < 0) min.height = 0;
    if (max.width > XWINDOW_MAX_SIZE) max.width = XWINDOW_MAX_SIZE;
    if (max.height > XWINDOW_MAX_SIZE) max.height = XWINDOW_MAX_SIZE;
    if (max.width < min.width) max.width = min.width;
    if (max.height < min.height) max.height = min.height;

    if (min.width != data->m_minimumSize.width) {
        data->m_minimumSize.width = min.width;
        XWindow_minimumWidthChanged_signal(self, min.width);
    }
    if (min.height != data->m_minimumSize.height) {
        data->m_minimumSize.height = min.height;
        XWindow_minimumHeightChanged_signal(self, min.height);
    }
    if (max.width != data->m_maximumSize.width) {
        data->m_maximumSize.width = max.width;
        XWindow_maximumWidthChanged_signal(self, max.width);
    }
    if (max.height != data->m_maximumSize.height) {
        data->m_maximumSize.height = max.height;
        XWindow_maximumHeightChanged_signal(self, max.height);
    }
    /* 当前几何越界时按 Qt 语义自动 resize 夹紧。 */
    if (data->m_geometry.width < data->m_minimumSize.width ||
        data->m_geometry.height < data->m_minimumSize.height ||
        data->m_geometry.width > data->m_maximumSize.width ||
        data->m_geometry.height > data->m_maximumSize.height) {
        XSize current = {data->m_geometry.width, data->m_geometry.height};
        if (current.width < data->m_minimumSize.width)
            current.width = data->m_minimumSize.width;
        if (current.height < data->m_minimumSize.height)
            current.height = data->m_minimumSize.height;
        if (current.width > data->m_maximumSize.width)
            current.width = data->m_maximumSize.width;
        if (current.height > data->m_maximumSize.height)
            current.height = data->m_maximumSize.height;
        XWindow_resize_2(self, current.width, current.height);
    }
    /* 记账后同步原生 WM 尺寸约束（X11 PMinSize/PMaxSize；无原生窗或
     * 平台不支持时后端内部 no-op）——缺此同步时 setFixedSize 固定的
     * 对话框在 kwin/DDE 下仍可被拖拽改尺寸（实测根因）。 */
    XPlatformNativeWindow_setSizeHints(self);
}

void XWindow_setMinimumSize(XWindow* self, const XSize* size)
{
    XSize zero = {0, 0};
    if (!self || !self->m_data) return;
    XWindow_setMinMaxSize(self, size ? size : &zero, NULL);
}

void XWindow_setMaximumSize(XWindow* self, const XSize* size)
{
    XSize maxSize = {XWINDOW_MAX_SIZE, XWINDOW_MAX_SIZE};
    if (!self || !self->m_data) return;
    XWindow_setMinMaxSize(self, NULL, size ? size : &maxSize);
}

void XWindow_setBaseSize(XWindow* self, const XSize* size)
{
    if (!self || !self->m_data) return;
    self->m_data->m_baseSize = size ? *size : (XSize){0, 0};
}

void XWindow_setSizeIncrement(XWindow* self, const XSize* size)
{
    if (!self || !self->m_data) return;
    self->m_data->m_sizeIncrement = size ? *size : (XSize){0, 0};
}

void XWindow_setMinimumWidth(XWindow* self, int w)
{ if (self && self->m_data) XWindow_setMinimumSize(self, &(XSize){w, self->m_data->m_minimumSize.height}); }
void XWindow_setMinimumHeight(XWindow* self, int h)
{ if (self && self->m_data) XWindow_setMinimumSize(self, &(XSize){self->m_data->m_minimumSize.width, h}); }
void XWindow_setMaximumWidth(XWindow* self, int w)
{ if (self && self->m_data) XWindow_setMaximumSize(self, &(XSize){w, self->m_data->m_maximumSize.height}); }
void XWindow_setMaximumHeight(XWindow* self, int h)
{ if (self && self->m_data) XWindow_setMaximumSize(self, &(XSize){self->m_data->m_maximumSize.width, h}); }

/* ==================== 几何与坐标 ==================== */

XRect XWindow_geometry(const XWindow* self)
{ return self && self->m_data ? self->m_data->m_geometry
                              : (XRect){0, 0, 0, 0}; }

XMargins XWindow_frameMargins(const XWindow* self)
{
    if (self && self->m_data) return self->m_data->m_frameMargins;
    return (XMargins){0, 0, 0, 0};
}

void XWindow_setFrameMargins(XWindow* self, const XMargins* margins)
{
    if (!self || !self->m_data) return;
    if (margins)
        self->m_data->m_frameMargins = *margins;
    else
        self->m_data->m_frameMargins = (XMargins){0, 0, 0, 0};
}

void XWindow_setCsdFrameSuppressed(XWindow* self, bool suppressed)
{
    /* 只更新快照位，不触发任何平台调用；置位后的原生装饰抑制由平台
     * 后端在下一次装饰提示组装时读取落实（XWindow.h 公开头不暴露）。 */
    if (self && self->m_data)
        self->m_data->m_csdFrameSuppressed = suppressed ? 1u : 0u;
}

bool XWindow_isCsdFrameSuppressed(const XWindow* self)
{
    return self && self->m_data ? self->m_data->m_csdFrameSuppressed != 0u
                                : false;
}

bool XWindow_isNativeWindowAttached(const XWindow* self)
{
    return self && self->m_data ? self->m_data->m_nativeWindowAttached
                                : false;
}

XRect XWindow_frameGeometry(const XWindow* self)
{ return XWindow_geometry(self); }

XPoint XWindow_framePosition(const XWindow* self)
{ return (XPoint){XWindow_x(self), XWindow_y(self)}; }

void XWindow_setFramePosition(XWindow* self, const XPoint* point)
{ XWindow_setPosition(self, point); }

int XWindow_width(const XWindow* self)
{ return XWindow_geometry(self).width; }
int XWindow_height(const XWindow* self)
{ return XWindow_geometry(self).height; }
int XWindow_x(const XWindow* self)
{ return XWindow_geometry(self).x; }
int XWindow_y(const XWindow* self)
{ return XWindow_geometry(self).y; }

XSize XWindow_size(const XWindow* self)
{
    XRect geometry = XWindow_geometry(self);
    return (XSize){geometry.width, geometry.height};
}

XPoint XWindow_position(const XWindow* self)
{
    XRect geometry = XWindow_geometry(self);
    return (XPoint){geometry.x, geometry.y};
}

/** @brief 按位置/尺寸更新几何并发射逐字段变化信号（Qt 缺省无平台实现）。 */
static void XWindow_setGeometryFields(XWindow* self, int posx, int posy,
                                      int w, int h)
{
    XWindowPrivate* data;
    bool changed = false;
    if (!self || !(data = self->m_data)) return;
    if (posx != data->m_geometry.x) {
        data->m_geometry.x = posx;
        changed = true;
        XWindow_xChanged_signal(self, posx);
    }
    if (posy != data->m_geometry.y) {
        data->m_geometry.y = posy;
        changed = true;
        XWindow_yChanged_signal(self, posy);
    }
    if (w != data->m_geometry.width) {
        data->m_geometry.width = w;
        changed = true;
        XWindow_widthChanged_signal(self, w);
    }
    if (h != data->m_geometry.height) {
        data->m_geometry.height = h;
        changed = true;
        XWindow_heightChanged_signal(self, h);
    }
#if XPLATFORMNATIVEWINDOW_ON
    /* 原生窗口同步：后端按自身记录去重，杜绝 ConfigureNotify/WM_SIZE 回环。 */
    if (data->m_created && data->m_nativeWindowAttached) {
        XRect nativeGeom;
        nativeGeom.x = posx;
        nativeGeom.y = posy;
        nativeGeom.width = w;
        nativeGeom.height = h;
        /* [弹层落位域·平台分流 2026-10-22] 瞬态弹层（Popup）顶层几何的
           账本口径恒为**逻辑全局**（XComboBox xcombo_popupReposition/
           XWindowDecoration 系统菜单的父链累加定位契约，fbdev 真机实
           测正确，不得回退）；X11 原生窗 x/y 是设备全局坐标，90/180/
           270 旋转态弹层的落位锚点换算在**平台层 setGeometry 去重之后**
           进行（XPlatformNativeWindow_posix.c：去重/回环防护必须吃逻辑
           值，换算放在去重之后才不会把设备锚点回灌成逻辑账本形成旋转
           游走回环）。本层零改动，仅注释立契。 */
        XPlatformNativeWindow_setGeometry(self, &nativeGeom);
    }
#endif /* XPLATFORMNATIVEWINDOW_ON */
#if XACCESSIBLE_ON
    if (changed && data->m_created)
        XPlatformAccessibility_notifyWindow(XAccessibleEvent_LocationChanged,
                                            self);
#endif
}

void XWindow_setPosition(XWindow* self, const XPoint* pt)
{
    XRect geometry = XWindow_geometry(self);
    int x = pt ? pt->x : 0;
    int y = pt ? pt->y : 0;
    XWindow_setGeometry(self, x, y, geometry.width, geometry.height);
}

void XWindow_setPosition_2(XWindow* self, int posx, int posy)
{ XWindow_setGeometry(self, posx, posy, XWindow_width(self), XWindow_height(self)); }

void XWindow_resize(XWindow* self, const XSize* newSize)
{
    int w = newSize ? newSize->width : 0;
    int h = newSize ? newSize->height : 0;
    XWindow_setGeometryFields(self, XWindow_x(self), XWindow_y(self), w, h);
}

void XWindow_resize_2(XWindow* self, int w, int h)
{ XWindow_setGeometryFields(self, XWindow_x(self), XWindow_y(self), w, h); }

void XWindow_setGeometry(XWindow* self, int posx, int posy, int w, int h)
{
    XWindowPrivate* data;
    if (!self || !(data = self->m_data)) return;
    data->m_positionAutomatic = false;
    XWindow_setGeometryFields(self, posx, posy, w, h);
}

void XWindow_setGeometry_rect(XWindow* self, const XRect* rect)
{
    XRect geometry = rect ? *rect : (XRect){0, 0, 0, 0};
    XWindow_setGeometry(self, geometry.x, geometry.y,
                        geometry.width, geometry.height);
}

void XWindow_setX(XWindow* self, int value)
{ XWindow_setGeometry(self, value, XWindow_y(self), XWindow_width(self), XWindow_height(self)); }
void XWindow_setY(XWindow* self, int value)
{ XWindow_setGeometry(self, XWindow_x(self), value, XWindow_width(self), XWindow_height(self)); }
void XWindow_setWidth(XWindow* self, int value)
{ XWindow_setGeometry(self, XWindow_x(self), XWindow_y(self), value, XWindow_height(self)); }
void XWindow_setHeight(XWindow* self, int value)
{ XWindow_setGeometry(self, XWindow_x(self), XWindow_y(self), XWindow_width(self), value); }

/* ==================== 坐标映射 ==================== */

XPoint XWindow_mapToGlobal(const XWindow* self, const XPoint* pos)
{
    XPoint offset = XWindow_globalOffset(self);
    XPoint p = pos ? *pos : (XPoint){0, 0};
    p.x += offset.x;
    p.y += offset.y;
    return p;
}

XPoint XWindow_mapFromGlobal(const XWindow* self, const XPoint* pos)
{
    XPoint offset = XWindow_globalOffset(self);
    XPoint p = pos ? *pos : (XPoint){0, 0};
    p.x -= offset.x;
    p.y -= offset.y;
    return p;
}

XPointF XWindow_mapToGlobal_f(const XWindow* self, const XPointF* pos)
{
    XPoint offset = XWindow_globalOffset(self);
    XPointF p = pos ? *pos : (XPointF){0.0f, 0.0f};
    p.x += (float)offset.x;
    p.y += (float)offset.y;
    return p;
}

XPointF XWindow_mapFromGlobal_f(const XWindow* self, const XPointF* pos)
{
    XPoint offset = XWindow_globalOffset(self);
    XPointF p = pos ? *pos : (XPointF){0.0f, 0.0f};
    p.x -= (float)offset.x;
    p.y -= (float)offset.y;
    return p;
}

/* ==================== 文件路径 / 图标 ==================== */

void XWindow_setFilePath(XWindow* self, const XString* filePath)
{ if (self && self->m_data) XWindow_setString(&self->m_data->m_filePath, filePath); }

void XWindow_setFilePath_2(XWindow* self, const char* filePath)
{
    XString* value = filePath ? XString_create_utf8(filePath) : NULL;
    if (filePath && !value) return;
    XWindow_setFilePath(self, value);
    if (value) XClassDelete((XClass*)value);
}

XString* XWindow_filePath(const XWindow* self)
{
    const XString* value = self && self->m_data
                               ? self->m_data->m_filePath : NULL;
    return value ? XString_create_copy(value) : XString_create();
}

void XWindow_setIcon(XWindow* self, const XIcon* icon)
{
    if (!self || !self->m_data) return;
    XWindow_setIconInternal(&self->m_data->m_icon, icon);
#if XPLATFORMNATIVEWINDOW_ON
    /* 运行期换图标即时落地（对标 QWindow::setIcon：句柄存在即转发
       QPlatformWindow::setIcon）；未挂接原生窗口时仅存值，create 期
       统一补同步（见创建路径的初始图标同步）。 */
    if (self->m_data->m_created && self->m_data->m_nativeWindowAttached)
        XPlatformNativeWindow_setIcon(self, self->m_data->m_icon);
#endif /* XPLATFORMNATIVEWINDOW_ON */
}

XIcon* XWindow_icon(const XWindow* self)
{
    XIcon* value = self && self->m_data ? self->m_data->m_icon : NULL;
    return XWindow_copyIcon(value);
}

/* ==================== 平台句柄 / 抓取 ==================== */

XWindowPlatform* XWindow_handle(const XWindow* self)
{ return self && self->m_data ? self->m_data->m_platform : NULL; }

void XWindow_setHandle(XWindow* self, XWindowPlatform* handle)
{
    XWindowPrivate* data;
    XWindowPlatform* oldHandle;
    if (!self || !(data = self->m_data)) return;
    if (data->m_platform == handle) {
#if XPLATFORMWINDOW_ON
        if (handle && (data->m_nativeWindowAttached ||
                       data->m_platformWindowLinked)) {
            XPlatformWindow_setWindow((XPlatformWindow*)handle, self);
            data->m_platformWindowLinked = true;
        }
#endif /* XPLATFORMWINDOW_ON */
        return;
    }
    oldHandle = data->m_platform;
#if XPLATFORMWINDOW_ON
    /* XWindowPlatform 是借用对象；替换前后都同步其反向窗口指针。
       该 API 仅接受平台后端创建的 XPlatformWindow；在后端尚未
       标记真实挂接时，调用方可能只是注入测试用伪句柄，不能解引用。 */
    if (data->m_platformWindowLinked && oldHandle)
        XPlatformWindow_setWindow((XPlatformWindow*)oldHandle, NULL);
#endif /* XPLATFORMWINDOW_ON */
    data->m_platform = handle;
    data->m_platformWindowLinked = false;
#if XPLATFORMWINDOW_ON
    if (data->m_nativeWindowAttached && handle) {
        XPlatformWindow_setWindow((XPlatformWindow*)handle, self);
        data->m_platformWindowLinked = true;
    }
#endif /* XPLATFORMWINDOW_ON */
}

void XWindow_setNativeWindowAttached(XWindow* self, bool attached)
{
    XWindowPrivate* data;
    bool wasAttached;
    if (!self || !(data = self->m_data)) return;
    wasAttached = data->m_nativeWindowAttached;
    if (wasAttached == attached) {
#if XPLATFORMWINDOW_ON
        /* true 是幂等操作，但可修复平台对象在外部转移后遗漏的反向指针。 */
        if (attached && data->m_platform) {
            XPlatformWindow_setWindow((XPlatformWindow*)data->m_platform, self);
            data->m_platformWindowLinked = true;
        }
#endif /* XPLATFORMWINDOW_ON */
        return;
    }
    if (!attached && wasAttached) {
        /* 解除真实挂接必须先注销后端登记。已创建窗口走公共 destroy，
           这样同时保留无障碍通知；未创建但仍有登记的异常路径也由后端
           幂等清理。 */
        if (data->m_created) {
            XWindow_destroy(self);
        } else {
#if XPLATFORMNATIVEWINDOW_ON
            XPlatformNativeWindow_destroy(self);
#endif /* XPLATFORMNATIVEWINDOW_ON */
        }
#if XPLATFORMWINDOW_ON
        if (data->m_platformWindowLinked) {
            if (data->m_platform)
                XPlatformWindow_setWindow((XPlatformWindow*)data->m_platform,
                                          NULL);
            data->m_platformWindowLinked = false;
        }
        if ((data->m_flags & XWindowType_TypeMask) ==
            XWindowType_ForeignWindow) {
            data->m_platform = NULL;
        }
#endif /* XPLATFORMWINDOW_ON */
        data->m_created = false;
        data->m_winId = 0;
        data->m_exposed = false;
    }
    data->m_nativeWindowAttached = attached;
#if XPLATFORMWINDOW_ON
    if (attached && data->m_platform) {
        XPlatformWindow_setWindow((XPlatformWindow*)data->m_platform, self);
        data->m_platformWindowLinked = true;
    }
#endif /* XPLATFORMWINDOW_ON */
}

bool XWindow_attachForeignHandle(XWindow* self, XWindowId nativeId)
{
#if XPLATFORMNATIVEWINDOW_ON
    XWindowPrivate* data;
    if (!self || !(data = self->m_data) || nativeId == 0) return false;
    /* 已创建的窗口已经拥有平台资源，不能在其上重绑外部句柄。 */
    if (data->m_created) return false;
    if (!XPlatformNativeWindow_attachForeign(self, nativeId)) return false;
    data->m_flags = XWindowType_ForeignWindow;
    data->m_created = true;
    data->m_winId = nativeId;
    data->m_nativeWindowAttached = true;
#if XGUIAPPLICATION_ON
    XGuiApplication_addWindow(self);
#endif
#if XACCESSIBLE_ON
    XPlatformAccessibility_notifyWindow(XAccessibleEvent_ObjectCreated, self);
#endif
    return true;
#else
    (void)self; (void)nativeId;
    return false;
#endif
}

bool XWindow_setKeyboardGrabEnabled(XWindow* self, bool grab)
{
#if XPLATFORMNATIVEWINDOW_ON
    if (self && self->m_data && self->m_data->m_nativeWindowAttached)
        return XPlatformNativeWindow_setKeyboardGrabEnabled(self, grab);
#else
    (void)self; (void)grab;
#endif /* XPLATFORMNATIVEWINDOW_ON */
    return false; /* Qt：平台不支持或窗口尚未挂接真实句柄。 */
}

bool XWindow_setMouseGrabEnabled(XWindow* self, bool grab)
{
#if XPLATFORMNATIVEWINDOW_ON
    if (self && self->m_data && self->m_data->m_nativeWindowAttached)
        return XPlatformNativeWindow_setMouseGrabEnabled(self, grab);
#else
    (void)self; (void)grab;
#endif /* XPLATFORMNATIVEWINDOW_ON */
    return false; /* Qt：平台不支持或窗口尚未挂接真实句柄。 */
}

/* ==================== 屏幕归属 ==================== */

#if XSCREEN_ON
XScreen* XWindow_screen(const XWindow* self)
{
    if (!self || !self->m_data) return NULL;
    if (self->m_data->m_screen) return self->m_data->m_screen;
    return XScreen_primaryScreen();
}

void XWindow_setScreen(XWindow* self, XScreen* screen)
{
    XWindowPrivate* data;
    XScreen* old;
    if (!self || !(data = self->m_data)) return;
    /* Qt 6.8：NULL 回退主屏幕；无主屏幕时 no-op。 */
    if (!screen) {
        screen = XScreen_primaryScreen();
        if (!screen) return;
    }
    old = data->m_screen;
    if (old == screen) return;
    /* Qt 6.8：只有顶层窗口可以设置屏幕（setTopLevelScreen 语义）。 */
    if (data->m_parentWindow != NULL) {
        XERROR_PRINTF("XWindow::setScreen: only top-level windows\n");
        return;
    }
    data->m_screen = screen;
    XWindow_screenChanged_signal(self, screen);
    /* 屏幕变化后同步设备像素比。 */
    data->m_devicePixelRatio = XScreen_devicePixelRatio(screen);
}
#else
XScreen* XWindow_screen(const XWindow* self)
{
    (void)self;
    return NULL;
}

void XWindow_setScreen(XWindow* self, XScreen* screen)
{
    (void)self;
    (void)screen;
}
#endif /* XSCREEN_ON */

/* ==================== 光标 ==================== */

#if XCURSOR_ON
XCursor* XWindow_cursor(const XWindow* self)
{
    XCursor* value = self && self->m_data ? self->m_data->m_cursor : NULL;
    return XWindow_copyCursor(value);
}

void XWindow_setCursor(XWindow* self, const XCursor* cursor)
{
    XWindowPrivate* data;
    if (!self || !(data = self->m_data)) return;
    /* 存储语义不变：深拷贝落位（批次二十四前的既有行为）。 */
    XWindow_setCursorInternal(&data->m_cursor, cursor);
#if XPLATFORMNATIVEWINDOW_ON
    /* 窗口级光标平台生效路径（复用批次二十四 XCursor 平台后端钩子，
       与 XWidget_setCursor 同一条 XDefineCursor 通道，不另设第二套）：
       仅在原生窗口已创建时应用——直接用私有 m_winId 而非
       XWindow_winId()，后者在未创建时会惰性建窗产生副作用。后端未
       注册 / 窗口未映射时静默失败，存储已完成（对标 Qt 平台插件
       不可用时光标仅存储）。非 NULL 光标走 apply；NULL 与 unsetCursor
       同义，走 clear 通道恢复默认。 */
    if (data->m_created && data->m_winId != 0) {
        if (data->m_cursor)
            /* [2026-10-28] 经生效口下发：应用覆盖光标存在时优先用
               覆盖形状（对标 Qt 覆盖光标优先于控件光标）。 */
            (void)XCursor_applyEffectiveToWindow((uintptr_t)data->m_winId,
                                                 data->m_cursor);
        else
            (void)XCursor_clearForWindow((uintptr_t)data->m_winId);
    }
#endif /* XPLATFORMNATIVEWINDOW_ON */
}

void XWindow_unsetCursor(XWindow* self)
{
    XWindowPrivate* data;
    if (!self || !(data = self->m_data)) return;
    XWindow_setCursorInternal(&data->m_cursor, NULL);
#if XPLATFORMNATIVEWINDOW_ON
    /* 平台清除路径：XUndefineCursor 恢复窗口默认光标（静默语义同上）。
       [2026-10-28] 经生效口：覆盖光标在位时不清（覆盖优先）。 */
    if (data->m_created && data->m_winId != 0)
        (void)XCursor_applyEffectiveToWindow((uintptr_t)data->m_winId, NULL);
#endif /* XPLATFORMNATIVEWINDOW_ON */
}
#else
XCursor* XWindow_cursor(const XWindow* self)
{
    (void)self;
    return NULL;
}

void XWindow_setCursor(XWindow* self, const XCursor* cursor)
{
    (void)self;
    (void)cursor;
}

void XWindow_unsetCursor(XWindow* self)
{ (void)self; }
#endif /* XCURSOR_ON */

/* ==================== 通过窗口 id 查找 ==================== */

XWindow* XWindow_fromWinId(XWindowId id)
{
#if XPLATFORMNATIVEWINDOW_ON
    /* 转发平台注册表反查（X11 Window / Win32 HWND）。 */
    return XPlatformNativeWindow_windowForWinId(id);
#else /* !XPLATFORMNATIVEWINDOW_ON */
    (void)id;
    /* 无平台后端：进程内不维护窗口注册表，恒返回 NULL（Qt 无平台时同理）。 */
    return NULL;
#endif /* XPLATFORMNATIVEWINDOW_ON */
}

/* ==================== 显示 / 隐藏 / 状态显示 ==================== */

#if XGUI_ON && XPLATFORM_FBDEV_ON
/**
 * @brief      fbdev 顶层窗 hide 后的腾空区恢复（X11 Unmap→Expose 等价）。
 * @details    本框架在 fbdev 单屏模式下自任合成器：一个顶层窗 hide 后，
 *             它原来占据的屏幕矩形必须由 Z 序更下的可见窗口逐层重绘
 *             覆盖，只有真正没有任何层覆盖的"裸余部"才铺桌面底色。
 *
 *             【逐层归属 2026-11-06】旧实现只找**首个**（最上层）相交
 *             层注入 expose 便 break，随后把 hiddenRect 减去该层几何的
 *             差集一股脑填 0xEF7D。对"独立浮窗（Tool 顶层）hide 回停靠"
 *             是致命的：浮窗 hide 矩形常**部分悬出**其宿主主窗口（真机
 *             探针：浮窗 (422,290 160x370) → y∈[290,660]，主窗口
 *             (232,90 560x420) → y∈[90,510]），悬出段 y∈[510,600]
 *             本该由更下层的 demo 全屏窗 (0,0 1024x600) 重绘成白底页面，
 *             却因 break 从没枚举到它 ⇒ 被判"裸余部"填桌面灰，且该区
 *             超出宿主 repaint 范围无人再覆盖 ⇒ 永久灰块残留（用户：
 *             "拖出成独立窗口再拖回去瞬间就有残留"）。
 *
 *             正确语义对标 X11：Unmap 后所有被遮挡窗口都收 Expose，按
 *             Z 序自顶向下逐层自绘；与 XWindowDecoration.c
 *             xwd_restoreExposeStrips / xwd_clearOutsideWindow 的逐层
 *             归属契约一致（那两处早已是不 break 的逐层扣除）。此处把
 *             该口径补齐到 hide 恢复链，消除两处实现的行为分叉。
 * @param      self 正在 hide 的顶层窗。
 * @return     无返回值。
 */
static void xwin_fbdevHideRestore(XWindow* self)
{
    XRect hiddenRect;
    XRegion remain;      /* 待归属区域：hiddenRect 扣除各下层窗占位后的余部。 */
    XRegion underRegion; /* 临时：单个下层窗的屏上占位。 */
    XVector* tops;
    size_t wi;
    bool dbg;
    if (!XPlatformDisplayDriver_active()) return;
    tops = XGuiApplication_allWindows();
    if (!tops) return;
    dbg = (getenv("XGUI_ROT_DEBUG") != NULL);
    hiddenRect = XWindow_screenFootprint(self);
    XRegion_init(&remain);
    XRegion_init(&underRegion);
    XRegion_addRect(&remain, &hiddenRect);
    /* 【子窗口同列 2026-10-31】下层枚举须含子窗口（demo 主窗即演示
     * 主窗的子窗口）：只看无父顶层会越过真正的下层窗。登记序=Z 序，
     * 逆序=自顶向下。逐层都处理，不 break。 */
    for (wi = XVector_size_base((const XContainer*)tops); wi > 0; --wi)
    {
        XWindow* under =
            *(XWindow**)XVector_at_base((const XVector*)tops,
                                        (int64_t)(wi - 1));
        XRect underRect;
        XRegion hit;
        int ri;
        if (!under || under == self || !XWindow_isVisible(under))
            continue;
        if (remain.count <= 0) break; /* 已全部归属，无需再向下枚举。 */
        underRect = XWindow_screenFootprint(under);
        /* 本层与待归属区的交集 = 该层需要重绘覆盖的腾空部分。 */
        XRegion_init(&hit);
        XRegion_clear(&underRegion);
        XRegion_addRect(&underRegion, &underRect);
        XRegion_intersected(&remain, &underRegion, &hit);
        if (hit.count > 0)
        {
            /* 交矩形（设备 footprint 域）→ under 局部逻辑矩形，注入
             * expose 驱动该层自绘上屏（present 遮挡剔除保证更高层不被
             * 覆盖）。rot=0 恒等；90/180/270 按 MapRect 逆变换。 */
            XRegion expose;
            XRect geom = XWindow_geometry(under);
            int rot = XWindow_contentRotationDegrees(under);
            XRegion_init(&expose);
            for (ri = 0; ri < hit.count; ++ri)
            {
                XRect local;
                int ldx = hit.rects[ri].x - underRect.x;
                int ldy = hit.rects[ri].y - underRect.y;
                int ldw = hit.rects[ri].width;
                int ldh = hit.rects[ri].height;
                switch (rot) {
                case 90:
                    local.x = ldy;
                    local.y = geom.height - ldx - ldw;
                    local.width = ldh;
                    local.height = ldw;
                    break;
                case 180:
                    local.x = geom.width - ldx - ldw;
                    local.y = geom.height - ldy - ldh;
                    local.width = ldw;
                    local.height = ldh;
                    break;
                case 270:
                    local.x = geom.width - ldy - ldh;
                    local.y = ldx;
                    local.width = ldh;
                    local.height = ldw;
                    break;
                default:
                    local.x = ldx;
                    local.y = ldy;
                    local.width = ldw;
                    local.height = ldh;
                    break;
                }
                if (local.width > 0 && local.height > 0)
                    XRegion_addRect(&expose, &local);
            }
            if (expose.count > 0)
                XWindowSystemInterface_handleExposeEvent(under, &expose);
            XRegion_deinit(&expose);
            if (dbg)
                fprintf(stderr,
                        "[WN] hideRestore layer win=%p hid=(%d,%d %dx%d) "
                        "under=(%d,%d %dx%d) hits=%d -> remain=%d\n",
                        (void*)self, hiddenRect.x, hiddenRect.y,
                        hiddenRect.width, hiddenRect.height,
                        underRect.x, underRect.y, underRect.width,
                        underRect.height, hit.count, remain.count);
        }
        XRegion_deinit(&hit);
        /* 本层占位从待归属区扣除：其覆盖的部分已交给它自绘，不再
         * 计入后续层、也不再铺桌面色。别名扣除（out==self）由
         * XRegion_subtracted 内部临时区域保证安全。 */
        XRegion_subtracted(&remain, &underRegion, &remain);
    }
    XRegion_deinit(&underRegion);
    /* 真·裸露余部=没有任何可见下层窗覆盖：维持 2026-10-04 关闭残影
     * 根修语义，铺桌面底色两缓冲（悬出屏幕/不与任何层相交的对话框）。
     * 逐层归属后这块只剩真正无归属的部分——独立浮窗回停靠场景下
     * demo 全屏窗已覆盖 y∈[510,600]，remain 为空 ⇒ 不再误铺灰块。 */
    if (remain.count > 0)
        XPlatformBackingStore_fillPanelRects(remain.rects, remain.count,
                                             0xEF7Du);
    if (dbg)
        fprintf(stderr,
                "[WN] hideRestore done win=%p hid=(%d,%d %dx%d) "
                "bareBands=%d\n",
                (void*)self, hiddenRect.x, hiddenRect.y,
                hiddenRect.width, hiddenRect.height, remain.count);
    XRegion_deinit(&remain);
    XClassDelete(tops);
}
#endif /* XGUI_ON && XPLATFORM_FBDEV_ON */

void XWindow_requestActivate(XWindow* self)
{
    XWindowPrivate* data;
    if (!self || !(data = self->m_data)) return;
    /* Qt 6.8：WindowDoesNotAcceptFocus 标志忽略激活请求。 */
    if (data->m_flags & XWindowType_WindowDoesNotAcceptFocus) return;
#if XPLATFORMNATIVEWINDOW_ON
    if (data->m_nativeWindowAttached)
        (void)XPlatformNativeWindow_requestActivate(self);
#endif /* XPLATFORMNATIVEWINDOW_ON */
    /* 无平台回退：直置激活并按值变化发射 activeChanged（对标 Qt 激活
       标志随焦点窗口变化联动；有平台时真实 FocusIn 回报仍会经事件
       路由二次联动，值去重保证信号不重复）。 */
    if (!data->m_active) {
        data->m_active = true;
        XWindow_activeChanged_signal(self);
    }
#if XGUIAPPLICATION_ON
    XGuiApplication_setFocusWindow(self, NULL);
#endif /* XGUIAPPLICATION_ON */
}

void XWindow_setVisible(XWindow* self, bool visible)
{
    XWindowPrivate* data;
    bool old;
    if (!self || !(data = self->m_data)) return;
    old = data->m_visible;
    if (visible != old) {
        {
            /* 诊断探针（XGUI_ROT_DEBUG=1 开启；弹层生命周期排查用）。 */
            static signed char dbg = -1;
            if (dbg < 0) dbg = (getenv("XGUI_ROT_DEBUG") != NULL);
            if (dbg)
            {
                XRect fp = XWindow_screenFootprint(self);
                fprintf(stderr,
                        "[WN] setVisible win=%p type=%d vis=%d rot=%d "
                        "geom=(%d,%d %dx%d) fp=(%d,%d %dx%d)\n",
                        (void*)self, (int)XWindow_type(self), visible ? 1 : 0,
                        (int)XWindow_contentRotationDegrees(self),
                        data->m_geometry.x, data->m_geometry.y,
                        data->m_geometry.width, data->m_geometry.height,
                        fp.x, fp.y, fp.width, fp.height);
            }
        }
        data->m_visible = visible;
        XWindow_visibleChanged_signal(self, visible);
        XWindow_updateVisibility(self);
    } else if (data->m_created || data->m_platform || !visible) {
        /* 根因(R-96)：无平台句柄路径此前只在挂接平台时去重，同值重复
           setVisible 重发 Show/HideEvent 并重设 exposed，与有句柄路径
           语义不一致。现句柄已建、已挂平台及隐藏同值一律早退；仅保留
           「未建句柄且请求显示」的同值重入——那是 setParent 在父窗口
           补建句柄后重放可见性的合法路径（见 XWindow_setParent 尾部
           setVisible(true) 重入）。 */
        return;
    }
    /* 显示时若原生窗口尚未创建则延迟创建（挂接/未挂接统一入口）。
       已挂接真实原生窗口的可见性变化在下方统一同步给平台后端。 */
    if (!self->m_data->m_created) {
        if (data->m_parentWindow &&
            (!data->m_parentWindow->m_data ||
             !data->m_parentWindow->m_data->m_created))
            return;
        if (visible) XWindow_createHandle(self);
    }
    /* [弹窗随转·方案A 2026-10-18] show 路径旋转重继承：瞬态族（Popup/
       ToolTip，平台 override-redirect 弹层集合 Popup/ToolTip/SplashScreen
       的弹层子集）且 owner 非空时补跑继承——弹层柄一次建、隐藏不销毁，
       重开不再经过 XWidget_createWindow→setTransientParent，owner 在收
       起期间旋转换角后必须在此补继承，否则弹窗 footprint/present/输入
       三链按旧角（恒首开时刻值）显影。首开路径 setTransientParent 已在
       建柄前继承过同一角，此处等值短路零扰动。 */
    if (visible &&
        (XWindow_type(self) == XWindowType_Popup ||
         XWindow_type(self) == XWindowType_ToolTip) &&
        data->m_transientParent)
        xwin_inheritTransientRotation(self);
    if (visible) {
        XWindow_sendEvent(self, XEVENT_TYPE_SHOW);
        data->m_exposed = true;
    } else {
        XWindow_sendEvent(self, XEVENT_TYPE_HIDE);
        data->m_exposed = false;
    }
#if XPLATFORMNATIVEWINDOW_ON
    if (data->m_created && data->m_nativeWindowAttached)
        XPlatformNativeWindow_setVisible(self, visible);
#endif /* XPLATFORMNATIVEWINDOW_ON */
#if XGUI_ON && XPLATFORM_FBDEV_ON
    /* fbdev 无窗口系统的弹层暴露恢复：顶层窗 hide 后腾空矩形按 Z 序
     * 自顶向下逐层交还下层可见窗重绘，真·裸露余部才铺桌面底色。
     * 详见 xwin_fbdevHideRestore 注释（2026-11-06 逐层归属根修：
     * 独立浮窗回停靠时悬出宿主的余部不再被误铺桌面灰永久残留）。 */
    if (!visible)
        xwin_fbdevHideRestore(self);
#endif /* XGUI_ON && XPLATFORM_FBDEV_ON */
#if XACCESSIBLE_ON
    /* 仅已创建平台句柄的窗口才向无障碍驱动通知可见性变化：未创建/
       已销毁（m_created=false，含析构中）时通知会经 winId() 惰性
       建柄把垂死窗口复活（与 VXWindow_deinit 析构通知的 m_created
       守卫同口径）。 */
    if (old != visible && data->m_created)
        XPlatformAccessibility_notifyWindow(XAccessibleEvent_StateChanged,
                                            self);
#endif
}

void XWindow_show(XWindow* self)
{
    if (!self || !self->m_data) return;
    /* 简化：无平台后端时顶层与子窗口均走 showNormal。 */
    XWindow_showNormal(self);
}

void XWindow_hide(XWindow* self)
{ XWindow_setVisible(self, false); }

void XWindow_showMinimized(XWindow* self)
{
    if (!self || !self->m_data) return;
    XWindow_setWindowStates(self, XWindowState_Minimized);
    XWindow_setVisible(self, true);
}

void XWindow_showMaximized(XWindow* self)
{
    if (!self || !self->m_data) return;
    XWindow_setWindowStates(self, XWindowState_Maximized);
    XWindow_setVisible(self, true);
}

void XWindow_showFullScreen(XWindow* self)
{
    if (!self || !self->m_data) return;
    XWindow_setWindowStates(self, XWindowState_FullScreen);
    XWindow_setVisible(self, true);
    XWindow_requestActivate(self);
}

void XWindow_showNormal(XWindow* self)
{
    if (!self || !self->m_data) return;
    XWindow_setWindowStates(self, XWindowState_NoState);
    XWindow_setVisible(self, true);
}

bool XWindow_close(XWindow* self)
{
    XWindowPrivate* data;
    bool accepted;
    if (!self || !(data = self->m_data)) return false;
    /* Qt 6.8：重入保护（嵌套 close 直接返回 true）。 */
    if (data->m_closing) return true;
    /* Qt 6.8：非顶层窗口不处理关闭。 */
    if (!XWindow_isTopLevel(self)) return false;
    /* Qt 6.8：无平台窗口直接返回 true，不派发 CloseEvent。 */
    if (!data->m_platform) return true;
    XEvent* event = XEvent_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                     XEVENT_TYPE_CLOSE);
    if (!event) return false;
    data->m_closing = true;
    XCoreApplication_sendEvent((XObject*)self, (XEvent*)event);
    accepted = XEvent_isAccepted(event);
    XClassDelete((XEvent*)event);
    data->m_closing = false;
    if (accepted) {
        XWindow_hide(self);
        XWindow_destroy(self);
    }
    return true;
}

void XWindow_raise(XWindow* self)
{
    XWindowPrivate* data;
    /* 根因修复（复扫 R-35）：Z 序与激活解耦（对标 QWindow::raise——
       只提升堆叠顺序，不改激活态；激活唯一来源是焦点窗口变化，
       见 VXWindow_event 焦点路由与 requestActivate）。此前 raise 直置
       m_active=true 造成 isActive 与真实焦点永久脱钩，本函数不回填
       m_active。win32 后端已补 XPlatformNativeWindow_raise/lower 平台
       Z 序接口：无平台窗口时与 Qt 一致保持空操作。 */
    if (!self || !(data = self->m_data)) return;
    if (data->m_platform)
        XPlatformNativeWindow_raise(self);
}

void XWindow_lower(XWindow* self)
{
    XWindowPrivate* data;
    /* 对标 QWindow::lower：仅降低堆叠顺序，不改激活态（同 raise 解耦）。 */
    if (!self || !(data = self->m_data)) return;
    if (data->m_platform)
        XPlatformNativeWindow_lower(self);
}

/** @brief 判断边缘组合是否为 Qt 合法 resize 边缘（单边或两条直角邻边）。 */
static bool XWindow_validResizeEdges(XWindowEdges edges)
{
    int top = (edges & XWindowEdge_Top) ? 1 : 0;
    int left = (edges & XWindowEdge_Left) ? 1 : 0;
    int right = (edges & XWindowEdge_Right) ? 1 : 0;
    int bottom = (edges & XWindowEdge_Bottom) ? 1 : 0;
    int count = top + left + right + bottom;
    if (count == 0 || count > 2) return false;
    if (count == 1) return true;
    /* 两条边必须是直角邻边：不允许对边（Top|Bottom / Left|Right）。 */
    if ((edges & XWindowEdge_Top) && (edges & XWindowEdge_Bottom)) return false;
    if ((edges & XWindowEdge_Left) && (edges & XWindowEdge_Right)) return false;
    return true;
}

bool XWindow_startSystemResize(XWindow* self, XWindowEdges edges)
{
    XWindowPrivate* data;
    bool minMaxOk;
    if (!self || !(data = self->m_data)) return false;
    if (!XWindow_isVisible(self) || !data->m_platform) return false;
    if (!XWindow_validResizeEdges(edges)) return false;
    /* 对标 QWindow::startSystemResize（qwindow.cpp:1170-1189）：
     * min==max（固定尺寸）时直接拒绝——尺寸不可变就没有 resize 语义。
     * **注意**：Qt 的条件是 `d->maximumSize == d->minimumSize`
     * **相等即拒绝**；此处沿用既有实现的反向判定（不等才允许），
     * 二者等价。 */
    minMaxOk = data->m_minimumSize.width != data->m_maximumSize.width ||
               data->m_minimumSize.height != data->m_maximumSize.height;
    if (!minMaxOk) return false;
    /* [台账 §B12 2026-11-15] 真正下发平台会话：X11 发
     * _NET_WM_MOVERESIZE ClientMessage（方向码逐条对齐 Qt
     * qtEdgesToXcbMoveResizeDirection，qxcbwindow.cpp:2451-2472）并把
     * 指针抓取交给 WM；Win32 走 WM_SYSCOMMAND + SC_SIZE。此前本函数
     * 只做几何/可见性校验后**直接返回 true**，从不调用平台，用户拖边缘
     * 毫无反应（矩阵 §B12「无平台调用」）。 */
    return XGuiApplication_startSystemResize(self, (uint32_t)edges);
}

bool XWindow_startSystemMove(XWindow* self)
{
    XWindowPrivate* data;
    if (!self || !(data = self->m_data)) return false;
    return XWindow_isVisible(self) && data->m_platform != NULL;
}

void XWindow_alert(XWindow* self, int msec)
{
    if (!self || !self->m_data) return;
    self->m_data->m_alertMsec = msec;
}

void XWindow_requestUpdate(XWindow* self)
{
    if (!self || !self->m_data) return;
    self->m_data->m_updateRequested = true;
}

void* XWindow_accessibleRoot(const XWindow* self)
{
#if XACCESSIBLE_ON
    return self && self->m_data ? self->m_data->m_accessibleRoot : NULL;
#else
    (void)self;
    return NULL;
#endif
}

XObject* XWindow_focusObject(const XWindow* self)
{
    if (!self) return NULL;
    return (XObject*)self;
}

/* ==================== 通知信号（19 个，对标 QWindow 全部信号） ==================== */

void* XWindow_screenChanged_signal(XWindow* self, XScreen* screen)
{
    if (!self) return (void*)(size_t)XWindow_screenChanged_signal;
    XWindow_emit(self, (size_t)XWindow_screenChanged_signal,
                 XVarList_Create(XVar(XScreen*, screen)));
    return (void*)(size_t)XWindow_screenChanged_signal;
}

void* XWindow_modalityChanged_signal(XWindow* self, XWindowModality modality)
{
    if (!self) return (void*)(size_t)XWindow_modalityChanged_signal;
    XWindow_emit(self, (size_t)XWindow_modalityChanged_signal,
                 XVarList_Create(XVar(XWindowModality, modality)));
    return (void*)(size_t)XWindow_modalityChanged_signal;
}

void* XWindow_windowStateChanged_signal(XWindow* self, XWindowState windowState)
{
    if (!self) return (void*)(size_t)XWindow_windowStateChanged_signal;
    XWindow_emit(self, (size_t)XWindow_windowStateChanged_signal,
                 XVarList_Create(XVar(XWindowState, windowState)));
    return (void*)(size_t)XWindow_windowStateChanged_signal;
}

void* XWindow_windowTitleChanged_signal(XWindow* self, const XString* title)
{
    XString* value;
    if (!self) return (void*)(size_t)XWindow_windowTitleChanged_signal;
    value = (XString*)title;
    XWindow_emit(self, (size_t)XWindow_windowTitleChanged_signal,
                 XVarList_Create(XVar(XString*, value)));
    return (void*)(size_t)XWindow_windowTitleChanged_signal;
}

void* XWindow_xChanged_signal(XWindow* self, int value)
{
    if (!self) return (void*)(size_t)XWindow_xChanged_signal;
    XWindow_emit(self, (size_t)XWindow_xChanged_signal,
                 XVarList_Create(XVar(int, value)));
    return (void*)(size_t)XWindow_xChanged_signal;
}

void* XWindow_yChanged_signal(XWindow* self, int value)
{
    if (!self) return (void*)(size_t)XWindow_yChanged_signal;
    XWindow_emit(self, (size_t)XWindow_yChanged_signal,
                 XVarList_Create(XVar(int, value)));
    return (void*)(size_t)XWindow_yChanged_signal;
}

void* XWindow_widthChanged_signal(XWindow* self, int value)
{
    if (!self) return (void*)(size_t)XWindow_widthChanged_signal;
    XWindow_emit(self, (size_t)XWindow_widthChanged_signal,
                 XVarList_Create(XVar(int, value)));
    return (void*)(size_t)XWindow_widthChanged_signal;
}

void* XWindow_heightChanged_signal(XWindow* self, int value)
{
    if (!self) return (void*)(size_t)XWindow_heightChanged_signal;
    XWindow_emit(self, (size_t)XWindow_heightChanged_signal,
                 XVarList_Create(XVar(int, value)));
    return (void*)(size_t)XWindow_heightChanged_signal;
}

void* XWindow_minimumWidthChanged_signal(XWindow* self, int value)
{
    if (!self) return (void*)(size_t)XWindow_minimumWidthChanged_signal;
    XWindow_emit(self, (size_t)XWindow_minimumWidthChanged_signal,
                 XVarList_Create(XVar(int, value)));
    return (void*)(size_t)XWindow_minimumWidthChanged_signal;
}

void* XWindow_minimumHeightChanged_signal(XWindow* self, int value)
{
    if (!self) return (void*)(size_t)XWindow_minimumHeightChanged_signal;
    XWindow_emit(self, (size_t)XWindow_minimumHeightChanged_signal,
                 XVarList_Create(XVar(int, value)));
    return (void*)(size_t)XWindow_minimumHeightChanged_signal;
}

void* XWindow_maximumWidthChanged_signal(XWindow* self, int value)
{
    if (!self) return (void*)(size_t)XWindow_maximumWidthChanged_signal;
    XWindow_emit(self, (size_t)XWindow_maximumWidthChanged_signal,
                 XVarList_Create(XVar(int, value)));
    return (void*)(size_t)XWindow_maximumWidthChanged_signal;
}

void* XWindow_maximumHeightChanged_signal(XWindow* self, int value)
{
    if (!self) return (void*)(size_t)XWindow_maximumHeightChanged_signal;
    XWindow_emit(self, (size_t)XWindow_maximumHeightChanged_signal,
                 XVarList_Create(XVar(int, value)));
    return (void*)(size_t)XWindow_maximumHeightChanged_signal;
}

void* XWindow_visibleChanged_signal(XWindow* self, bool visible)
{
    if (!self) return (void*)(size_t)XWindow_visibleChanged_signal;
    XWindow_emit(self, (size_t)XWindow_visibleChanged_signal,
                 XVarList_Create(XVar(bool, visible)));
    return (void*)(size_t)XWindow_visibleChanged_signal;
}

void* XWindow_visibilityChanged_signal(XWindow* self,
                                      XWindowVisibility visibility)
{
    if (!self) return (void*)(size_t)XWindow_visibilityChanged_signal;
    XWindow_emit(self, (size_t)XWindow_visibilityChanged_signal,
                 XVarList_Create(XVar(XWindowVisibility, visibility)));
    return (void*)(size_t)XWindow_visibilityChanged_signal;
}

void* XWindow_activeChanged_signal(XWindow* self)
{
    if (!self) return (void*)(size_t)XWindow_activeChanged_signal;
    XWindow_emit(self, (size_t)XWindow_activeChanged_signal, NULL);
    return (void*)(size_t)XWindow_activeChanged_signal;
}

void* XWindow_contentOrientationChanged_signal(XWindow* self,
                                             XScreenOrientation orientation)
{
    if (!self) return (void*)(size_t)XWindow_contentOrientationChanged_signal;
    XWindow_emit(self, (size_t)XWindow_contentOrientationChanged_signal,
                 XVarList_Create(XVar(XScreenOrientation, orientation)));
    return (void*)(size_t)XWindow_contentOrientationChanged_signal;
}

void* XWindow_contentRotationChanged_signal(XWindow* self, int degrees)
{
    if (!self) return (void*)(size_t)XWindow_contentRotationChanged_signal;
    XWindow_emit(self, (size_t)XWindow_contentRotationChanged_signal,
                 XVarList_Create(XVar(int, degrees)));
    return (void*)(size_t)XWindow_contentRotationChanged_signal;
}

void* XWindow_focusObjectChanged_signal(XWindow* self, XObject* object)
{
    if (!self) return (void*)(size_t)XWindow_focusObjectChanged_signal;
    XWindow_emit(self, (size_t)XWindow_focusObjectChanged_signal,
                 XVarList_Create(XVar(XObject*, object)));
    return (void*)(size_t)XWindow_focusObjectChanged_signal;
}

void* XWindow_opacityChanged_signal(XWindow* self, float opacity)
{
    if (!self) return (void*)(size_t)XWindow_opacityChanged_signal;
    XWindow_emit(self, (size_t)XWindow_opacityChanged_signal,
                 XVarList_Create(XVar(float, opacity)));
    return (void*)(size_t)XWindow_opacityChanged_signal;
}

void* XWindow_transientParentChanged_signal(XWindow* self,
                                           XWindow* transientParent)
{
    if (!self) return (void*)(size_t)XWindow_transientParentChanged_signal;
    XWindow_emit(self, (size_t)XWindow_transientParentChanged_signal,
                 XVarList_Create(XVar(XWindow*, transientParent)));
    return (void*)(size_t)XWindow_transientParentChanged_signal;
}

/* ==================== 事件分发（对标 QWindow::event） ==================== */

static bool VXWindow_event(XWindow* self, XEvent* event)
{
    if (!self || !event) return false;
    switch (event->m_type) {
    case XEVENT_TYPE_EXPOSE:
        XWindow_exposeEvent_base(self, event);
        XEvent_accept(event);
        break;
    case XEVENT_TYPE_RESIZE:
        XWindow_resizeEvent_base(self, event);
        break;
    case XEVENT_TYPE_PAINT:
        XWindow_paintEvent_base(self, event);
        break;
    case XEVENT_TYPE_MOVE:
        XWindow_moveEvent_base(self, event);
        break;
    case XEVENT_TYPE_FOCUS_IN:
        XWindow_focusInEvent_base(self, event);
        /* 根因修复（复扫 R-35）：窗口级 FocusIn 派发后本窗口即焦点
           窗口，激活标志在此联动并发射 activeChanged——此前该信号全库
           零生产发射、isActive 与真实焦点脱钩。事件先派发、标志后翻转，
           与 Qt processFocusWindowChanged 同序。 */
        if (self->m_data && !self->m_data->m_active) {
            self->m_data->m_active = true;
            XWindow_activeChanged_signal(self);
        }
        XEvent_accept(event);
        break;
    case XEVENT_TYPE_FOCUS_OUT:
        XWindow_focusOutEvent_base(self, event);
        if (self->m_data && self->m_data->m_active) {
            self->m_data->m_active = false;
            XWindow_activeChanged_signal(self);
        }
        XEvent_accept(event);
        break;
    case XEVENT_TYPE_SHOW:
        XWindow_showEvent_base(self, event);
        break;
    case XEVENT_TYPE_HIDE:
        XWindow_hideEvent_base(self, event);
        break;
    case XEVENT_TYPE_CLOSE:
        XWindow_closeEvent_base(self, event);
        break;
    case XEVENT_TYPE_KEY_PRESS:
        XWindow_keyPressEvent_base(self, event);
        break;
    case XEVENT_TYPE_KEY_RELEASE:
        XWindow_keyReleaseEvent_base(self, event);
        break;
    case XEVENT_TYPE_MOUSE_BUTTON_PRESS:
        XWindow_mousePressEvent_base(self, event);
        break;
    case XEVENT_TYPE_MOUSE_BUTTON_RELEASE:
        XWindow_mouseReleaseEvent_base(self, event);
        break;
    case XEVENT_TYPE_MOUSE_BUTTON_DBL_CLICK:
        XWindow_mouseDoubleClickEvent_base(self, event);
        break;
    case XEVENT_TYPE_MOUSE_MOVE:
        XWindow_mouseMoveEvent_base(self, event);
        break;
    case XEVENT_TYPE_WHEEL:
        XWindow_wheelEvent_base(self, event);
        break;
    case XEVENT_TYPE_ENTER:
        XWindow_enterEvent_base(self, event);
        XEvent_accept(event);
        break;
    case XEVENT_TYPE_LEAVE:
        XWindow_leaveEvent_base(self, event);
        XEvent_accept(event);
        break;
    case XEVENT_TYPE_TOUCH_BEGIN:
    case XEVENT_TYPE_TOUCH_UPDATE:
    case XEVENT_TYPE_TOUCH_END:
    case XEVENT_TYPE_TOUCH_CANCEL:
        XWindow_touchEvent_base(self, event);
        break;
    case XEVENT_TYPE_TABLET_MOVE:
    case XEVENT_TYPE_TABLET_PRESS:
    case XEVENT_TYPE_TABLET_RELEASE:
        XWindow_tabletEvent_base(self, event);
        break;
    case XEVENT_TYPE_INPUT_METHOD:
        /* 对标 Qt：输入法事件路由到当前焦点控件。 */
        {
            XWidget* focusTarget = XWidget_appFocusWidget();
            if (focusTarget) {
                XObject_event_base((XObject*)focusTarget, event);
                XEvent_accept(event);
                break;
            }
        }
        XWindow_inputMethodEvent_base(self, event);
        break;
    case XEVENT_TYPE_DRAG_ENTER:
        XWindow_dragEnterEvent_base(self, event);
        break;
    case XEVENT_TYPE_DRAG_MOVE:
        XWindow_dragMoveEvent_base(self, event);
        break;
    case XEVENT_TYPE_DRAG_LEAVE:
        XWindow_dragLeaveEvent_base(self, event);
        break;
    case XEVENT_TYPE_DROP:
        XWindow_dropEvent_base(self, event);
        break;
    default:
        /* 未识别事件回退 XObject 默认 Event 实现（返回 e->m_accepted）。 */
        return XClass_Parent(XObject, EXObject_Event,
                             bool(*)(XObject*, XEvent*))((XObject*)self, event);
    }
    return true;
}

/*
 * XWindow_event_base 继承自 XObject（对标 QObject::event），按文档约定在
 * XWindow.h 中直接宏复用：XWindow_event_base(self, event) 展开为
 * XObject_event_base((XObject*)(self), (event))，经虚表 EXObject_Event 槽位
 * 分派到 VXWindow_event（按事件类型分发到窗口事件虚函数）。
 */

#define XWINDOW_DEFINE_EVENT_BASE(Name, Type) \
    void XWindow_##Name##_base(XWindow* self, XEvent* event) \
    { \
        if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), "") || !event) return; \
        if (!XClassGetVirtualFunc(self, Type, bool)) return; \
        XClassGetVirtualFunc(self, Type, XWindowEventSlot)(self, event); \
    }

XWINDOW_DEFINE_EVENT_BASE(exposeEvent, EXWindow_ExposeEvent)
XWINDOW_DEFINE_EVENT_BASE(resizeEvent, EXWindow_ResizeEvent)
XWINDOW_DEFINE_EVENT_BASE(paintEvent, EXWindow_PaintEvent)
XWINDOW_DEFINE_EVENT_BASE(moveEvent, EXWindow_MoveEvent)
XWINDOW_DEFINE_EVENT_BASE(focusInEvent, EXWindow_FocusInEvent)
XWINDOW_DEFINE_EVENT_BASE(focusOutEvent, EXWindow_FocusOutEvent)
XWINDOW_DEFINE_EVENT_BASE(showEvent, EXWindow_ShowEvent)
XWINDOW_DEFINE_EVENT_BASE(hideEvent, EXWindow_HideEvent)
XWINDOW_DEFINE_EVENT_BASE(closeEvent, EXWindow_CloseEvent)
XWINDOW_DEFINE_EVENT_BASE(keyPressEvent, EXWindow_KeyPressEvent)
XWINDOW_DEFINE_EVENT_BASE(keyReleaseEvent, EXWindow_KeyReleaseEvent)
XWINDOW_DEFINE_EVENT_BASE(mousePressEvent, EXWindow_MousePressEvent)
XWINDOW_DEFINE_EVENT_BASE(mouseReleaseEvent, EXWindow_MouseReleaseEvent)
XWINDOW_DEFINE_EVENT_BASE(mouseDoubleClickEvent, EXWindow_MouseDoubleClickEvent)
XWINDOW_DEFINE_EVENT_BASE(mouseMoveEvent, EXWindow_MouseMoveEvent)
XWINDOW_DEFINE_EVENT_BASE(wheelEvent, EXWindow_WheelEvent)
XWINDOW_DEFINE_EVENT_BASE(touchEvent, EXWindow_TouchEvent)
XWINDOW_DEFINE_EVENT_BASE(inputMethodEvent, EXWindow_InputMethodEvent)
XWINDOW_DEFINE_EVENT_BASE(dragEnterEvent, EXWindow_DragEnterEvent)
XWINDOW_DEFINE_EVENT_BASE(dragMoveEvent, EXWindow_DragMoveEvent)
XWINDOW_DEFINE_EVENT_BASE(dragLeaveEvent, EXWindow_DragLeaveEvent)
XWINDOW_DEFINE_EVENT_BASE(dropEvent, EXWindow_DropEvent)
XWINDOW_DEFINE_EVENT_BASE(enterEvent, EXWindow_EnterEvent)
XWINDOW_DEFINE_EVENT_BASE(leaveEvent, EXWindow_LeaveEvent)
XWINDOW_DEFINE_EVENT_BASE(tabletEvent, EXWindow_TabletEvent)

bool XWindow_nativeEvent_base(XWindow* self, XEvent* event)
{
    if (ISNULL(self, "") || ISNULL(XClassGetVtable(self), "") || !event)
        return false;
    if (!XClassGetVirtualFunc(self, EXWindow_NativeEvent, bool))
        return false;
    return XClassGetVirtualFunc(self, EXWindow_NativeEvent,
                                bool(*)(XWindow*, XEvent*))(self, event);
}

#endif /* XWINDOW_ON */
