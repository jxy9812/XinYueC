/******************************************************************************
 * @file       XPlatformBackingStore_win32.c
 * @brief      Windows XPlatformBackingStore GDI 提交驱动。
 * @details    Windows 后端的全部软件缓冲逻辑（双缓冲 XImage、resize/滚动/
 *             静态内容/tile 遍历/外部缓冲）已上提到公共层
 *             Src/XGui/Platform/XPlatformBackingStore.c；本文件只提供
 *             「把脏区提交到真实窗口」的 Driver 钩子：
 *             - nativeState 持有与缓冲等宽的自顶向下 DIB section
 *               (CreateDIBSection)；表面格式随
 *               XGUI_BACKINGSTORE_IMAGE_FORMAT_RGB16（XGuiConfig 定义，
 *               默认 0）：0=ARGB32（BI_RGB，BGRA 字节序与 XImage 小端
 *               内存布局一致）、1=RGB16 565（BI_BITFIELDS，行内存即 565
 *               编码）；两种模式均与 XImage 行内存逐行直接拷贝，无需
 *               像素转换；
 *             - present：先把脏矩形对应的 XImage 行同步进 DIB，再把每块
 *               脏区经 BitBlt(SRCCOPY) 从内存 DC 合成到目标窗口 DC
 *               （FULL 模式经 SetDIBitsToDevice 整屏上传）；dpr>1 时
 *               同位点改用拉伸原语 StretchBlt/StretchDIBits（目标矩形
 *               ×dpr 放大——BitBlt/SetDIBitsToDevice 仅 1:1，present
 *               唯一放大点，四 blit 位点由 xpbs_win32_blitRectScaled
 *               收拢，scale==1.0 原调用逐位透传），scale 平台内部读
 *               XWindow_devicePixelRatio；DPR 渲染层启用
 *               （XGuiApplication_highDpiRenderingEnabled，env
 *               XGUI_DPR_RENDER=0 关）且 dpr>1 时公共层缓冲已是物理
 *               分辨率（逻辑×dpr），scale 归 1.0f——present 1:1 直投，
 *               禁止二次放大；回退链（开关关闭或 dpr<=1）保持 ×dpr
 *               拉伸旧口径——
 *               共享契约 present/presentTile/getNativeBuffer 签名零改动；
 *             - presentTile：窗口已挂接真实 HWND 时经
 *               XPlatformNativeWindow_present 上屏；
 *             - 目标窗口句柄（HWND）经
 *               XPlatformBackingStoreDriver_setNativeTarget 登记；未登记时
 *               回退到 XWindow 平台注册表的真实 HWND。
 *             本文件只在 _WIN32 下编译，公共层不包含本头外的任何 Windows
 *             类型。
 * @note       文件同时受 XBACKINGSTORE_ON 与 XPLATFORMBACKINGSTORE_ON 总
 *             开关约束（Drive 平台后端惯例）。
 ******************************************************************************/

#include "XPlatformBackingStore.h"

#if XBACKINGSTORE_ON && XPLATFORMBACKINGSTORE_ON

#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif

#include "XImage.h"
#include "XMemory.h"
#include "XSystem.h"
#if XGUIAPPLICATION_ON
#include "XGuiApplication.h" /* XGuiApplication_highDpiRenderingEnabled：present 1:1 闸（与 XBackingStore 公共层同一单源判定）。 */
#endif /* XGUIAPPLICATION_ON */
#if XPLATFORMNATIVEWINDOW_ON
#include "XPlatformNativeWindow.h"
#include "XWindow.h"
#endif /* XPLATFORMNATIVEWINDOW_ON */
#include <string.h>
#include <math.h>  /* isfinite：present 1:1 闸与公共层 xbs_backingStoreDpr 同式前置（B-3）。 */
#include <windows.h>

#ifndef XGUI_BACKINGSTORE_IMAGE_FORMAT_RGB16
/* XGuiConfig 统一定义，此处兜底供独立编译。 */
#define XGUI_BACKINGSTORE_IMAGE_FORMAT_RGB16 0
#endif

/* 后备缓冲表面每像素字节数：ARGB32=4、RGB16(565)=2。缓冲内像素编码由
   绘制内核负责写入，本层只把字节按对应 bpp 的 DIB 语义交给 GDI，不做
   任何颜色转换（对标 QWindowsBackingStore 的图像格式跟随策略）。 */
#if XGUI_BACKINGSTORE_IMAGE_FORMAT_RGB16
#define XPBS_WIN32_PIXEL_BYTES 2u
/* GDI 对 16bpp DIB 同样按 DWORD 对齐取行；此宏与公共层
   XImageFormat_bytesPerLine(width, XImageFormat_RGB16) 的 4 字节行
   对齐规则一致，保证零拷贝路径两侧行距逐字节吻合。 */
