/****************************************************************************
 * @file       XPlatformGraphics_posix.c
 * @brief      Linux GLX 与 Vulkan 平台图形后端。
 * @details    所有系统图形 API 仅位于本文件。公共 Src 层只通过
 *             XPlatformGraphicsDriver_* 的不透明状态调用这里的实现。
 ****************************************************************************/
#include "XPlatformGraphics.h"

#if XPLATFORMINTEGRATION_ON && defined(__linux__) && \
    (defined(XINYUE_C_HAS_OPENGL) || defined(XINYUE_C_HAS_VULKAN))

#include "XPlatformNativeWindow.h"
#include "XPlatformGraphicsBackend.h"
#include "XWindow.h"
#include "XMemory.h"
#include "XSystem.h"
#include <string.h>

#if defined(XINYUE_C_HAS_OPENGL) && defined(XINYUE_C_HAS_X11)
/* 与 XGui 公共类型重名的 Xlib 声明仅在 Drive 内做局部改名
 * （XGuiOrientation 见 XPlatformNativeWindow_posix.c 同段注释：P1-08 把
 * 框架方向枚举上移到 XGuiConfig.h 后与 Xlib 的 Intl 枚举同名）。 */
#undef XFree
#define XImage X11_XImage
#define XPoint X11_XPoint
#define XEvent X11_XEvent
#define XColor X11_XColor
#define XKeyEvent X11_XKeyEvent
#define XExposeEvent X11_XExposeEvent
#define XGuiOrientation X11_XGuiOrientation
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <GL/glx.h>
#undef XImage
#undef XPoint
#undef XEvent
#undef XColor
#undef XKeyEvent
#undef XExposeEvent
#undef XGuiOrientation
#define XFree XMemory_free

typedef struct XPosixOpenGLState
{
    XPlatformGlStateHead m_head; /**< 公共首部（display + backend tag）。 */
    GLXContext m_context;
    GLXDrawable m_drawable;
} XPosixOpenGLState;

typedef struct XPosixOffscreenState
{
    XPlatformGlStateHead m_head; /**< 公共首部（display + backend tag）。 */
    GLXPbuffer m_pbuffer;
    GLXContext m_context;
} XPosixOffscreenState;

static void xpgraphics_xFree(void* pointer)
{
    if (!pointer) return;
#undef XFree
    XFree(pointer);
#define XFree XMemory_free
}

bool xpgraphics_glx_openGLAvailable(void)
{
    XPlatformNativeWindowConnectionType type;
    Display* display;
    int major = 0;
    int minor = 0;
    display = (Display*)XPlatformNativeWindow_nativeConnection(&type);
    return display && type == XPlatformNativeWindowConnection_X11 &&
           glXQueryVersion(display, &major, &minor) &&
           (major > 1 || (major == 1 && minor >= 2));
}

bool xpgraphics_glx_createOpenGL(XWindow* window, void** nativeState)
{
    XPlatformNativeWindowConnectionType type;
    XPosixOpenGLState* state;
    Display* display;
    Window drawable;
    XWindowAttributes attributes;
    XVisualInfo templateInfo;
    XVisualInfo* visualInfo;
    int count = 0;
    if (nativeState) *nativeState = NULL;
    if (!window || !nativeState) return false;
    display = (Display*)XPlatformNativeWindow_nativeConnection(&type);
    drawable = (Window)XWindow_winId(window);
    if (!display || type != XPlatformNativeWindowConnection_X11 || !drawable)
        return false;
    if (!XGetWindowAttributes(display, drawable, &attributes)) return false;
    XMemset(&templateInfo, 0, sizeof(templateInfo));
    templateInfo.visualid = XVisualIDFromVisual(attributes.visual);
    visualInfo = XGetVisualInfo(display, VisualIDMask, &templateInfo, &count);
    if (!visualInfo || count < 1) {
        xpgraphics_xFree(visualInfo);
        return false;
    }
    state = (XPosixOpenGLState*)XMalloc_System(sizeof(*state));
    if (!state) {
        xpgraphics_xFree(visualInfo);
        return false;
    }
    XMemset(state, 0, sizeof(*state));
    state->m_head.m_display = display;
    state->m_head.m_backendTag = XPLATFORM_GL_BACKEND_TAG_GLX;
    state->m_drawable = drawable;
    state->m_context = glXCreateContext(display, visualInfo, NULL, True);
    xpgraphics_xFree(visualInfo);
    if (!state->m_context) {
        XFree_System(state);
        return false;
    }
    *nativeState = state;
    return true;
}

