/****************************************************************************
 * @file       XPlatformGraphics_win32.c
 * @brief      Windows WGL 与 Vulkan 平台图形后端。
 ****************************************************************************/
#include "XPlatformGraphics.h"

#if XPLATFORMINTEGRATION_ON && defined(_WIN32)

#include "XWindow.h"
#include "XPlatformNativeWindow.h"
#include "XMemory.h"
#include <windows.h>
#include <GL/gl.h>
#include <stdint.h>
#include <string.h>

typedef struct XWin32OpenGLState
{
    HWND m_window;
    HDC m_dc;
    HGLRC m_context;
} XWin32OpenGLState;

#if defined(XINYUE_C_HAS_VULKAN)
#include <vulkan/vulkan.h>

typedef struct XWin32VulkanState
{
    VkInstance m_instance;
} XWin32VulkanState;
#endif /* XINYUE_C_HAS_VULKAN */

typedef struct XWin32OffscreenState
{
    HWND m_window;
    HDC m_dc;
    HGLRC m_context;
} XWin32OffscreenState;

bool XPlatformGraphicsDriver_openGLAvailable(void)
{
    return GetModuleHandleW(L"opengl32.dll") != NULL ||
           LoadLibraryW(L"opengl32.dll") != NULL;
}

bool XPlatformGraphicsDriver_createOpenGL(XWindow* window, void** nativeState)
{
    XWin32OpenGLState* state;
    PIXELFORMATDESCRIPTOR descriptor;
    int format;
    if (nativeState) *nativeState = NULL;
    if (!window || !nativeState) return false;
    state = (XWin32OpenGLState*)XMalloc_System(sizeof(*state));
    if (!state) return false;
    XMemset(state, 0, sizeof(*state));
    state->m_window = (HWND)(uintptr_t)XWindow_winId(window);
    if (!state->m_window || !IsWindow(state->m_window)) goto failed;
    state->m_dc = GetDC(state->m_window);
    if (!state->m_dc) goto failed;
    XMemset(&descriptor, 0, sizeof(descriptor));
    descriptor.nSize = sizeof(descriptor);
    descriptor.nVersion = 1;
    descriptor.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    descriptor.iPixelType = PFD_TYPE_RGBA;
    descriptor.cColorBits = 32;
    descriptor.cDepthBits = 24;
    descriptor.cStencilBits = 8;
    descriptor.iLayerType = PFD_MAIN_PLANE;
    /* [像素格式二次设置根修 2026-10-25] Win32 硬规则：同一窗口的
     * 像素格式一生只能设置一次，二次 SetPixelFormat 必失败。
     * [P6(c) 2026-11-25] 窗口 GPU 会话已按窗归属（每窗独立 GL
     * 上下文，XGpuRenderBackend 条目表），旧「进程级单例
     * g_xgpuWindowSession」口径作废。本复用逻辑依旧必要且更重要：
     * 同一存活 HWND 上重建会话（尺寸不符销毁重建、驱动级重试）
     * 仍会再次走到这里，二次 SetPixelFormat 同样必败（50ms
     * 内联重试无法自愈，格式已设）。GetPixelFormat>0 表示该窗口
     * 已设过格式：直接复用既有格式，跳过 Choose/Set——重建请求的
     * 表面属性（RGBA8888+DS24+S8+双缓冲）与首次一致，复用安全。 */
    format = GetPixelFormat(state->m_dc);
    if (format <= 0) {
        format = ChoosePixelFormat(state->m_dc, &descriptor);
        if (!format || !SetPixelFormat(state->m_dc, format, &descriptor))
            goto failed;
    }
    state->m_context = wglCreateContext(state->m_dc);
    if (!state->m_context) goto failed;
    *nativeState = state;
    return true;
failed:
    if (state->m_dc && state->m_window) ReleaseDC(state->m_window, state->m_dc);
    XFree_System(state);
    return false;
}

void XPlatformGraphicsDriver_destroyOpenGL(void* nativeState)
{
    XWin32OpenGLState* state = (XWin32OpenGLState*)nativeState;
    if (!state) return;
    if (wglGetCurrentContext() == state->m_context) (void)wglMakeCurrent(NULL, NULL);
    if (state->m_context) wglDeleteContext(state->m_context);
    if (state->m_dc && state->m_window) ReleaseDC(state->m_window, state->m_dc);
    XFree_System(state);
}

