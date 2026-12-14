/******************************************************************************
 * @file       XOffscreenSurface.c
 * @brief      离屏表面类实现（对标 Qt 6.8 QOffscreenSurface 公共 API）。
 * @details    与同名头文件的公共 API 一一对应。字段存储 + isValid 标志：
 *             create() 置真、destroy() 置假；无真实离屏渲染。默认值与
 *             Qt 6.8.3 qoffscreensurface_p.h 对齐（surfaceType=OpenGL、
 *             size=(1,1)）。
 * @note       本文件不依赖任何平台 API。
 * @author     XinYueC 团队
 */

#if XGUI_ON

#include "XOffscreenSurface.h"
#include "XGuiConfig.h"
#include "XMemory.h"
#include "XGeometry.h"
#if XPLATFORMINTEGRATION_ON
#include "XPlatformGraphics.h"
#include "XGpuRenderBackend.h" /* GPU 按需启用：软件光栅下不建平台 GL 表面。 */
#endif

#if XWINDOW_ON && XSCREEN_ON && XSURFACEFORMAT_ON

/* ==================== 平台格式映射 ==================== */

#if XPLATFORMINTEGRATION_ON
/* 把平台层回读值映射为公共 XSurfaceFormat：只覆盖「已知」字段，其余保持
   XSurfaceFormat_create() 的 Qt 2.0 缺省（Qt 的 QSurfaceFormat 平台格式
   同样只填平台能报出来的项）。⚠ 枚举数值口径在两端逐值约定
   （平台头 XPlatformSurfaceFormat 注释 ↔ XSurfaceFormat 枚举）。 */
static XSurfaceFormat xoffscr_formatFromPlatform(
        const XPlatformSurfaceFormat* platform)
{
    XSurfaceFormat format = XSurfaceFormat_create();
    if (!platform) return format;
    if (platform->redBufferSize >= 0)
        XSurfaceFormat_setRedBufferSize(&format, platform->redBufferSize);
    if (platform->greenBufferSize >= 0)
        XSurfaceFormat_setGreenBufferSize(&format, platform->greenBufferSize);
    if (platform->blueBufferSize >= 0)
        XSurfaceFormat_setBlueBufferSize(&format, platform->blueBufferSize);
    if (platform->alphaBufferSize >= 0)
        XSurfaceFormat_setAlphaBufferSize(&format, platform->alphaBufferSize);
    if (platform->depthBufferSize >= 0)
        XSurfaceFormat_setDepthBufferSize(&format, platform->depthBufferSize);
    if (platform->stencilBufferSize >= 0)
        XSurfaceFormat_setStencilBufferSize(&format,
                                            platform->stencilBufferSize);
    if (platform->samples >= 0)
        XSurfaceFormat_setSamples(&format, platform->samples);
    if (platform->renderableType > 0) {
        XSurfaceFormat_setRenderableType(&format,
            (XSurfaceFormatRenderableType)platform->renderableType);
    }
    if (platform->majorVersion > 0) {
        XSurfaceFormat_setVersion(&format, platform->majorVersion,
                                  platform->minorVersion > 0 ?
                                  platform->minorVersion : 0);
    }
    if (platform->profile > 0)
        XSurfaceFormat_setProfile(&format,
            (XSurfaceFormatProfile)platform->profile);
    if (platform->swapBehavior > 0) {
        XSurfaceFormat_setSwapBehavior(&format,
            (XSurfaceFormatSwapBehavior)platform->swapBehavior);
    }
    return format;
}
#endif /* XPLATFORMINTEGRATION_ON */

/* 释放平台表面（自持）。m_platform 用 void* 存以保持公共头不反向依赖
   平台头（见头文件字段注释）。 */
static void xoffscr_releasePlatform(XOffscreenSurface* self)
{
    if (!self || !self->m_platform) return;
#if XPLATFORMINTEGRATION_ON
    XPlatformOffscreenSurface_destroy(
        (XPlatformOffscreenSurface*)self->m_platform);
#endif
    self->m_platform = NULL;
}