void xpgraphics_glx_destroyOpenGL(void* nativeState)
{
    XPosixOpenGLState* state = (XPosixOpenGLState*)nativeState;
    if (!state) return;
    if (state->m_head.m_display && state->m_context)
        glXDestroyContext(state->m_head.m_display, state->m_context);
    XFree_System(state);
}

bool xpgraphics_glx_makeCurrentOpenGL(void* nativeState)
{
    XPosixOpenGLState* state = (XPosixOpenGLState*)nativeState;
    return state && state->m_head.m_display && state->m_context && state->m_drawable &&
           glXMakeCurrent(state->m_head.m_display, state->m_drawable, state->m_context);
}

void xpgraphics_glx_doneCurrentOpenGL(void* nativeState)
{
    XPosixOpenGLState* state = (XPosixOpenGLState*)nativeState;
    if (state && state->m_head.m_display)
        (void)glXMakeCurrent(state->m_head.m_display, None, NULL);
}

bool xpgraphics_glx_swapBuffersOpenGL(void* nativeState)
{
    XPosixOpenGLState* state = (XPosixOpenGLState*)nativeState;
    if (!state || !state->m_head.m_display || !state->m_drawable) return false;
    glXSwapBuffers(state->m_head.m_display, state->m_drawable);
    XFlush(state->m_head.m_display);
    return true;
}

void* xpgraphics_glx_openGLProcAddress(void* nativeState,
                                                 const char* name)
{
    (void)nativeState;
    return name ? (void*)glXGetProcAddressARB((const GLubyte*)name) : NULL;
}
#else
bool xpgraphics_glx_openGLAvailable(void) { return false; }
bool xpgraphics_glx_createOpenGL(XWindow* window, void** nativeState)
{ (void)window; if (nativeState) *nativeState = NULL; return false; }
void xpgraphics_glx_destroyOpenGL(void* nativeState) { (void)nativeState; }
bool xpgraphics_glx_makeCurrentOpenGL(void* nativeState)
{ (void)nativeState; return false; }
void xpgraphics_glx_doneCurrentOpenGL(void* nativeState) { (void)nativeState; }
bool xpgraphics_glx_swapBuffersOpenGL(void* nativeState)
{ (void)nativeState; return false; }
void* xpgraphics_glx_openGLProcAddress(void* nativeState, const char* name)
{ (void)nativeState; (void)name; return NULL; }
#endif

#if defined(XINYUE_C_HAS_OPENGL) && defined(XINYUE_C_HAS_X11)
/* 从已选 FBConfig 回读平台实际格式（QPlatformOffscreenSurface::format 的
   GLX 等价物）。glXGetFBConfigAttrib 成功返回 0 ⇒ 失败统一置「未知」。 */
static int xpgraphics_glx_configAttrib(Display* display, GLXFBConfig config,
                                       int attribute)
{
    int value = 0;
    if (glXGetFBConfigAttrib(display, config, attribute, &value) != 0) return -1;
    return value;
}