bool XPlatformGraphicsDriver_makeCurrentOpenGL(void* nativeState)
{
    XWin32OpenGLState* state = (XWin32OpenGLState*)nativeState;
    return state && state->m_dc && state->m_context &&
           wglMakeCurrent(state->m_dc, state->m_context);
}

void XPlatformGraphicsDriver_doneCurrentOpenGL(void* nativeState)
{
    (void)nativeState;
    (void)wglMakeCurrent(NULL, NULL);
}

bool XPlatformGraphicsDriver_swapBuffersOpenGL(void* nativeState)
{
    XWin32OpenGLState* state = (XWin32OpenGLState*)nativeState;
    return state && state->m_dc && SwapBuffers(state->m_dc);
}

void* XPlatformGraphicsDriver_openGLProcAddress(void* nativeState,
                                                 const char* name)
{
    PROC procedure;
    uintptr_t raw;
    (void)nativeState;
    if (!name || !*name) return NULL;
    procedure = wglGetProcAddress(name);
    /* WGL uses small sentinel values for an unsupported entry point.  Treat
       them as missing before the caller copies the address into a function
       pointer; invoking one would crash the automatic GPU fallback path. */
    raw = (uintptr_t)procedure;
    if (raw == 1u || raw == 2u || raw == 3u || raw == (uintptr_t)-1)
        procedure = NULL;
    if (!procedure) {
        HMODULE module = GetModuleHandleW(L"opengl32.dll");
        if (module) procedure = GetProcAddress(module, name);
    }
    return (void*)procedure;
}

#if defined(XINYUE_C_HAS_VULKAN)
#include <vulkan/vulkan.h>
#include <vulkan/vulkan_win32.h>

bool XPlatformGraphicsDriver_vulkanWindowSurfaceExtensions(
        const char* const** outNames, uint32_t* outCount)
{
    /* Win32 窗口表面：VK_KHR_surface 基础扩展 + 平台扩展。 */
    static const char* const win32SurfaceExtensions[] = {
        "VK_KHR_surface", "VK_KHR_win32_surface"
    };
    if (!outNames || !outCount) return false;
    *outNames = win32SurfaceExtensions;
    *outCount = (uint32_t)(sizeof(win32SurfaceExtensions) /
                           sizeof(win32SurfaceExtensions[0]));
    return true;
}

bool XPlatformGraphicsDriver_createVulkanWindowSurface(void* instance,
                                                       XWindow* window,
                                                       void** outSurface)
{
    VkWin32SurfaceCreateInfoKHR createInfo;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    XPlatformNativeWindowConnectionType connectionType;
    HINSTANCE instanceHandle;
    HWND windowHandle;
    if (!instance || !window || !outSurface) return false;
    *outSurface = NULL;
    instanceHandle =
        (HINSTANCE)XPlatformNativeWindow_nativeConnection(&connectionType);
    windowHandle = (HWND)(uintptr_t)XWindow_winId(window);
    if (connectionType != XPlatformNativeWindowConnection_Win32 ||
        !instanceHandle || !windowHandle || !IsWindow(windowHandle))
        return false;
    XMemset(&createInfo, 0, sizeof(createInfo));
    createInfo.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
    createInfo.hinstance = instanceHandle;
    createInfo.hwnd = windowHandle;
    if (vkCreateWin32SurfaceKHR((VkInstance)instance, &createInfo, NULL,
                                &surface) != VK_SUCCESS)
        return false;
    *outSurface = (void*)surface;
    return true;
}