#define XPBS_WIN32_DIB_ROW_STRIDE(pixelWidth) \
    ((((size_t)(pixelWidth) * XPBS_WIN32_PIXEL_BYTES) + 3u) & ~(size_t)3u)
#else
#define XPBS_WIN32_PIXEL_BYTES 4u
#define XPBS_WIN32_DIB_ROW_STRIDE(pixelWidth) \
    ((size_t)(pixelWidth) * XPBS_WIN32_PIXEL_BYTES)
#endif

/** @brief Windows 平台提交状态（GDI DIB/内存 DC）。 */
struct XWin32BackingStoreNative
{
    HWND m_nativeTarget;                       /**< 显式登记的目标 HWND（借用）。 */
    HDC m_memDC;                               /**< 内存 DC（拥有）。 */
    HBITMAP m_dib;                             /**< DIB section 位图（拥有）。 */
    HBITMAP m_oldBitmap;                       /**< memDC 中原位图（还原用）。 */
    uint8_t* m_dibBits;                        /**< DIB section 系统堆指针（借用自 m_dib）。 */
    int m_width;                               /**< DIB 宽度（与缓冲一致）。 */
    int m_height;                              /**< DIB 高度（与缓冲一致）。 */
    HWND m_winDcHwnd;                          /**< m_winDC 所属窗口（拥有 DC）。 */
    HDC m_winDC;                               /**< 缓存的目标窗口 DC（拥有）：
                                                    每帧 GetDC/ReleaseDC 实测约
                                                    11µs/帧纯开销，与目标 HWND
                                                    绑定复用，窗口变化时重建。 */
    int m_everCreated;                         /**< 已创建过 DIB（1=是）。首建预填
                                                    不透明白防启动黑帧；resize
                                                    扩容保持「新区域清零」契约。 */
};

/** @brief 释放缓存的目标窗口 DC（可重复调用）。 */
static void xpbs_win32_releaseWinDC(struct XWin32BackingStoreNative* state)
{
    if (!state || !state->m_winDC) return;
    if (state->m_winDcHwnd)
        ReleaseDC(state->m_winDcHwnd, state->m_winDC);
    state->m_winDC = NULL;
    state->m_winDcHwnd = NULL;
}

/** @brief 取（或复用）目标窗口 DC：同 HWND 复用，变化时先释放旧的。 */
static HDC xpbs_win32_windowDC(struct XWin32BackingStoreNative* state,
                               HWND hwnd)
{
    if (!state || !hwnd) return NULL;
    if (state->m_winDC && state->m_winDcHwnd == hwnd)
        return state->m_winDC;
    xpbs_win32_releaseWinDC(state);
    state->m_winDC = GetDC(hwnd);
    state->m_winDcHwnd = state->m_winDC ? hwnd : NULL;
    return state->m_winDC;
}

/** @brief present 段微优化开关（XGPU_PRESENT_MICRO，缺省=开；"0"=逐位
 *         回退）：FULL 模式 presentRegion 与非 native 兼容路径的每帧
 *         GetDC/ReleaseDC 改走按 HWND 缓存 DC（契约同零拷贝路径：随
 *         Driver_destroy 释放，失效 DC 上 GDI 失败不崩溃）。 */
static bool xpbs_present_micro_requested(void)
{
    static int requested = -1;
    if (requested < 0)
    {
        const char* value = XSystem_environment("XGPU_PRESENT_MICRO");
        requested = !(value && *value && value[0] == '0' && value[1] == 0);
    }
    return requested != 0;
}

/** @brief 释放内存 DC 与 DIB section（失败路径也保持安全，可重复调用）。 */
static void xpbs_win32_releaseSurface(struct XWin32BackingStoreNative* state)
{
    if (!state) return;
    if (state->m_memDC && state->m_oldBitmap)
    {
        SelectObject(state->m_memDC, state->m_oldBitmap);
        state->m_oldBitmap = NULL;
    }
    if (state->m_dib)
    {
        DeleteObject(state->m_dib);
        state->m_dib = NULL;
    }
    if (state->m_memDC)
    {
        DeleteDC(state->m_memDC);
        state->m_memDC = NULL;
    }
    state->m_dibBits = NULL;
    state->m_width = 0;
    state->m_height = 0;
}