static void xpgraphics_glx_fillFormat(Display* display, GLXFBConfig config,
                                      XPlatformSurfaceFormat* outFormat)
{
    int renderType = 0;
    int sampleBuffers = -1;
    int doubleBuffer = -1;
    if (!outFormat) return;
    XPlatformSurfaceFormat_init(outFormat);
    outFormat->redBufferSize =
        xpgraphics_glx_configAttrib(display, config, GLX_RED_SIZE);
    outFormat->greenBufferSize =
        xpgraphics_glx_configAttrib(display, config, GLX_GREEN_SIZE);
    outFormat->blueBufferSize =
        xpgraphics_glx_configAttrib(display, config, GLX_BLUE_SIZE);
    outFormat->alphaBufferSize =
        xpgraphics_glx_configAttrib(display, config, GLX_ALPHA_SIZE);
    outFormat->depthBufferSize =
        xpgraphics_glx_configAttrib(display, config, GLX_DEPTH_SIZE);
    outFormat->stencilBufferSize =
        xpgraphics_glx_configAttrib(display, config, GLX_STENCIL_SIZE);
    sampleBuffers = xpgraphics_glx_configAttrib(display, config,
                                                GLX_SAMPLE_BUFFERS);
    outFormat->samples = sampleBuffers > 0 ?
        xpgraphics_glx_configAttrib(display, config, GLX_SAMPLES) : 0;
    renderType = xpgraphics_glx_configAttrib(display, config, GLX_RENDER_TYPE);
    /* GLX_RGBA_BIT（0x1）→ OpenGL；无 GL 渲染类型则保持未知。 */
    outFormat->renderableType = (renderType & 0x1) ? 1 : 0;
    doubleBuffer = xpgraphics_glx_configAttrib(display, config,
                                               GLX_DOUBLEBUFFER);
    outFormat->swapBehavior = doubleBuffer > 0 ? 2 :
                              (doubleBuffer == 0 ? 1 : 0);
    /* 版本经 glXCreateNewContext 由驱动决定，不去 makeCurrent 探（避免
       在 create 期切换调用方上下文）⇒ 保持 0=未知。 */
}

bool xpgraphics_glx_createOffscreen(uint32_t width, uint32_t height,
                                             void** nativeState,
                                             XPlatformSurfaceFormat* outFormat)
{
    XPlatformNativeWindowConnectionType type;
    Display* display;
    GLXFBConfig* configs;
    GLXFBConfig config = NULL;
    GLXContext context = NULL;
    GLXPbuffer pbuffer = 0;
    XPosixOffscreenState* state;
    int count = 0;
    int attributes[] = { GLX_DRAWABLE_TYPE, GLX_PBUFFER_BIT,
                         GLX_RENDER_TYPE, GLX_RGBA_BIT,
                         GLX_RED_SIZE, 8, GLX_GREEN_SIZE, 8,
                         GLX_BLUE_SIZE, 8, GLX_ALPHA_SIZE, 8,
                         None };
    int pbufferAttributes[] = { GLX_PBUFFER_WIDTH, (int)(width ? width : 1),
                                GLX_PBUFFER_HEIGHT, (int)(height ? height : 1),
                                None };
    if (nativeState) *nativeState = NULL;
    XPlatformSurfaceFormat_init(outFormat);
    display = (Display*)XPlatformNativeWindow_nativeConnection(&type);
    if (!nativeState || !display || type != XPlatformNativeWindowConnection_X11)
        return false;
    configs = glXChooseFBConfig(display, DefaultScreen(display), attributes,
                                &count);
    if (!configs || count < 1) {
        if (configs) xpgraphics_xFree(configs);
        return false;
    }
    config = configs[0];
    xpgraphics_glx_fillFormat(display, config, outFormat);
    pbuffer = glXCreatePbuffer(display, config, pbufferAttributes);
    if (pbuffer) {
        context = glXCreateNewContext(display, config, GLX_RGBA_TYPE, NULL, True);
    }
    xpgraphics_xFree(configs);
    if (!pbuffer || !context) {
        if (context) glXDestroyContext(display, context);
        if (pbuffer) glXDestroyPbuffer(display, pbuffer);
        XPlatformSurfaceFormat_init(outFormat);
        return false;
    }
    state = (XPosixOffscreenState*)XMalloc_System(sizeof(*state));
    if (!state) {
        glXDestroyContext(display, context);
        glXDestroyPbuffer(display, pbuffer);
        XPlatformSurfaceFormat_init(outFormat);
        return false;
    }
    XMemset(state, 0, sizeof(*state));
    state->m_head.m_display = display;
    state->m_head.m_backendTag = XPLATFORM_GL_BACKEND_TAG_GLX;
    state->m_pbuffer = pbuffer;
    state->m_context = context;
    *nativeState = state;
    return true;
}