bool XPlatformGraphicsDriver_windowOnVirtualDisplay(XWindow* window)
{
    /* [2026-12-08 拖动黑闪] 判窗口所在显示器的适配器是否为间接显示
       驱动（OrayIdd 向日葵 / RDP / IDD 家族）。监视器条目的 DeviceString
       更常带驱动名（Idd 家族在此），适配器条目兜底一并检查；关键字
       小写匹配 idd/indirect/rdp/virtual。物理 GPU 适配器（Intel/NVIDIA/
       AMD 主流命名）不含这些子串。 */
    HWND windowHandle;
    HMONITOR monitor;
    MONITORINFOEXW monitorInfo;
    DISPLAY_DEVICEW adapter;
    DISPLAY_DEVICEW monitorDevice;
    DWORD adapterIndex = 0;
    wchar_t lower[128];
    size_t i;
    if (!window) return false;
    windowHandle = (HWND)(uintptr_t)XWindow_winId(window);
    if (!windowHandle || !IsWindow(windowHandle)) return false;
    monitor = MonitorFromWindow(windowHandle, MONITOR_DEFAULTTONEAREST);
    if (!monitor) return false;
    XMemset(&monitorInfo, 0, sizeof(monitorInfo));
    monitorInfo.cbSize = sizeof(monitorInfo);
    if (!GetMonitorInfoW(monitor, (MONITORINFO*)&monitorInfo)) return false;
    XMemset(&adapter, 0, sizeof(adapter));
    adapter.cb = sizeof(adapter);
    while (EnumDisplayDevicesW(NULL, adapterIndex, &adapter, 0))
    {
        if (lstrcmpiW(adapter.DeviceName, monitorInfo.szDevice) == 0)
        {
            XMemset(&monitorDevice, 0, sizeof(monitorDevice));
            monitorDevice.cb = sizeof(monitorDevice);
            if (EnumDisplayDevicesW(adapter.DeviceName, 0, &monitorDevice, 0))
            {
                for (i = 0; monitorDevice.DeviceString[i] != 0 && i < 127; ++i)
                {
                    wchar_t c = monitorDevice.DeviceString[i];
                    lower[i] = (c >= L'A' && c <= L'Z') ? c + 32 : c;
                }
                lower[i] = 0;
                if (wcsstr(lower, L"idd") || wcsstr(lower, L"indirect") ||
                    wcsstr(lower, L"rdp") || wcsstr(lower, L"virtual"))
                    return true;
            }
            for (i = 0; adapter.DeviceString[i] != 0 && i < 127; ++i)
            {
                wchar_t c = adapter.DeviceString[i];
                lower[i] = (c >= L'A' && c <= L'Z') ? c + 32 : c;
            }
            lower[i] = 0;
            if (wcsstr(lower, L"idd") || wcsstr(lower, L"indirect") ||
                wcsstr(lower, L"rdp") || wcsstr(lower, L"virtual"))
                return true;
            return false;
        }
        XMemset(&adapter, 0, sizeof(adapter));
        adapter.cb = sizeof(adapter);
        adapterIndex += 1;
    }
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
    return GetModuleHandleW(L"vulkan-1.dll") != NULL ||
           LoadLibraryW(L"vulkan-1.dll") != NULL;
}