/** @brief 按指定尺寸创建 DIB section 与内存 DC。 */
static bool xpbs_win32_createSurface(struct XWin32BackingStoreNative* state,
                                     int w, int h)
{
#if XGUI_BACKINGSTORE_IMAGE_FORMAT_RGB16
    /* RGB16(565)：BI_BITFIELDS 要求在 BITMAPINFOHEADER 之后跟随 3 个
       DWORD 掩码，而 BITMAPINFO 自身只有 1 个颜色表槽，故用扩展布局
       装配（成员名与 BITMAPINFO 保持一致，共用下方装配代码）。 */
    struct
    {
        BITMAPINFOHEADER bmiHeader;
        DWORD bmiMasks[3];
    } bmi;
#else
    BITMAPINFO bmi;
#endif
    void* bits = NULL;
    if (!state || w <= 0 || h <= 0) return false;
    XMemset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h; /* 自顶向下：行 0 与 XImage 顶部一致。 */
    bmi.bmiHeader.biPlanes = 1;
#if XGUI_BACKINGSTORE_IMAGE_FORMAT_RGB16
    /* GDI 对 biBitCount=16 缺省按 555 解释，须以 BI_BITFIELDS 显式
       声明 565 掩码；DIB 行内存即 565 字节序，与缓冲逐行直拷。 */
    bmi.bmiHeader.biBitCount = 16;
    bmi.bmiHeader.biCompression = BI_BITFIELDS;
    bmi.bmiMasks[0] = 0xF800u; /* R：高 5 位。 */
    bmi.bmiMasks[1] = 0x07E0u; /* G：中 6 位。 */
    bmi.bmiMasks[2] = 0x001Fu; /* B：低 5 位。 */
    bmi.bmiHeader.biSizeImage =
        (DWORD)XPBS_WIN32_DIB_ROW_STRIDE(w) * (DWORD)h;
#else
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
#endif
    state->m_dib = CreateDIBSection(NULL, (BITMAPINFO*)&bmi, DIB_RGB_COLORS,
                                    &bits, NULL, 0);
    if (!state->m_dib || !bits) goto fail;
    /* [2026-12-08 启动黑帧] CreateDIBSection 内存零初始化 = BGRA(0,0,0,0)
       纯黑；窗口显示后到首帧提交之间，DWM 合成采样的就是这个黑 DIB
       （启动即拖动时表现为首帧黑闪，录屏+高频抓帧实证）。预填不透明白
       （BGRA 字节序 FF,FF,FF,FF）——首帧 UI 上屏前的底色为白。
       【仅首次创建】resize 扩容路径必须保持「新区域清零」共享核心契约
       （回归锁 xgui_regression_test.c:22006「新区域清零」），白填会破坏
       该契约 ⇒ 用 m_everCreated 区分首建与扩容。 */
    if (!state->m_everCreated)
    {
        XMemset(bits, 0xFF, (size_t)XPBS_WIN32_DIB_ROW_STRIDE(w) * (DWORD)h);
        state->m_everCreated = 1;
    }
    state->m_memDC = CreateCompatibleDC(NULL);
    if (!state->m_memDC) goto fail;
    state->m_oldBitmap = (HBITMAP)SelectObject(state->m_memDC, state->m_dib);
    if (!state->m_oldBitmap) goto fail;
    state->m_dibBits = (uint8_t*)bits;
    state->m_width = w;
    state->m_height = h;
    return true;
fail:
    xpbs_win32_releaseSurface(state);
    return false;
}

/** @brief 解析提交目标 HWND：显式登记的 nativeTarget 优先，其次窗口 WId。 */
static HWND xpbs_win32_targetHwnd(struct XWin32BackingStoreNative* state,
                                  XWindow* window)
{
    HWND hwnd;
    if (!state) return NULL;
    hwnd = state->m_nativeTarget;
#if XPLATFORMNATIVEWINDOW_ON
    if (!hwnd && window)
        hwnd = (HWND)(uintptr_t)XPlatformNativeWindow_winId(window);
#endif /* XPLATFORMNATIVEWINDOW_ON */
    if (!hwnd || !IsWindow(hwnd)) return NULL;
    return hwnd;
}

/** @brief 把脏矩形的 XImage 行同步进 DIB（两缓冲字节序一致，逐行拷贝）。 */
static void xpbs_win32_syncDirtyRect(struct XWin32BackingStoreNative* state,
                                     const XImage* image, const XRect* rect)
{
    const uint8_t* sbuf;
    uint8_t* dbuf;
    int bpl;
    int row;
    if (!state || !state->m_dibBits || !rect || !image || !image->m_data) return;
    sbuf = XImage_constBits(image);
    dbuf = state->m_dibBits;
    bpl = XImage_bytesPerLine(image);
    if (!sbuf || !dbuf || bpl <= 0) return;
    for (row = 0; row < rect->height; ++row)
        XMemcpy(dbuf + (int64_t)(rect->y + row) * bpl +
                   (int64_t)rect->x * XPBS_WIN32_PIXEL_BYTES,
               sbuf + (int64_t)(rect->y + row) * bpl +
                   (int64_t)rect->x * XPBS_WIN32_PIXEL_BYTES,
               (size_t)rect->width * XPBS_WIN32_PIXEL_BYTES);
}

/** @brief 换算取整（与 xpwn_dprRound 同式；本文件私有）。 */
static int xpbs_win32_roundScale(float value)
{
    return (int)(value >= 0.0f ? value + 0.5f : value - 0.5f);
}