void xpgraphics_glx_destroyOffscreen(void* nativeState)
{
    XPosixOffscreenState* state = (XPosixOffscreenState*)nativeState;
    if (!state) return;
    if (state->m_head.m_display && state->m_context) {
        if (glXGetCurrentContext() == state->m_context)
            (void)glXMakeCurrent(state->m_head.m_display, None, NULL);
        glXDestroyContext(state->m_head.m_display, state->m_context);
    }
    if (state->m_head.m_display && state->m_pbuffer)
        glXDestroyPbuffer(state->m_head.m_display, state->m_pbuffer);
    XFree_System(state);
}

bool xpgraphics_glx_makeCurrentOffscreen(void* nativeState)
{
    XPosixOffscreenState* state = (XPosixOffscreenState*)nativeState;
    return state && state->m_head.m_display && state->m_pbuffer && state->m_context &&
           glXMakeCurrent(state->m_head.m_display, state->m_pbuffer, state->m_context);
}

void xpgraphics_glx_doneCurrentOffscreen(void* nativeState)
{
    XPosixOffscreenState* state = (XPosixOffscreenState*)nativeState;
    if (state && state->m_head.m_display)
        (void)glXMakeCurrent(state->m_head.m_display, None, NULL);
}
#else
bool xpgraphics_glx_createOffscreen(uint32_t width, uint32_t height,
                                             void** nativeState,
                                             XPlatformSurfaceFormat* outFormat)
{
    (void)width; (void)height;
    if (nativeState) *nativeState = NULL;
    XPlatformSurfaceFormat_init(outFormat);
    return false;
}
void xpgraphics_glx_destroyOffscreen(void* nativeState) { (void)nativeState; }
bool xpgraphics_glx_makeCurrentOffscreen(void* nativeState)
{ (void)nativeState; return false; }
void xpgraphics_glx_doneCurrentOffscreen(void* nativeState) { (void)nativeState; }
#endif

/* ==================== GLX / EGL 后端分派 ==================== */

/**
 * @brief 是否选用 EGL 后端（运行期开关）。
 * @details XGUI_GL_BACKEND=egl|glx 显式指定；未指定时 EGL 优先
 *          （EGL 能拿到厂商 GPU 驱动；GLX 在只提供 EGL/GLES 的 BSP 上
 *          静默回退软件光栅）。首次解析后缓存。
 */
bool xpgraphics_useEgl(void)
{
    static int s_resolved = 0;
    static bool s_useEgl = false;
    if (!s_resolved) {
        const char* mode = XSystem_environment("XGUI_GL_BACKEND");
        s_resolved = 1;
        if (mode && *mode) {
            if (strcmp(mode, "glx") == 0 || strcmp(mode, "GLX") == 0) {
                s_useEgl = false;
            } else {
                s_useEgl = true;
            }
        } else {
#if defined(XINYUE_C_HAS_EGL)
            s_useEgl = true;
#else
            s_useEgl = false;
#endif
        }
    }
    return s_useEgl;
}

/** @brief 取出原生状态的 backend 标签（分派用）。 */
static uint32_t xpgraphics_stateTag(const void* nativeState)
{
    const XPlatformGlStateHead* head = (const XPlatformGlStateHead*)nativeState;
    return head ? head->m_backendTag : 0u;
}

bool XPlatformGraphicsDriver_openGLAvailable(void)
{
#if defined(XINYUE_C_HAS_EGL)
    if (xpgraphics_useEgl())
        return xpgraphics_egl_openGLAvailable();
#endif
    return xpgraphics_glx_openGLAvailable();
}

bool XPlatformGraphicsDriver_createOpenGL(XWindow* window, void** nativeState)
{
#if defined(XINYUE_C_HAS_EGL)
    if (xpgraphics_useEgl())
        return xpgraphics_egl_createOpenGL(window, nativeState);
#endif
    return xpgraphics_glx_createOpenGL(window, nativeState);
}