bool XPlatformGraphicsDriver_createVulkan(void** nativeState,
                                          uint32_t* physicalDeviceCount,
                                          uint32_t* apiVersion)
{
    VkApplicationInfo applicationInfo;
    VkInstanceCreateInfo createInfo;
    XWin32VulkanState* state;
    uint32_t count = 0;
    uint32_t version = VK_API_VERSION_1_0;
    PFN_vkEnumerateInstanceVersion enumerateVersion;
    VkResult result;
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
    state = (XWin32VulkanState*)XMalloc_System(sizeof(*state));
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
    XWin32VulkanState* state = (XWin32VulkanState*)nativeState;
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
#endif /* XINYUE_C_HAS_VULKAN */

/* 从已 SetPixelFormat 的 DC 回读平台实际格式（WGL 等价物：
   QPlatformOffscreenSurface::format）。DescribePixelFormat 拿到的是驱动
   实际兑现的像素格式，而不是请求值。 */
static void xpgraphics_win32_fillFormat(HDC dc, int format,
                                        XPlatformSurfaceFormat* outFormat)
{
    PIXELFORMATDESCRIPTOR actual;
    int got;
    if (!outFormat) return;
    XPlatformSurfaceFormat_init(outFormat);
    if (!dc || format <= 0) return;
    XMemset(&actual, 0, sizeof(actual));
    got = DescribePixelFormat(dc, format, sizeof(actual), &actual);
    if (got <= 0) return;
    outFormat->redBufferSize = (int)actual.cRedBits;
    outFormat->greenBufferSize = (int)actual.cGreenBits;
    outFormat->blueBufferSize = (int)actual.cBlueBits;
    outFormat->alphaBufferSize = (int)actual.cAlphaBits;
    outFormat->depthBufferSize = (int)actual.cDepthBits;
    outFormat->stencilBufferSize = (int)actual.cStencilBits;
    outFormat->samples = 0; /* WGL 基础像素格式无多重采样声明。 */
    outFormat->renderableType = 1; /* OpenGL（WGL 只建桌面 GL 上下文）。 */
    /* WGL 上下文版本需 current 后 glGetString；create 期不切上下文 ⇒
       保持 0=未知。 */
    outFormat->swapBehavior =
        (actual.dwFlags & PFD_DOUBLEBUFFER) ? 2 :
        ((actual.dwFlags & PFD_SUPPORT_GDI) ? 1 : 0);
}

bool XPlatformGraphicsDriver_createOffscreen(uint32_t width, uint32_t height,
                                             void** nativeState,
                                             XPlatformSurfaceFormat* outFormat)
{
    XWin32OffscreenState* state;
    PIXELFORMATDESCRIPTOR descriptor;
    int format;
    int w;
    int h;
    if (nativeState) *nativeState = NULL;
    XPlatformSurfaceFormat_init(outFormat);
    if (!nativeState) return false;
    /* R19 感知时序契约：本函数的离屏 STATIC 窗 + GetDC 是全部 HWND/DC
       创建点之一（GPU/离屏渲染链）——GPU 应用离屏窗先建场景下，进程
       感知必须先于此处声明（首个窗口创建会锁死进程感知态，之后
       SetProcessDpiAwarenessContext 静默失效、PMv2 承诺落空）。经公共
       API XPlatformNativeWindow_isAvailable() 触发 xpwn_ensureInstance
       → xpwn_dpiAwarenessInit 完成声明（幂等；窗口类注册对本路径无
       副作用，零新增耦合）。 */
    (void)XPlatformNativeWindow_isAvailable();
    /* drawable（窗口）必须与会话渲染尺寸一致：glReadPixels 越界读会破坏
       驱动内部缓冲；0 尺寸按 1x1 兜底。 */
    w = width > 0 ? (int)width : 1;
    h = height > 0 ? (int)height : 1;
    state = (XWin32OffscreenState*)XMalloc_System(sizeof(*state));
    if (!state) return false;
    XMemset(state, 0, sizeof(*state));
    state->m_window = CreateWindowExW(0, L"STATIC", L"XinYueC Offscreen",
                                      WS_POPUP, 0, 0, w, h, NULL, NULL,
                                      GetModuleHandleW(NULL), NULL);
    if (!state->m_window) goto failed;
    state->m_dc = GetDC(state->m_window);
    if (!state->m_dc) goto failed;
    XMemset(&descriptor, 0, sizeof(descriptor));
    descriptor.nSize = sizeof(descriptor);
    descriptor.nVersion = 1;
    descriptor.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    descriptor.iPixelType = PFD_TYPE_RGBA;
    descriptor.cColorBits = 32;
    descriptor.cDepthBits = 24;
    descriptor.cStencilBits = 8;
    descriptor.iLayerType = PFD_MAIN_PLANE;
    format = ChoosePixelFormat(state->m_dc, &descriptor);
    if (!format || !SetPixelFormat(state->m_dc, format, &descriptor)) goto failed;
    state->m_context = wglCreateContext(state->m_dc);
    if (!state->m_context) goto failed;
    xpgraphics_win32_fillFormat(state->m_dc, format, outFormat);
    *nativeState = state;
    return true;
failed:
    if (state->m_context) wglDeleteContext(state->m_context);
    if (state->m_dc && state->m_window) ReleaseDC(state->m_window, state->m_dc);
    if (state->m_window) DestroyWindow(state->m_window);
    XFree_System(state);
    return false;
}

void XPlatformGraphicsDriver_destroyOffscreen(void* nativeState)
{
    XWin32OffscreenState* state = (XWin32OffscreenState*)nativeState;
    if (!state) return;
    if (wglGetCurrentContext() == state->m_context) (void)wglMakeCurrent(NULL, NULL);
    if (state->m_context) wglDeleteContext(state->m_context);
    if (state->m_dc && state->m_window) ReleaseDC(state->m_window, state->m_dc);
    if (state->m_window) DestroyWindow(state->m_window);
    XFree_System(state);
}

bool XPlatformGraphicsDriver_makeCurrentOffscreen(void* nativeState)
{
    XWin32OffscreenState* state = (XWin32OffscreenState*)nativeState;
    return state && state->m_dc && state->m_context &&
           wglMakeCurrent(state->m_dc, state->m_context);
}

void XPlatformGraphicsDriver_doneCurrentOffscreen(void* nativeState)
{
    (void)nativeState;
    (void)wglMakeCurrent(NULL, NULL);
}

#endif /* XPLATFORMINTEGRATION_ON && _WIN32 */