/** @brief      四 blit 位点收拢（R15）：把一块逻辑脏区提交到目标窗口 DC。
 *  @details    scale==1.0f 时 GDI 调用与既往逐位一致（BitBlt/
 *              SetDIBitsToDevice 1:1 参数原样透传）；dpr>1 时目标原点/
 *              尺寸 ×scale 放大（源矩形保持逻辑坐标）——GDI 的 BitBlt/
 *              SetDIBitsToDevice 仅做同尺寸块拷贝，放大必须走拉伸原语，
 *              故 memDC 路径改 StretchBlt、缓冲路径改 StretchDIBits，
 *              拉伸模式 COLORONCOLOR（最近邻取样，present 唯一放大点
 *              口径；SetStretchBltMode 仅作用于 Stretch 系）。
 *              src 语义随 fromMemDC：true=源内存 DC（零拷贝路径，DIB 与
 *              缓冲同内存）；false=顶下行主序紧凑缓冲（biWidth=rect.width，
 *              行距按 DWORD 对齐公式，与 DIB 行距声明逐字节吻合——整屏
 *              FULL 提交与逐矩形兼容路径共用此声明）。 */
static void xpbs_win32_blitRectScaled(HDC hdc, const XRect* rect, void* src,
                                      bool fromMemDC, float scale)
{
    int dx;
    int dy;
    int dw;
    int dh;
#if XGUI_BACKINGSTORE_IMAGE_FORMAT_RGB16
    struct
    {
        BITMAPINFOHEADER bmiHeader;
        DWORD bmiMasks[3];
    } bmi;
#else
    BITMAPINFO bmi;
#endif
    if (!hdc || !rect || !src || rect->width <= 0 || rect->height <= 0)
        return;
    if (scale == 1.0f) {
        dx = rect->x;
        dy = rect->y;
        dw = rect->width;
        dh = rect->height;
    } else {
        dx = xpbs_win32_roundScale((float)rect->x * scale);
        dy = xpbs_win32_roundScale((float)rect->y * scale);
        dw = xpbs_win32_roundScale((float)rect->width * scale);
        dh = xpbs_win32_roundScale((float)rect->height * scale);
        SetStretchBltMode(hdc, COLORONCOLOR);
    }
    if (fromMemDC) {
        if (scale == 1.0f)
            BitBlt(hdc, dx, dy, dw, dh, (HDC)src, rect->x, rect->y, SRCCOPY);
        else
            StretchBlt(hdc, dx, dy, dw, dh, (HDC)src,
                       rect->x, rect->y, rect->width, rect->height, SRCCOPY);
        return;
    }
    XMemset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = rect->width;
    bmi.bmiHeader.biHeight = -rect->height; /* 自顶向下：行 0 为矩形首行。 */
    bmi.bmiHeader.biPlanes = 1;
#if XGUI_BACKINGSTORE_IMAGE_FORMAT_RGB16
    bmi.bmiHeader.biBitCount = 16;
    bmi.bmiHeader.biCompression = BI_BITFIELDS;
    bmi.bmiMasks[0] = 0xF800u; /* R：高 5 位。 */
    bmi.bmiMasks[1] = 0x07E0u; /* G：中 6 位。 */
    bmi.bmiMasks[2] = 0x001Fu; /* B：低 5 位。 */
    bmi.bmiHeader.biSizeImage =
        (DWORD)XPBS_WIN32_DIB_ROW_STRIDE(rect->width) * (DWORD)rect->height;
#else
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
#endif
    if (scale == 1.0f)
        SetDIBitsToDevice(hdc, dx, dy, (DWORD)dw, (DWORD)dh,
                          0, 0, 0, (UINT)rect->height, src,
                          (BITMAPINFO*)&bmi, DIB_RGB_COLORS);
    else
        StretchDIBits(hdc, dx, dy, dw, dh,
                      0, 0, rect->width, rect->height, src,
                      (BITMAPINFO*)&bmi, DIB_RGB_COLORS, SRCCOPY);
}

/** @brief 从内存 DC 把一帧脏区提交到目标窗口 DC。
 * @details 取得/释放目标 DC 是一次刷新中最昂贵的部分。DIRECT/FULL
 *          模式先同步所有脏矩形，再复用同一个 DC 完成全部 BitBlt，
 *          对齐 LVGL Windows 在最后一次 flush 中一次提交 framebuffer 的
 *          行为。scale=旧链 dpr（present 唯一放大点；1.0 逐位透传）；
 *          DPR 渲染层下由 Driver_present 闸为 1.0f（缓冲已物理，1:1）。 */