void XPlatformGraphicsDriver_destroyOpenGL(void* nativeState)
{
    if (!nativeState) return;
    if (xpgraphics_stateTag(nativeState) == XPLATFORM_GL_BACKEND_TAG_EGL) {
#if defined(XINYUE_C_HAS_EGL)
        xpgraphics_egl_destroyOpenGL(nativeState);
        return;
#endif
    }
    xpgraphics_glx_destroyOpenGL(nativeState);
}

bool XPlatformGraphicsDriver_makeCurrentOpenGL(void* nativeState)
{
    if (!nativeState) return false;
    if (xpgraphics_stateTag(nativeState) == XPLATFORM_GL_BACKEND_TAG_EGL) {
#if defined(XINYUE_C_HAS_EGL)
        return xpgraphics_egl_makeCurrentOpenGL(nativeState);
#else
        return false;
#endif
    }
    return xpgraphics_glx_makeCurrentOpenGL(nativeState);
}

void XPlatformGraphicsDriver_doneCurrentOpenGL(void* nativeState)
{
    if (!nativeState) return;
    if (xpgraphics_stateTag(nativeState) == XPLATFORM_GL_BACKEND_TAG_EGL) {
#if defined(XINYUE_C_HAS_EGL)
        xpgraphics_egl_doneCurrentOpenGL(nativeState);
        return;
#endif
    }
    xpgraphics_glx_doneCurrentOpenGL(nativeState);
}

bool XPlatformGraphicsDriver_swapBuffersOpenGL(void* nativeState)
{
    if (!nativeState) return false;
    if (xpgraphics_stateTag(nativeState) == XPLATFORM_GL_BACKEND_TAG_EGL) {
#if defined(XINYUE_C_HAS_EGL)
        return xpgraphics_egl_swapBuffersOpenGL(nativeState);
#else
        return false;
#endif
    }
    return xpgraphics_glx_swapBuffersOpenGL(nativeState);
}

void* XPlatformGraphicsDriver_openGLProcAddress(void* nativeState,
                                                 const char* name)
{
    if (!nativeState) return NULL;
    if (xpgraphics_stateTag(nativeState) == XPLATFORM_GL_BACKEND_TAG_EGL) {
#if defined(XINYUE_C_HAS_EGL)
        return xpgraphics_egl_openGLProcAddress(nativeState, name);
#else
        return NULL;
#endif
    }
    return xpgraphics_glx_openGLProcAddress(nativeState, name);
}

bool XPlatformGraphicsDriver_createOffscreen(uint32_t width, uint32_t height,
                                             void** nativeState,
                                             XPlatformSurfaceFormat* outFormat)
{
    XPlatformSurfaceFormat_init(outFormat);
#if defined(XINYUE_C_HAS_EGL)
    if (xpgraphics_useEgl())
        return xpgraphics_egl_createOffscreen(width, height, nativeState,
                                              outFormat);
#endif
    return xpgraphics_glx_createOffscreen(width, height, nativeState, outFormat);
}

void XPlatformGraphicsDriver_destroyOffscreen(void* nativeState)
{
    if (!nativeState) return;
    if (xpgraphics_stateTag(nativeState) == XPLATFORM_GL_BACKEND_TAG_EGL) {
#if defined(XINYUE_C_HAS_EGL)
        xpgraphics_egl_destroyOffscreen(nativeState);
        return;
#endif
    }
    xpgraphics_glx_destroyOffscreen(nativeState);
}

bool XPlatformGraphicsDriver_makeCurrentOffscreen(void* nativeState)
{
    if (!nativeState) return false;
    if (xpgraphics_stateTag(nativeState) == XPLATFORM_GL_BACKEND_TAG_EGL) {
#if defined(XINYUE_C_HAS_EGL)
        return xpgraphics_egl_makeCurrentOffscreen(nativeState);
#else
        return false;
#endif
    }
    return xpgraphics_glx_makeCurrentOffscreen(nativeState);
}