/* 申请平台表面（失败为 NULL，不报错：无显示/无 GL/裁剪构建是正常环境）。 */
static void* xoffscr_createPlatform(const XOffscreenSurface* self)
{
    if (!self) return NULL;
#if XPLATFORMINTEGRATION_ON
#if XGUI_ON && XGPU_ON
    /* [gate2 2026-12-11] 同上（XPlatformIntegration_createPlatformOffscreen
       Surface）：软件光栅下不初始化平台 GL 驱动。调用方
       XOffscreenSurface_createSurface 的「逻辑有效」语义不变——平台申请
       失败本就把 isValid 记 true（无 GL/无显示的裁剪环境同路）。 */
    if (!XGpuRenderBackend_requested()) return NULL;
#endif
    return (void*)XPlatformOffscreenSurface_create(
        self->m_size.width > 0 ? (uint32_t)self->m_size.width : 1u,
        self->m_size.height > 0 ? (uint32_t)self->m_size.height : 1u);
#else
    (void)self;
    return NULL;
#endif
}

/* ==================== 类与实例生命周期 ==================== */

/* 对标 QOffscreenSurface 析构：Qt 的 ~QOffscreenSurface() 调 destroy() ⇒
   平台表面随对象释放（qoffscreensurface.cpp:88-92）。m_platform 为对象
   自有资源，此处必须显式释放（框架无平台表面级联回收）。 */
static void VXOffscreenSurface_deinit(XOffscreenSurface* self)
{
    if (!self) return;
    xoffscr_releasePlatform(self);
    self->m_isValid = false;
    XClass_Deinit_Parent(XObject, (XObject*)self);
}

XVtable* XOffscreenSurface_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XOffscreenSurface)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXOffscreenSurface_deinit);
    return XVTABLE_DEFAULT;
}