static void xpbs_win32_presentRegion(struct XWin32BackingStoreNative* state,
                                     HWND hwnd, const XRegion* region, bool full,
                                     float scale)
{
    HDC winDC;
#if XGUI_BACKINGSTORE_RENDER_MODE != XGUI_BACKINGSTORE_RENDER_MODE_FULL
    int i;
#endif
    (void)full;
    if (!state || !state->m_memDC || !region || region->count <= 0) return;
    if (!hwnd || !IsWindow(hwnd)) return;
    winDC = xpbs_present_micro_requested()
                ? xpbs_win32_windowDC(state, hwnd) : GetDC(hwnd);
    if (!winDC) return;
#if XGUI_BACKINGSTORE_RENDER_MODE != XGUI_BACKINGSTORE_RENDER_MODE_FULL
    /* PARTIAL/DIRECT 都按脏矩形提交：同步进 DIB 的只有变化区域，
       因此上屏也只 BitBlt 这些矩形。DIRECT 虽然持有整帧双缓冲，
       但每帧只把变化的小块上传到窗口，帧成本与窗口面积无关。 */
    for (i = 0; i < region->count; ++i) {
        const XRect* rect = &region->rects[i];
        if (rect->width > 0 && rect->height > 0)
            xpbs_win32_blitRectScaled(winDC, rect, (void*)state->m_memDC,
                                      true, scale);
    }
#else
    /* FULL 的语义是每次提交整屏：即使脏区很小也整帧上传（LVGL v9
       同款——FULL 分支把失效区扩成整屏，flush 回调收到的也是整屏）。
       脏区化提交请走 DIRECT 模式。 */
    {
        if (state->m_width > 0 && state->m_height > 0 && state->m_dibBits) {
            XRect rect;
            rect.x = 0;
            rect.y = 0;
            rect.width = state->m_width;
            rect.height = state->m_height;
            xpbs_win32_blitRectScaled(winDC, &rect, state->m_dibBits,
                                      false, scale);
        }
    }
#endif
    if (!xpbs_present_micro_requested()) ReleaseDC(hwnd, winDC);
}

/* ==================== 平台提交驱动（对标 XPlatformGraphicsDriver_*） ==================== */

bool XPlatformBackingStoreDriver_create(void** outState, XWindow* window)
{
    struct XWin32BackingStoreNative* state;
    (void)window;
    if (!outState) return false;
    state = (struct XWin32BackingStoreNative*)XCalloc_System(
        1u, sizeof(struct XWin32BackingStoreNative));
    if (!state) { *outState = NULL; return false; }
    *outState = state;
    return true;
}

void XPlatformBackingStoreDriver_destroy(void* nativeState)
{
    struct XWin32BackingStoreNative* state =
        (struct XWin32BackingStoreNative*)nativeState;
    if (!state) return;
    xpbs_win32_releaseWinDC(state);
    xpbs_win32_releaseSurface(state);
    XFree_System(state);
}

void XPlatformBackingStoreDriver_setNativeTarget(void* nativeState,
                                                 void* nativeWindow)
{
    struct XWin32BackingStoreNative* state =
        (struct XWin32BackingStoreNative*)nativeState;
    if (!state) return;
    state->m_nativeTarget = (HWND)nativeWindow;
}

void* XPlatformBackingStoreDriver_getNativeBuffer(void* nativeState,
                                                  int width, int height,
                                                  size_t* outStride)
{
    struct XWin32BackingStoreNative* state =
        (struct XWin32BackingStoreNative*)nativeState;
    if (!state || width <= 0 || height <= 0) return NULL;
    /* 同尺寸直接复用现有 DIB（不重建，指针稳定）；尺寸变化时先释放
       旧面再重建（createSurface 仅在失败路径释放，入口不释放）。 */
    if (!state->m_dibBits || state->m_width != width ||
        state->m_height != height)
    {
        xpbs_win32_releaseSurface(state);
        if (!xpbs_win32_createSurface(state, width, height)) return NULL;
    }
#if XGUI_BACKINGSTORE_IMAGE_FORMAT_RGB16
    /* RGB16：GDI 与 XImageFormat_bytesPerLine(RGB16) 的行距同为 DWORD
       对齐，此处返回取齐后的行距，零拷贝架设时两侧行首才能逐字节
       吻合（ARGB32 的 w*4 天然对齐，无需此步）。 */
    if (outStride) *outStride = XPBS_WIN32_DIB_ROW_STRIDE(width);
#else
    if (outStride) *outStride = (size_t)width * 4u;
#endif
    return state->m_dibBits;
}

void XPlatformBackingStoreDriver_surfaceResized(void* nativeState,
                                                int width, int height)
{
    struct XWin32BackingStoreNative* state =
        (struct XWin32BackingStoreNative*)nativeState;
    if (!state) return;
    xpbs_win32_releaseSurface(state);
    if (width > 0 && height > 0)
        xpbs_win32_createSurface(state, width, height);
}