void XPlatformGraphicsDriver_doneCurrentOffscreen(void* nativeState)
{
    if (!nativeState) return;
    if (xpgraphics_stateTag(nativeState) == XPLATFORM_GL_BACKEND_TAG_EGL) {
#if defined(XINYUE_C_HAS_EGL)
        xpgraphics_egl_doneCurrentOffscreen(nativeState);
        return;
#endif
    }
    xpgraphics_glx_doneCurrentOffscreen(nativeState);
}

#if defined(XINYUE_C_HAS_VULKAN)
/* 窗口表面实现需要 Xlib 平台扩展：vulkan_xlib.h 会拉入 Xlib.h，Xlib
   与公共类型重名的声明沿用 Drive 局部改名约定（用后即 undef；
   XGuiOrientation 同前段）。 */
#define VK_USE_PLATFORM_XLIB_KHR
#undef XFree
#define XImage X11_XImage
#define XPoint X11_XPoint
#define XEvent X11_XEvent
#define XColor X11_XColor
#define XKeyEvent X11_XKeyEvent
#define XExposeEvent X11_XExposeEvent
#define XGuiOrientation X11_XGuiOrientation
#include <vulkan/vulkan.h>
#include <X11/Xlib.h>
#undef XImage
#undef XPoint
#undef XEvent
#undef XColor
#undef XKeyEvent
#undef XExposeEvent
#undef XGuiOrientation
#define XFree XMemory_free

typedef struct XPosixVulkanState
{
    VkInstance m_instance;
} XPosixVulkanState;

bool XPlatformGraphicsDriver_vulkanWindowSurfaceExtensions(
        const char* const** outNames, uint32_t* outCount)
{
    /* X11 窗口表面：VK_KHR_surface 基础扩展 + Xlib 平台扩展。 */
    static const char* const xlibSurfaceExtensions[] = {
        "VK_KHR_surface", "VK_KHR_xlib_surface"
    };
    if (!outNames || !outCount) return false;
    *outNames = xlibSurfaceExtensions;
    *outCount = (uint32_t)(sizeof(xlibSurfaceExtensions) /
                           sizeof(xlibSurfaceExtensions[0]));
    return true;
}

bool XPlatformGraphicsDriver_createVulkanWindowSurface(void* instance,
                                                       XWindow* window,
                                                       void** outSurface)
{
    VkXlibSurfaceCreateInfoKHR createInfo;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    XPlatformNativeWindowConnectionType connectionType;
    Display* display;
    if (!instance || !window || !outSurface) return false;
    *outSurface = NULL;
    display = (Display*)XPlatformNativeWindow_nativeConnection(&connectionType);
    if (!display || connectionType != XPlatformNativeWindowConnection_X11 ||
        !XWindow_winId(window))
        return false;
    XMemset(&createInfo, 0, sizeof(createInfo));
    createInfo.sType = VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR;
    createInfo.dpy = display;
    createInfo.window = (Window)XWindow_winId(window);
    if (vkCreateXlibSurfaceKHR((VkInstance)instance, &createInfo, NULL,
                               &surface) != VK_SUCCESS)
        return false;
    *outSurface = (void*)surface;
    return true;
}

bool XPlatformGraphicsDriver_windowOnVirtualDisplay(XWindow* window)
{
    /* [2026-12-08 拖动黑闪] X11 板端无间接显示驱动概念：物理显示器直连
       （EGL/原生 X），恒 false。远端 X (Xrdp) 如需同款稳健通道在此扩展。 */
    (void)window;
    return false;
}

void XPlatformGraphicsDriver_destroyVulkanWindowSurface(void* instance,
                                                        void* surface)
{
    if (!instance || !surface) return;
    vkDestroySurfaceKHR((VkInstance)instance, (VkSurfaceKHR)surface, NULL);
}