void XOffscreenSurface_init(XOffscreenSurface* self)
{
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XObject_init((XObject*)self);
    XClassSetVtable(self, XOffscreenSurface);
    Set_Class_Memory(self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(self, false);
    /* 对标 QOffscreenSurfacePrivate 构造初始化表：requestedFormat 以
       QSurfaceFormat::defaultFormat() 播种（qoffscreensurface_p.h 构造函数
       `requestedFormat(QSurfaceFormat::defaultFormat())`；本机 Qt 6.8.3
       offscreen 探针实测：setDefaultFormat(depth16/red5/ver3.2) 后新建
       QOffscreenSurface 的 requestedFormat() == defaultFormat()）。
       注意与 XSurfaceFormat_create() 的区别：后者是值构造，恒出厂默认、
       显式不吃进程默认格式（XSurfaceFormat.c:55-66 注释）。 */
    self->m_format = XSurfaceFormat_defaultFormat();
    XSize_init(&self->m_size, 1, 1);
    /* 对标 QOffscreenSurface 构造（qoffscreensurface.cpp:78-82）：
     * `d->screen = targetScreen; if (!d->screen) d->screen =
     *  QGuiApplication::primaryScreen();` —— 构造即把屏幕记为主屏，
     *  screen() 因此恒非 NULL（无 GUI 应用时主屏为空，保持 NULL）。
     * 本机 Qt 6.8.0 实测：`surface.screen() == app.primaryScreen()`。 */
    self->m_screen = XScreen_primaryScreen();
    self->m_isValid = false;
}

XOffscreenSurface* XOffscreenSurface_create_ex(XMemoryType memory)
{
    XOffscreenSurface* self =
        (XOffscreenSurface*)XMemory_malloc(sizeof(*self), memory);
    if (!self) return NULL;
    XOffscreenSurface_init(self);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

/* ==================== 实例属性 ==================== */

void XOffscreenSurface_setFormat(XOffscreenSurface* self, XSurfaceFormat format)
{ if (self) self->m_format = format; }

XSurfaceFormat XOffscreenSurface_format(const XOffscreenSurface* self)
{
    /* Qt 6.8 format() 三分支（qoffscreensurface.cpp format()）：
     *   if (platformOffscreenSurface) return platform->format();
     *   if (offscreenWindow)          return window->format();
     *   return d->requestedFormat;
     * 本框架无离屏窗口 ⇒ 只可能走①或③：
     *   ① createSurface() 拿到平台表面 ⇒ 返回**平台实际格式**（Driver 在
     *      创建期从 EGL/GLX/WGL 已选配置回读；可能不同于请求值，例如
     *      请求 depth=24 而实测配置 depth=0）；
     *   ③ 无平台表面（无显示/无 GL/裁剪构建）⇒ 回落 requestedFormat
     *      —— 与 Qt「平台表面创建失败时走第三分支」同口径。 */
    if (!self) return XSurfaceFormat_create();
#if XPLATFORMINTEGRATION_ON
    if (self->m_platform) {
        XPlatformSurfaceFormat platform;
        if (XPlatformOffscreenSurface_format(
                (const XPlatformOffscreenSurface*)self->m_platform,
                &platform))
            return xoffscr_formatFromPlatform(&platform);
    }
#endif
    return self->m_format;
}

XSurfaceFormat XOffscreenSurface_requestedFormat(
    const XOffscreenSurface* self)
{
    /* 对标 qoffscreensurface.cpp:207-211：返回 setFormat 设置的值。 */
    return self ? self->m_format : XSurfaceFormat_create();
}

XSize XOffscreenSurface_size(const XOffscreenSurface* self)
{
    XSize size;
    if (self) return self->m_size;
    XSize_init(&size, 1, 1);
    return size;
}

void XOffscreenSurface_setScreen(XOffscreenSurface* self, XScreen* screen)
{
    XScreen* target;
    XScreen* previous;
    XVarList* args;
    bool wasCreated;
    if (!self) return;
    /* 对标 qoffscreensurface.cpp:259-262：传 NULL 回落主屏。 */
    target = screen ? screen : XScreen_primaryScreen();
    previous = self->m_screen;
    if (target == previous) return; /* 同屏幂等：Qt 不发射 screenChanged */
    /* 对标 qoffscreensurface.cpp:264-277：已创建时 destroy → 记新屏 →
       create 重建平台表面（屏幕可能决定平台格式/上下文配置）。 */
    wasCreated = self->m_isValid != 0;
    if (wasCreated) XOffscreenSurface_destroy(self);
    self->m_screen = target;
    if (wasCreated) XOffscreenSurface_createSurface(self);
    /* 对标 qoffscreensurface.cpp:276 `emit screenChanged(newScreen)`。
     * XVar 宏对表达式取址 ⇒ 载荷先落局部再取址。 */
    if (((XObject*)self)->m_signalSlot) {
        args = XVarList_Create(XVar(XScreen*, target));
        if (args) {
            XObject_emitSignal((XObject*)self,
                               (size_t)XOffscreenSurface_screenChanged_signal,
                               args, NULL, NULL, XEVENT_PRIORITY_NORMAL);
        }
    }
}

XScreen* XOffscreenSurface_screen(const XOffscreenSurface* self)
{
    /* 对标 Qt：构造已记主屏，运行期不会为空（除非无主屏）。 */
    return self ? self->m_screen : NULL;
}

void XOffscreenSurface_createSurface(XOffscreenSurface* self)
{
    if (!self) return;
    /* Qt create() 幂等：已有平台表面直接返回（qoffscreensurface.cpp 的
       `if (d->platformOffscreenSurface) return;`）。重复创建只在 destroy/
       setScreen 之后发生（setScreen 内部先 destroy 再 create）。 */
    if (self->m_platform) {
        self->m_isValid = true;
        return;
    }
    self->m_platform = xoffscr_createPlatform(self);
    /* 本框架保留「逻辑有效」语义：平台申请失败不把 isValid 打成 false
       （无 GL/无显示的裁剪环境下 create 仍算成功，format 走请求格式分支）。
       与 Qt 的 isValid=平台表面有效的差异不在 format() 条目内，另行登记。 */
    self->m_isValid = true;
}

void XOffscreenSurface_destroy(XOffscreenSurface* self)
{
    if (!self) return;
    xoffscr_releasePlatform(self);
    self->m_isValid = false;
}

bool XOffscreenSurface_isValid(const XOffscreenSurface* self)
{ return self ? self->m_isValid : false; }

XWindowSurfaceType XOffscreenSurface_surfaceType(const XOffscreenSurface* self)
{
    (void)self;
    /* Qt 6.8 QOffscreenSurfacePrivate 默认 OpenGLSurface。 */
    return XWindowSurface_OpenGL;
}

/* ==================== 信号 ==================== */

void* XOffscreenSurface_screenChanged_signal(XOffscreenSurface* self,
                                             XScreen* screen)
{
    XVarList* args;
    XScreen* payload;
    (void)screen;
    if (self && ((XObject*)self)->m_signalSlot) {
        /* XVar 宏对表达式取址：载荷先落局部。 */
        payload = screen;
        args = XVarList_Create(XVar(XScreen*, payload));
        if (args) {
            XObject_emitSignal((XObject*)self,
                               (size_t)XOffscreenSurface_screenChanged_signal,
                               args, NULL, NULL, XEVENT_PRIORITY_NORMAL);
        }
    }
    return (void*)(size_t)XOffscreenSurface_screenChanged_signal;
}

#endif /* XWINDOW_ON && XSCREEN_ON && XSURFACEFORMAT_ON */

#endif /* XGUI_ON */