void XPlatformBackingStoreDriver_present(void* nativeState, XWindow* window,
                                         const XImage* image,
                                         const XRegion* region,
                                         const XPoint* offset, bool full)
{
    struct XWin32BackingStoreNative* state =
        (struct XWin32BackingStoreNative*)nativeState;
    HWND hwnd;
    int i;
    float scale;
    if (!state || !image || !image->m_data || !region || region->count <= 0)
        return;
    /* 目标 DC 只能在真实窗口上取得；无 HWND（离屏/测试）时提交交给
       公共层统一触发的 present 回调。 */
    hwnd = xpbs_win32_targetHwnd(state, window);
    if (!hwnd) return;
    (void)offset; /* 窗口客户区坐标提交，偏移由提交目标窗口决定。 */
    /* R1：present 放大 scale 平台内部读取（共享契约签名零改动）；dpr
       单源=XWindow_devicePixelRatio。**必须在旋转分支之前取**——下面判断
       「rot 与 dpr 互斥」要用它；此前该赋值在旋转分支之后，旋转判断读到
       未初始化栈值，几乎恒把 rot 归零，画面因而永不旋转（C4700 告警即此）。
       [DPR 渲染层 2026-11-09] XGUI_DPR_RENDER 启用且 dpr>1 时公共层
       （XBackingStore）缓冲已是物理分辨率（逻辑×dpr），present 必须 1:1
       ——scale 归 1.0f，否则在已放大的缓冲上再 ×dpr 叠成双重放大；
       回退链（开关关闭或 dpr<=1）scale 保持原值逐位不变（scale==1.0 的
       BitBlt/SetDIBitsToDevice 透传即既有直通路径）。开关单源=
       XGuiApplication_highDpiRenderingEnabled（与公共层 xbs_backingStoreDpr
       同一判定，本层不得自行读 env）。 */
#if XPLATFORMNATIVEWINDOW_ON
    scale = XWindow_devicePixelRatio(window);
#if XGUIAPPLICATION_ON
    /* [B-3 收口 2026-11-14] 1:1 闸与公共层 xbs_backingStoreDpr 同式消费
       取整策略（XGuiApplication_roundScaleFactor 全库单源）：策略把 >1
       因子收整到 1（Floor/RoundPreferFloor × 分数 dpr）时公共层缓冲是
       逻辑尺寸，本闸不得再按原始 dpr 判物理归 1——保持 scale=原始值，
       走下方 blitRectScaled 旧口径放大补满物理客户区；缺省（Unset→
       透传）逐位零变化。
       等价性：闸值=「enabled 且 有限 且 policyApplied(raw)>1」≡ 公共层
       链（XBackingStore.c xbs_backingStoreDpr）对**全部输入**同判：
       非有限（NaN/±Inf）经 isfinite 前置与公共层短路同判 false——Inf
       不前置会被 roundScaleFactor 透传放成 >1 判物理而公共层判逻辑
       （2026-11-14 复核修订）；有限且 raw≤1 时策略钳下限后 ≤1.0 不 >1，
       与公共层 raw≤1 短路同 false。 */
    if (XGuiApplication_highDpiRenderingEnabled() &&
        isfinite((double)scale) &&
        XGuiApplication_roundScaleFactor(scale) > 1.0f)
        scale = 1.0f; /* 缓冲已物理：present 1:1，禁止二次放大。 */
#else /* !XGUIAPPLICATION_ON */
    /* 应用层开关面被裁剪：与公共层同口径按缺省启用处理（开关面缺失
       不等于回退旧链），dpr>1 时缓冲已物理，present 同样 1:1。 */
    if (scale > 1.0f)
        scale = 1.0f;
#endif /* XGUIAPPLICATION_ON */
#else
    (void)window;
    scale = 1.0f;
#endif
    /* [内容旋转上屏 2026-10-23] 本 Driver 是窗口真正的提交点（present
       ≠ presentTile，后者只在少数路径用到），此前完全没有旋转处理：
       窗口尺寸按逻辑几何换好了，画面却照原样贴上去——用户看到「切到
       180° 没倒过来」「90° 只是变窄没转向」。旋转必须在提交处做：把
       逻辑帧逐设备像素 R⁻¹ 反查后写满客户区（与
       XPlatformNativeWindow_present 的 xpwn_presentRectRotated 同式）。
       dpr>1 与旋转互斥（XWindow 能力闸已拒），此处防御性归零。DPR 渲染
       层下 scale 恒 1.0f、不再反映 dpr，但能力闸已保证 rot!=0 ⇒ dpr==1
       （此时缓冲本就逻辑分辨率、两口径同值），判据仍成立。 */
#if XPLATFORMNATIVEWINDOW_ON
    {
        int rot = window ? XWindow_contentRotationDegrees(window) : 0;
        if (rot != 0 && scale != 1.0f) rot = 0;
        if (rot != 0) {
            /* 旋转上屏复用窗口层已有的转置实现
               （XPlatformNativeWindow_present 的 xpwn_presentRectRotated：
               逻辑帧逐设备像素 R⁻¹ 反查 + 四步裁剪），不在此另写一份。
               零拷贝 DIB 快路（下方 m_memDC 分支）持有的是逻辑朝向像素，
               旋转态下不能直接 BitBlt——必须走转置路径。 */
            XPlatformNativeWindow_present(window, image, region, offset);
            return;
        }
    }
#endif
#if XGUI_BACKINGSTORE_RENDER_MODE != XGUI_BACKINGSTORE_RENDER_MODE_FULL
    /* 零拷贝模式：公共层在 resize 时经 getNativeBuffer 把绘制 XImage
       直接架在 DIB 内存上。此处无需任何像素拷贝——按脏矩形把 DIB
       经 memDC BitBlt 到窗口即可。 */
    if (state->m_memDC && state->m_dibBits &&
        state->m_width == XImage_width(image) &&
        state->m_height == XImage_height(image) &&
        XImage_constBits(image) == state->m_dibBits)
    {
        HDC winDC = xpbs_win32_windowDC(state, hwnd); /* 复用缓存 DC */
        int j;
        if (!winDC) return;
        for (j = 0; j < region->count; ++j)
        {
            const XRect* rect = &region->rects[j];
            if (rect->width > 0 && rect->height > 0)
                xpbs_win32_blitRectScaled(winDC, rect, (void*)state->m_memDC,
                                          true, scale);
        }
        /* 上屏只做脏矩形 BitBlt；目标窗口 DC 由 xpbs_win32_windowDC 按
           HWND 缓存复用，不再逐帧 GetDC/ReleaseDC——分段实测这两步合计
           约 11µs/帧（getDC 6.1 + relDC 5.0）的纯 GDI 调用开销，缓存后
           归零。生命周期：随 Driver_destroy 释放；目标窗口变化（重新
           绑定 HWND）时先释放旧 DC 再取新的；窗口销毁后残留的 DC 由
           destroy 兜底回收，BitBlt 对失效 DC 返回失败而不崩溃。 */
        return;
    }
    /* 非 native 缓冲（外部缓冲/兼容路径）：SetDIBitsToDevice（旧链 dpr>1
       时 StretchDIBits）直接从 XImage 行内存上屏。DPR 渲染层下 scale 已
       闸为 1.0f：矩形与缓冲同处物理域（公共层 flush 域=设备像素），此处
       退化为逐位直拷，无双重缩放。注意其源子矩形（XSrc/
       YSrc 与 iStartScan/cScanLines）在负高度 DIB 下语义陷阱多（曾导致
       屏幕整帧垂直错位复制），因此每矩形把脏行拷入紧凑临时缓冲
       （biWidth=rect.width，XSrc=YSrc=0），与既有 xpwn_presentRect
       同构。 */
    {
        HDC winDC = xpbs_present_micro_requested()
                        ? xpbs_win32_windowDC(state, hwnd) : GetDC(hwnd);
        int imgW;
        int imgH;
        int j;
        uint8_t* buf = NULL;
        size_t bufCap = 0;
        if (!winDC) return;
        imgW = XImage_width(image);
        imgH = XImage_height(image);
        for (j = 0; j < region->count; ++j)
        {
            const XRect* rect = &region->rects[j];
            const uint8_t* sbuf;
            int bpl;
            int row;
#if XGUI_BACKINGSTORE_IMAGE_FORMAT_RGB16
            /* RGB16：紧凑临时缓冲同为 565 掩码 DIB（扩展布局）。 */
            struct
            {
                BITMAPINFOHEADER bmiHeader;
                DWORD bmiMasks[3];
            } bmi;
#else
            BITMAPINFO bmi;
#endif
            int x0;
            if (rect->width <= 0 || rect->height <= 0) continue;
            /* [2026-12-07 体检四] 源 x 与本 Driver 其余位点同契约：rect 即
               图像坐标，offset 不参与寻址（函数头注「窗口客户区坐标提交」
               /memDC 零拷贝路径/FULL syncDirtyRect 均按 rect 直寻；调用链
               XBackingStore_flush 全部传 NULL，dpr 腿映射 0 仍为 0）。
               此前 x0=rect-offset 但越界判定用 rect->x——offset≠0 时 x0
               可为负，(size_t)x0 回绕成巨偏移 ⇒ 下方 memcpy 越界读。 */
            x0 = rect->x;
            if (rect->x < 0 || rect->y < 0 ||
                rect->x + rect->width > imgW ||
                rect->y + rect->height > imgH)
                continue;
            sbuf = XImage_constBits(image);
            bpl = XImage_bytesPerLine(image);
            if (!sbuf || bpl <= 0) break;
            if (XPBS_WIN32_DIB_ROW_STRIDE(rect->width) *
                (size_t)rect->height > bufCap)
            {
                if (buf) XFree_Hybrid(buf);
                bufCap = XPBS_WIN32_DIB_ROW_STRIDE(rect->width) *
                         (size_t)rect->height;
                buf = (uint8_t*)XMalloc_Hybrid(bufCap);
                if (!buf) break;
            }
            for (row = 0; row < rect->height; ++row)
                XMemcpy(buf + (size_t)row * XPBS_WIN32_DIB_ROW_STRIDE(rect->width),
                       sbuf + (size_t)(rect->y + row) * (size_t)bpl +
                              (size_t)x0 * XPBS_WIN32_PIXEL_BYTES,
                       (size_t)rect->width * XPBS_WIN32_PIXEL_BYTES);
            xpbs_win32_blitRectScaled(winDC, rect, buf, false, scale);
        }
        if (buf) XFree_Hybrid(buf);
        if (!xpbs_present_micro_requested()) ReleaseDC(hwnd, winDC);
        return;
    }
#endif
    /* FULL 模式保持原有 DIB 中转路径。 */
    {
        /* 懒保护：create 后直接 flush（未经 resize）时 DIB 尚未建立，用当前
           缓冲尺寸补建；正常路径由 surfaceResized 在 resize 时重建。 */
        if (!state->m_memDC)
            xpbs_win32_createSurface(state, XImage_width(image),
                                     XImage_height(image));
        if (!state->m_memDC) return;
        for (i = 0; i < region->count; ++i)
            xpbs_win32_syncDirtyRect(state, image, &region->rects[i]);
    }
    xpbs_win32_presentRegion(state, hwnd, region,
#if XGUI_BACKINGSTORE_RENDER_MODE == XGUI_BACKINGSTORE_RENDER_MODE_FULL
                             true,
#else
                             false,
#endif
                             scale);
}