bool XPlatformGraphicsDriver_vulkanAvailable(void)
{
    uint32_t version = VK_API_VERSION_1_0;
    PFN_vkEnumerateInstanceVersion enumerateVersion =
        (PFN_vkEnumerateInstanceVersion)vkGetInstanceProcAddr(
            VK_NULL_HANDLE, "vkEnumerateInstanceVersion");
    if (enumerateVersion) (void)enumerateVersion(&version);
    return version >= VK_API_VERSION_1_0;
}

bool XPlatformGraphicsDriver_createVulkan(void** nativeState,
                                          uint32_t* physicalDeviceCount,
                                          uint32_t* apiVersion)
{
    VkApplicationInfo applicationInfo;
    VkInstanceCreateInfo createInfo;
    XPosixVulkanState* state;
    VkResult result;
    uint32_t count = 0;
    uint32_t version = VK_API_VERSION_1_0;
    PFN_vkEnumerateInstanceVersion enumerateVersion;
    if (nativeState) *nativeState = NULL;
    if (physicalDeviceCount) *physicalDeviceCount = 0;
    if (apiVersion) *apiVersion = 0;
    if (!nativeState) return false;
    enumerateVersion = (PFN_vkEnumerateInstanceVersion)vkGetInstanceProcAddr(
        VK_NULL_HANDLE, "vkEnumerateInstanceVersion");
    if (enumerateVersion) (void)enumerateVersion(&version);
    XMemset(&applicationInfo, 0, sizeof(applicationInfo));
    applicationInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    applicationInfo.pApplicationName = "XinYueC";
    applicationInfo.applicationVersion = 1;
    applicationInfo.pEngineName = "XinYueC";
    applicationInfo.engineVersion = 1;
    applicationInfo.apiVersion = version;
    XMemset(&createInfo, 0, sizeof(createInfo));
    createInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    createInfo.pApplicationInfo = &applicationInfo;
    state = (XPosixVulkanState*)XMalloc_System(sizeof(*state));
    if (!state) return false;
    XMemset(state, 0, sizeof(*state));
    result = vkCreateInstance(&createInfo, NULL, &state->m_instance);
    if (result != VK_SUCCESS) {
        XFree_System(state);
        return false;
    }
    result = vkEnumeratePhysicalDevices(state->m_instance, &count, NULL);
    if (result != VK_SUCCESS && result != VK_INCOMPLETE) count = 0;
    *nativeState = state;
    if (physicalDeviceCount) *physicalDeviceCount = count;
    if (apiVersion) *apiVersion = version;
    return true;
}

void XPlatformGraphicsDriver_destroyVulkan(void* nativeState)
{
    XPosixVulkanState* state = (XPosixVulkanState*)nativeState;
    if (!state) return;
    if (state->m_instance) vkDestroyInstance(state->m_instance, NULL);
    XFree_System(state);
}
#else
bool XPlatformGraphicsDriver_vulkanAvailable(void) { return false; }
bool XPlatformGraphicsDriver_vulkanWindowSurfaceExtensions(
        const char* const** outNames, uint32_t* outCount)
{
    if (outNames) *outNames = NULL;
    if (outCount) *outCount = 0;
    return false;
}
bool XPlatformGraphicsDriver_createVulkanWindowSurface(void* instance,
                                                       XWindow* window,
                                                       void** outSurface)
{
    (void)instance; (void)window;
    if (outSurface) *outSurface = NULL;
    return false;
}

bool XPlatformGraphicsDriver_windowOnVirtualDisplay(XWindow* window)
{
    (void)window;
    return false;
}
void XPlatformGraphicsDriver_destroyVulkanWindowSurface(void* instance,
                                                        void* surface)
{ (void)instance; (void)surface; }
bool XPlatformGraphicsDriver_createVulkan(void** nativeState,
                                          uint32_t* physicalDeviceCount,
                                          uint32_t* apiVersion)
{
    if (nativeState) *nativeState = NULL;
    if (physicalDeviceCount) *physicalDeviceCount = 0;
    if (apiVersion) *apiVersion = 0;
    return false;
}
void XPlatformGraphicsDriver_destroyVulkan(void* nativeState) { (void)nativeState; }
#endif

#endif /* XPLATFORMINTEGRATION_ON && Linux graphics */