void XPlatformBackingStoreDriver_presentTile(void* nativeState,
                                             XWindow* window,
                                             const XImage* image,
                                             const XRegion* region,
                                             const XPoint* offset)
{
    (void)nativeState;
#if XPLATFORMNATIVEWINDOW_ON
    if (window && XPlatformNativeWindow_winId(window) != 0)
        XPlatformNativeWindow_present(window, image, region, offset);
#else
    (void)window; (void)image; (void)region; (void)offset;
#endif
}

/* Panel strip fill for the window-decoration drag path (remote 8b092c6d).
 * fbdev-only semantics: on Windows the window system / DWM re-covers
 * exposed regions and the per-rect BitBlt flush is already atomic, so the
 * panel-level fill is a no-op here (same policy as the posix
 * implementation's non-fbdev branch). Windows-side link stub added by the
 * merge integration -- the remote commit only implemented the posix side. */
void XPlatformBackingStore_fillPanelRects(const XRect* rects, int count,
                                          uint32_t nativePixel)
{
    (void)rects;
    (void)count;
    (void)nativePixel;
}

/* Blit already-composited strips from a sibling top-level backing store
 * (window-decoration/keyboard drag "yielded strip restore", 2026-10-05).
 * fbdev-only semantics (real implementation lives in the posix backend);
 * on Windows the window system re-covers exposed regions, so this stays
 * a no-op per the header contract ("desktop platforms: no-op") -- link
 * stub, same policy as fillPanelRects above (the merge integration added
 * the fill/snapshot stubs but missed this one, breaking XinYueC_Static
 * with LNK2019). */
void XPlatformBackingStore_blitPanelRects(XPlatformBackingStore* src,
                                          const XRect* rects, int count,
                                          const XPoint* origin)
{
    (void)src;
    (void)rects;
    (void)count;
    (void)origin;
}

/* Destination-anchored inverse restore of yielded strips (rotated-drag
 * companion entry, 2026-10-21). fbdev-only semantics (real implementation
 * lives in the posix backend); on Windows the window system re-covers
 * exposed regions, so this stays a no-op per the header contract
 * ("desktop platforms: no-op") -- link stub, same policy as
 * blitPanelRects above. */
void XPlatformBackingStore_restorePanelRects(XPlatformBackingStore* src,
                                             const XRect* rects, int count)
{
    (void)src;
    (void)rects;
    (void)count;
}

/* Drag-snapshot blit for the window-decoration drag path (2026-10-06).
 * fbdev-only semantics (writes the visible fb buffer directly); on Windows
 * the window system re-covers exposed regions and drags flush through the
 * normal per-rect BitBlt path, so this stays a no-op returning false
 * (callers fall back to the regular flush) -- link stub, same policy as
 * the posix implementation's non-fbdev branch. */
bool XPlatformBackingStore_blitSnapshotPanelRects(const XImage* snapshot,
                                                  const XRect* rects,
                                                  int count,
                                                  const XPoint* origin,
                                                  const XWindow* selfWindow)
{
    (void)snapshot;
    (void)rects;
    (void)count;
    (void)origin;
    (void)selfWindow;
    return false;
}

#endif /* XBACKINGSTORE_ON && XPLATFORMBACKINGSTORE_ON && defined(_WIN32) */
#endif /* XBACKINGSTORE_ON && XPLATFORMBACKINGSTORE_ON */
