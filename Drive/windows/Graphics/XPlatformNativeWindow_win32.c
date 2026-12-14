/******************************************************************************
 * @file       XPlatformNativeWindow_win32.c
 * @brief      Windows Win32 平台原生窗口后端（对标 Qt 6.8 的 windows
 *             平台窗口插件）。
 * @details    本文件实现 XPlatformNativeWindow 契约的 Windows Win32 端，
 *             与 Drive/Posix/Graphics/XPlatformNativeWindow_posix.c 保持完全相同的
 *             平台边界语义，源码级对齐（同一份公共契约、同一套注册表、
 *             同一套事件翻译规则）：
 *             - 进程内单例窗口类：RegisterClassExW 注册
 *               L"XinYueCNativeWindowClass"（CS_HREDRAW|CS_VREDRAW），
 *               首个窗口创建时惰性完成；静态 64 槽注册表 HWND <->
 *               XWindow* 双向查找，用于 winId()/windowForWinId() 与
 *               WndProc 事件路由；
 *             - 窗口生命周期：CreateWindowExW(WS_OVERLAPPEDWINDOW) 创建
 *               但保持隐藏，扩展样式按 xpwn_windowExStyle 默认附加
 *               WS_EX_COMPOSITED（DWM 双缓冲合成根治交互闪烁，
 *               XGPU_WS_COMPOSITED=0 回退），wm map 由 setVisible(true) 的
 *               ShowWindow(SW_SHOW) 完成；CreateWindowExW 的
 *               lpCreateParams 携带 XWindow*，
 *               WM_NCCREATE 存入 GWLP_USERDATA，后续消息经
 *               GetWindowLongPtrW 恢复窗口对象；
 *             - 事件翻译（对标 X11 后端对应消息）：WM_PAINT -> 以
 *               BeginPaint 的 rcPaint 为脏区（÷dpr 出框）注入
 *               handleExposeEvent（重绘）；
 *               WM_SIZE/WM_MOVE -> 先按 GetClientRect+ClientToScreen 得到
 *               客户端屏幕几何（物理口径）并按窗口 dpr ÷出框更新本后端
 *               记录（逻辑口径）再注入 handleGeometryChange
 *               （防 setGeometry 回环，与 X11 ConfigureNotify 处理同构；
 *               handler 头部先经 xpwn_maintainScreenAssignment 收敛屏幕
 *               归属——先维护后换算）；
 *               WM_DPICHANGED -> 每监视器 DPI 变化五步链（归一化回填→
 *               归属维护→建议矩形 SetWindowPos→WM_SIZE 链出框）；
 *               WM_DISPLAYCHANGE -> 屏幕拓扑差分刷新（同步迁移+槽位压实）；
 *               WM_SETFOCUS -> handleFocusWindowChanged(ActiveWindow)；
 *               WM_KILLFOCUS -> 直接自发投递 FOCUS_OUT（WSI 无 FocusOut
 *               注入入口，与 X11 FocusOut 处理约定一致）；WM_CLOSE ->
 *               handleCloseEvent 接受后隐藏并销毁原生窗口；WM_SHOWWINDOW
 *               仅记录最后映射状态供事件去抖；WM_ERASEBKGND 恒返回 1
 *               避免 GDI 闪烁；WM_POINTERDOWN/UPDATE/UP/CAPTURECHANGED
 *               -> 真触摸注入（对标 Qt qwindowspointerhandler.cpp：帧
 *               聚合 + PT_PEN 压力归一，消费后 OS 不再提升合成鼠标；
 *               拒掌/系统取消无独立消息，按 POINTER_FLAG_CANCELED 位随
 *               常规消息映射 TOUCH_CANCEL）；WM_SIZE(SIZE_MINIMIZED) ->
 *               iconic 期间不注入 (±32000,0×0) 哑几何，只回填
 *               handleWindowStateChanged(Minimized)，还原/最大化按原生
 *               实测（IsZoomed/平台全屏生效位）回填 NoState/Maximized/
 *               FullScreen（对标 QWindowsWindow::handleResized 状态分支
 *               与 posix xpwn_queryWmWindowState 上报）；
 *             - 消息泵：processPendingEvents 用 PeekMessage(PM_REMOVE)
 *               非阻塞泵空全部待决窗口消息（TranslateMessage +
 *               DispatchMessage），WM_QUIT 只记录不派发；waitForEvents 用
 *               MsgWaitForMultipleObjects(QS_ALLINPUT) 阻塞等待事件就绪后
 *               再泵一批，形成自绘主循环事件源；
 *             - 上屏：present 把软件缓冲的脏区按行重排进与脏区等宽的
 *               自顶向下 DIB，再经 SetDIBitsToDevice（dpr>1 时经
 *               StretchDIBits 放大）提交到窗口 DC；
 *               DIB 负高度表示 top-down。表面格式随
 *               XGUI_BACKINGSTORE_IMAGE_FORMAT_RGB16（XGuiConfig 定义，
 *               默认 0）：0=ARGB32（BI_RGB，BGRA 字节序与 XImage 小端
 *               [B,G,R,A] 直配）、1=RGB16 565（BI_BITFIELDS，行内存即
 *               565 编码）；两种模式均为直配字节序，无需像素转换；
 *             - 标题同步：XString_toUtf16 得到 UTF-16 缓冲后
 *               SetWindowTextW，未设置标题时用空串。
 *             - 剪贴板后端：installClipboardBackend 安装 Win32 系统剪贴板
 *               后端（文本走 CF_UNICODETEXT、HTML 走 "HTML Format"、
 *               image/png 走注册格式透传），专用隐藏窗口认领所有权并
 *               监听 WM_CLIPBOARDUPDATE，外部应用认领时经
 *               selectionRevoked 反向通知上层（受 XCLIPBOARD_ON 约束）。
 *             - 光标后端：xpwn_cursorBackendInstall 经
 *               XCursor_installPlatformBackend 注册 Win32 光标后端
 *               （GetCursorPos/SetCursorPos 查询/定位，形状→LoadCursorW
 *               共享句柄映射，WM_SETCURSOR HTCLIENT 分流应用/清除，
 *               受 XCURSOR_ON 约束）。
 *             - DPI（PMv2）：进程感知经 xpwn_dpiAwarenessInit 在首个
 *               HWND/DC 创建点之前声明（PMv2 → shcore PER_MONITOR →
 *               SYSTEM_AWARE 回退链 + R7 失败反查 + XPWN_DPI_AWARENESS
 *               退出开关）；屏幕注册表逐监视器登记 dpr（GetDpiForMonitor）
 *               与归一化 logicalDpi（R4：round(rawDpi/dpr)）与 ÷dpr 逻辑
 *               几何；窗口归属经 xpwn_maintainScreenAssignment 先维护后
 *               换算（首派 heal 走 xpwn_setGeometryForced 去重豁免通道）；
 *               几何出口物理=逻辑×dpr（同一 round 函数，dpr==1 直通）；
 *               present ×dpr 为唯一放大点（scale 内部读
 *               XWindow_devicePixelRatio）。
 *             窗口映射/几何/标题同步全部围绕 XWindow 驱动，setGeometry 按
 *             本后端记录客户端几何去重，杜绝 WM_SIZE/WM_MOVE 与 setGeometry
 *             互相触发造成递归震荡。公共契约头不包含任何 Windows API。
 * @note       本文件只在 _WIN32 编译目标参与编译（宏由驱动器条件守护），
 *             并受 XPLATFORMNATIVEWINDOW_ON 与
 *             XPLATFORMNATIVEWINDOW_WIN32_ON 两个配置开关约束；其余平台/
 *             配置由 XPlatformNativeWindow_unsupported.c 兜底。
 *             本文件为单线程主循环设计（GUI 线程持有消息队列），WndProc
 *             内不进行跨线程同步。
 * @author     XinYueC 团队
 ******************************************************************************/
#include "XPlatformNativeWindow.h"
#include "XPlatformScreen.h"

#if XPLATFORMNATIVEWINDOW_ON && XPLATFORMNATIVEWINDOW_WIN32_ON && XWINDOW_ON

#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
/* RegisterHotKey 的 MOD_NOREPEAT（Win7+）在 _WIN32_WINNT < 0x0601 时
 * winuser.h 不提供 ⇒ C2065 构建失败。这里就地补常量而不抬高
 * _WIN32_WINNT：抬高版本宏会让 windows.h 暴露 Vista+ 的额外成员/结构
 * 布局，影响面覆盖整个归一化单元（曾实测窗口程序启动后立即 abort，
 * 退出码 3）。0x4000 是 winuser.h 中 MOD_NOREPEAT 的固定值，Win7 之前
 * 的系统对未知修饰位只做忽略，行为安全。 */
#ifndef MOD_NOREPEAT
#define MOD_NOREPEAT 0x4000
#endif

#include "XWindow.h"
#include "XWindow_Protected.h" /* CSD 抑制位读取（XWindow_isCsdFrameSuppressed，仅供平台层/内部实现）。 */
#include "XWindowRotation.h" /* 内容旋转像素下标换算（与 posix 上屏/输入同源 inline）。 */
#include "XWindowSystemInterface.h"
#include "XWindowEvent.h"
#include "XGuiApplication.h"
#include "XCursor.h" /* XCursor 平台光标后端钩子表（本文件光标后端节，受 XCURSOR_ON 约束）。 */
#include "XSystem.h"
#include "XClipboard.h"
#include "XImage.h"
#include "XPixmap.h"
#include "XString.h"
#include "XGeometry.h"
#include "XMemory.h"
#include "XAbstractNetIoRing.h"
#include <windows.h>
#if XACCESSIBLE_ON && XPLATFORMACCESSIBILITY_UIA_ON
/* 2026-12-12 Windows 批次：UIA 根 provider 入口（定义在
 * XPlatformAccessibility_win32.c；该单元只在 Windows + UIA 开时编译）。
 * 不在公共头暴露 HWND 类型（公共层禁含 windows.h）。 */
bool XPlatformAccessibilityWin32_handleGetObject(HWND hwnd, WPARAM wParam,
                                                 LPARAM lParam,
                                                 LRESULT* outResult);
#endif
#include <imm.h>
#include <shellapi.h>
#include <string.h>
#include <math.h>  /* isfinite：present 1:1 闸与公共层 xbs_backingStoreDpr 同式前置（B-3）。 */

#if XAbstractNetIoRing_ON
/* 主循环双源等待：IOCP 端口句柄与 processReady（与 POSIX 端
 * waitForEvents 的 X11 fd + ring fd 双源 poll 语义镜像）。本头自带
 * windows.h 守卫，CXinYueConfig 经 XGuiConfig -> XGuiConfig.h 可见。 */
#include "XNetIoRingWin32.h"
#endif

#ifndef XGUI_BACKINGSTORE_IMAGE_FORMAT_RGB16
/* XGuiConfig 统一定义，此处兜底供独立编译。 */
#define XGUI_BACKINGSTORE_IMAGE_FORMAT_RGB16 0
#endif

/* 上屏表面每像素字节数：ARGB32=4、RGB16(565)=2。缓冲内像素编码由绘制
   内核负责写入，本层只把字节按对应 bpp 的 DIB 语义交给 GDI，不做任何
   颜色转换（对标 QWindowsBackingStore 的图像格式跟随策略）。 */
#if XGUI_BACKINGSTORE_IMAGE_FORMAT_RGB16
#define XPWN_PIXEL_BYTES 2u
/* GDI 对 16bpp DIB 同样按 DWORD 对齐取行；此宏与公共层
   XImageFormat_bytesPerLine(width, XImageFormat_RGB16) 的 4 字节行
   对齐规则一致，保证重排后目标行距与 GDI 读取语义吻合。 */
#define XPWN_DIB_ROW_STRIDE(pixelWidth) \
    ((((size_t)(pixelWidth) * XPWN_PIXEL_BYTES) + 3u) & ~(size_t)3u)
#else
#define XPWN_PIXEL_BYTES 4u
#define XPWN_DIB_ROW_STRIDE(pixelWidth) \
    ((size_t)(pixelWidth) * XPWN_PIXEL_BYTES)
#endif

/** @brief 进程内原生窗口注册表容量（静态表，单线程使用）。 */
#define XPWN_MAX_WINDOWS 64

/** @brief 本后端登记的原生窗口类名（宽字符，进程内唯一）。 */
#define XPWN_CLASS_NAME L"XinYueCNativeWindowClass"

/** @brief 原生窗口注册表槽位（HWND 与公共 XWindow 对象双向登记）。 */
typedef struct XWNPendingEntry
{
    HWND m_hwnd;         /**< Win32 原生窗口句柄（NULL 表示空槽）。 */
    XWindow* m_window;   /**< 公共窗口对象借用指针；槽位为空时 NULL。 */
    XRect m_client;      /**< 最近一次记录的客户端屏幕几何（逻辑口径：
                              物理 ÷dpr，与框架几何同空间；setGeometry 去重
                              与 WM_SIZE 回写共用同一 round 函数，R8-③）。 */
    bool m_visible;      /**< WM_SHOWWINDOW 最后记录的映射状态。 */
    bool m_mouseInside;  /**< 指针是否位于客户区内（进入/离开追踪，Win32 无原生 enter 消息）。 */
    WNDPROC m_oldProc;   /**< 外部窗口子类化前的过程；内部窗口为 NULL。 */
    HCURSOR m_hcursor;   /**< 框架侧生效光标（LoadCursorW 共享句柄，不销毁）。 */
    bool m_cursorSet;    /**< 框架是否已接管窗口光标（WM_SETCURSOR 分流键）。 */
    int m_appliedRotation; /**< 最近一次落地几何所用内容旋转角（0/90/180/
                              270；setGeometry 去重第二维——角变而逻辑几何
                              相等（0↔180）时仍须重落一次几何/重绘。 */
    int m_presentLogW;     /**< 最近一次 present 的逻辑帧宽（0=尚无 present，
                              输入 R⁻¹ 优先基准，与 present 严格同源——
                              0↔90/270 换向原生 footprint 不变、无 WM_SIZE，
                              m_client 会停在旧角口径，账本不可依赖）。 */
    int m_presentLogH;     /**< 最近一次 present 的逻辑帧高（同上）。 */
    int m_presentRot;      /**< 最近一次 present 的有效内容旋转角（同上；
                              输入按「所见即所点」对上屏帧反查，换向过渡期
                              （角已改、新帧未 present）点击落在旧帧口径，
                              与可见内容一致而非与控件树一致——过渡仅一帧）。 */
    bool m_fullscreenApplied; /**< 平台侧真全屏生效中（setWindowState 只
                              保存/恢复一次，重复同步幂等）。 */
    DWORD m_savedFsStyle;  /**< 进全屏前的 GWL_STYLE（退出恢复用）。 */
    WINDOWPLACEMENT m_savedFsPlacement; /**< 进全屏前的窗口状态（退出恢复
                              用；showCmd 退出时改写 SW_SHOWNORMAL，不隐性
                              改可见性/最大化态，状态机归框架管）。 */
#if XSCREEN_ON
    XScreen* m_screen;   /**< 后端侧指派屏簿记（非 dpr 缓存——dpr 单源仍是
                              XWindow_devicePixelRatio）；NULL=尚未指派。
                              【R20 生命周期】create/attachForeign 置 NULL、
                              destroy 与 WM_NCDESTROY 清零链增补、屏移除压实
                              后复查——复用槽陈旧非 NULL 使 outboundDpr 误走
                              「已指派」分支读到新框架对象缺省 1.0（对照
                              m_oldProc 槽位投毒前科，见 destroy 清零链注）。 */
#endif
} XWNPendingEntry;

/** @brief 每进程 Win32 连接状态。 */
static HINSTANCE g_xpwnInstance;          /**< 进程实例句柄（GetModuleHandleW(NULL)）。 */
static bool g_xpwnClassRegistered;        /**< 窗口类是否已注册（幂等标志）。 */
static bool g_xpwnQuitReceived;           /**< 已收到 WM_QUIT（只记录不派发）。 */
static XWNPendingEntry g_xpwnEntries[XPWN_MAX_WINDOWS]; /**< 窗口注册表。 */

/* [台账 §B12 2026-11-15] 平台原生快捷键（RegisterHotKey）热键表。表体与
 * 查表辅助放在这里（WndProc 定义在前、收 WM_HOTKEY 时要用），抓取/释放
 * 的公共入口在文件后段「平台原生快捷键」节。 */
typedef struct XpwHotkeyEntry
{
    int m_id;                    /**< RegisterHotKey 的热键 id（0 = 空槽）。 */
    int m_key;                   /**< 公共键码。 */
    XKeyboardModifiers m_modifiers; /**< 公共修饰位。 */
    XWindow* m_window;           /**< 归属窗口借用指针（可为 NULL）。 */
    int m_refCount;              /**< 引用计数。 */
    bool m_enabled;              /**< 启用位（false 时命中不派发）。 */
} XpwHotkeyEntry;

/** @brief 热键表容量。 */
#define XPWN_HOTKEY_MAX 64
/** @brief 热键表（进程内唯一 GUI 线程）。 */
static XpwHotkeyEntry g_xpwnHotkeys[XPWN_HOTKEY_MAX];

/** @brief 按热键 id 反查槽位；未找到返回 -1。 */
static int xpwn_findHotkeySlotById(int id)
{
    int i;
    if (id == 0) return -1;
    for (i = 0; i < XPWN_HOTKEY_MAX; ++i) {
        if (g_xpwnHotkeys[i].m_id == id) return i;
    }
    return -1;
}

/** @brief 查热键槽位（键码 + 修饰位）；未找到返回 -1。 */
static int xpwn_findHotkeySlot(int key, XKeyboardModifiers modifiers)
{
    int i;
    for (i = 0; i < XPWN_HOTKEY_MAX; ++i) {
        if (g_xpwnHotkeys[i].m_id == 0) continue;
        if (g_xpwnHotkeys[i].m_key == key &&
            g_xpwnHotkeys[i].m_modifiers == modifiers)
            return i;
    }
    return -1;
}

#if XCLIPBOARD_ON
/** @brief 剪贴板专用隐藏窗口（属主 + 监听宿主；定义见剪贴板后端节）。 */
static HWND g_xpwnClipHwnd;
/** @brief 剪贴板外部认领处理（WM_CLIPBOARDUPDATE；定义见剪贴板后端节）。 */
static void xpwn_clipHandleClipboardUpdate(void);
#endif /* XCLIPBOARD_ON */

/** @brief 把系统 UTF-16 输入法文本转成临时 UTF-8 串（调用方负责释放）。 */
static char* xpwn_imeUtf8(const wchar_t* text, int wcharCount)
{
    char* utf8;
    int bytes;
    if (!text || wcharCount <= 0) return NULL;
    bytes = WideCharToMultiByte(CP_UTF8, 0, text, wcharCount,
                                NULL, 0, NULL, NULL);
    if (bytes <= 0) return NULL;
    utf8 = (char*)XMalloc_Hybrid((size_t)bytes + 1u);
    if (!utf8) return NULL;
    if (WideCharToMultiByte(CP_UTF8, 0, text, wcharCount, utf8, bytes,
                            NULL, NULL) != bytes) {
        XFree_Hybrid(utf8);
        return NULL;
    }
    utf8[bytes] = '\0';
    return utf8;
}

/** @brief 读取 WM_IME_COMPOSITION 指定的 UTF-16 组合/提交字符串。 */
static char* xpwn_imeCompositionString(HIMC context, DWORD index)
{
    LONG bytes;
    wchar_t* wide;
    char* utf8;
    if (!context) return NULL;
    bytes = ImmGetCompositionStringW(context, index, NULL, 0);
    if (bytes <= 0) return NULL;
    wide = (wchar_t*)XMalloc_Hybrid((size_t)bytes + sizeof(wchar_t));
    if (!wide) return NULL;
    if (ImmGetCompositionStringW(context, index, wide, (DWORD)bytes) != bytes) {
        XFree_Hybrid(wide);
        return NULL;
    }
    wide[bytes / (LONG)sizeof(wchar_t)] = L'\0';
    utf8 = xpwn_imeUtf8(wide, bytes / (LONG)sizeof(wchar_t));
    XFree_Hybrid(wide);
    return utf8;
}

/** @brief 把 WM_DROPFILES 的路径集合转成 text/uri-list UTF-8 载荷。 */
static char* xpwn_dropFilesUriList(HDROP drop)
{
    UINT count;
    UINT i;
    size_t used = 0;
    size_t capacity = 1;
    char* result;
    count = DragQueryFileW(drop, 0xffffffffu, NULL, 0);
    for (i = 0; i < count; ++i) {
        UINT length = DragQueryFileW(drop, i, NULL, 0);
        capacity += (size_t)length * 4u + 12u;
    }
    result = (char*)XMalloc_Hybrid(capacity);
    if (!result) return NULL;
    result[0] = '\0';
    for (i = 0; i < count; ++i) {
        UINT length = DragQueryFileW(drop, i, NULL, 0);
        wchar_t* path = (wchar_t*)XMalloc_Hybrid(((size_t)length + 1u) * sizeof(wchar_t));
        char* utf8;
        if (!path) continue;
        DragQueryFileW(drop, i, path, length + 1u);
        utf8 = xpwn_imeUtf8(path, (int)length);
        XFree_Hybrid(path);
        if (!utf8) continue;
        if (used + strlen(utf8) + 10u >= capacity) {
            XFree_Hybrid(utf8);
            break;
        }
        XMemcpy(result + used, "file:///", 8u);
        used += 8u;
        XMemcpy(result + used, utf8, strlen(utf8));
        used += strlen(utf8);
        result[used++] = '\r';
        result[used++] = '\n';
        result[used] = '\0';
        XFree_Hybrid(utf8);
    }
    return result;
}

/* ==================== 内部工具 ==================== */

/** @brief 空槽查找；注册表满时返回 NULL。 */
static XWNPendingEntry* xpwn_findFreeSlot(void)
{
    size_t i;
    for (i = 0; i < XPWN_MAX_WINDOWS; ++i) {
        if (g_xpwnEntries[i].m_hwnd == NULL) return &g_xpwnEntries[i];
    }
    return NULL;
}

/** @brief 按公共窗口对象查找已登记槽位。 */
static XWNPendingEntry* xpwn_findByXWindow(const XWindow* window)
{
    size_t i;
    if (!window) return NULL;
    for (i = 0; i < XPWN_MAX_WINDOWS; ++i) {
        if (g_xpwnEntries[i].m_window == window) return &g_xpwnEntries[i];
    }
    return NULL;
}

/** @brief 按 HWND 查找槽位。 */
static XWNPendingEntry* xpwn_findByNativeWindow(HWND hwnd)
{
    size_t i;
    if (!hwnd) return NULL;
    for (i = 0; i < XPWN_MAX_WINDOWS; ++i) {
        if (g_xpwnEntries[i].m_hwnd == hwnd) return &g_xpwnEntries[i];
    }
    return NULL;
}

/** @brief 将未处理消息转回外部窗口原过程；内部窗口使用默认过程。 */
static LRESULT xpwn_callPreviousProc(const XWNPendingEntry* entry, HWND hwnd,
                                     UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (entry && entry->m_oldProc)
        return CallWindowProcW(entry->m_oldProc, hwnd, msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

/** @brief 窗口过程前向声明（xpwn_ensureInstance 的 RegisterClassExW 需要）。 */
static LRESULT CALLBACK xpwn_wndProc(HWND hwnd, UINT msg,
                                     WPARAM wParam, LPARAM lParam);

/* ==================== 进程 DPI 感知（PMv2 回退链 + R7 反查 + 退出开关） ====================
 * 未声明感知时窗口消息坐标为系统虚拟化口径（96 基准位图拉伸，与被虚拟
 * 化的 GetDeviceCaps 返回值一致）；声明 PerMonitorV2 后全部 WM 消息坐标
 * 变每监视器物理像素，入框/出框换算见本文件 xpwn_nativeRectToLogical 等。
 * 【时序契约（R19）】全部 HWND/DC 创建点——xpwn_ensureInstance 链（原生
 * 窗口/剪贴板窗）、xpwn_screensInit 屏幕枚举 DC、XPlatformGraphics_win32
 * 离屏渲染窗——必须先经 xpwn_dpiAwarenessInit 完成声明：首个窗口创建会
 * 锁死进程感知态，之后声明静默失效。 */

/** @brief WM_DPICHANGED 消息号（winuser.h 需 _WIN32_WINNT >= 0x0603，本地兜底）。 */
#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0
#endif

/** @brief Shcore 感知 API 常量（不引入 shcore.h，动态装载用本地兜底）。 */
#ifndef MDT_EFFECTIVE_DPI
#define MDT_EFFECTIVE_DPI 0
#endif
#ifndef PROCESS_PER_MONITOR_DPI_AWARE
#define PROCESS_PER_MONITOR_DPI_AWARE 2
#endif

/** @brief DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 句柄值 -4（Win10
 *         1703+；winuser.h 声明同样需高版本宏，本地兜底）。 */
#ifndef DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
#define DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 ((HANDLE)-4)
#endif

/** @brief DPI_AWARENESS 枚举的 PER_MONITOR_AWARE 取值（R7 反查判据）。 */
#define XPWN_DPI_AWARENESS_PER_MONITOR 2

/**
 * @brief      退出开关 XPWN_DPI_AWARENESS 读取（静态缓存一次，读取纪律同
 *             XGPU_PRESENT_MICRO，见 xpwn_windowExStyle 注）。
 * @details    2026-10-05 缺省翻转为 "unaware"（像素风自绘 UI 的 Windows
 *             生态标准做法，86Box 同款）：像素级自绘 UI 在分数缩放
 *             （125%/150%）下声明 PMv2 会让字形按 1.25 原生渲染——1px
 *             设计笔画在 20px 字形里 1px/2px 混用，同字内线条粗细不一。
 *             unaware 下帧缓冲恒 800×600 原生分辨率，DWM 整体拉伸呈现，
 *             内容与 100% 缩放逐位同源。
 *             "permonitorv2"=显式选择新行为（声明感知 + 全链换算，高分
 *             屏原生清晰度诉求用）；未设 = unaware。
 */
static int xpwn_dpiAwarenessRequested(void)
{
    static int requested = -1;
    if (requested < 0)
    {
        const char* v = XSystem_environment("XPWN_DPI_AWARENESS");
        requested = (v && strcmp(v, "permonitorv2") == 0) ? 1 : 0;
    }
    return requested;
}

/** @brief 进程感知态缓存：<0 未初始化；0=未感知（dpr=1 旧链）；1=已感知。 */
static int g_xpwnDpiAwareness = -1;

/**
 * @brief      进程 DPI 感知一次性声明（XPWN_DPI_AWARENESS 退出开关）。
 * @details    PMv2 优先（Win10 1703+，GetProcAddress 动态装载）；逐级回落
 *             shcore SetProcessDpiAwareness(PER_MONITOR_AWARE) → user32
 *             SetProcessDPIAware（SYSTEM_AWARE）。
 *             【声明失败 ≠ 未感知（R7）】E_ACCESSDENIED 两种成因：本进程
 *             已设置过（无害），或 EXE 清单/兼容性设置已声明感知——必须
 *             反查真实态收口：GetAwarenessFromDpiAwarenessContext(
 *             GetThreadDpiAwarenessContext())（动态装载，不可用回落 shcore
 *             GetProcessDpiAwareness）；PER_MONITOR_AWARE(_V2) 按启用分支
 *             处理，SYSTEM_AWARE/UNAWARE 才走 dpr=1 旧链。结果进程级缓存。
 */
static void xpwn_dpiAwarenessInit(void)
{
    typedef BOOL(WINAPI* PFN_SetCtx)(HANDLE);
    typedef HANDLE(WINAPI* PFN_ThreadCtx)(void);
    typedef int(WINAPI* PFN_AwarenessFromCtx)(HANDLE);
    typedef HRESULT(WINAPI* PFN_SetAwareness)(int);
    typedef HRESULT(WINAPI* PFN_ProcessAwareness)(HANDLE, int*);
    PFN_SetCtx setContext;
    PFN_ThreadCtx threadContext;
    PFN_AwarenessFromCtx awarenessFromContext;
    PFN_SetAwareness setAwareness;
    PFN_ProcessAwareness processAwareness;
    HMODULE user32;
    HMODULE shcore;
    if (g_xpwnDpiAwareness >= 0) return;
    g_xpwnDpiAwareness = 0; /* 缺省未感知；下文各分支按实际结果收敛。 */
    if (!xpwn_dpiAwarenessRequested()) return; /* unaware 退出开关：旧行为。 */
    user32 = GetModuleHandleW(L"user32.dll");
    shcore = GetModuleHandleW(L"Shcore.dll");
    if (!shcore) shcore = LoadLibraryW(L"Shcore.dll");
    setContext = user32
                     ? (PFN_SetCtx)GetProcAddress(user32, "SetProcessDpiAwarenessContext")
                     : NULL;
    threadContext = user32
                        ? (PFN_ThreadCtx)GetProcAddress(user32, "GetThreadDpiAwarenessContext")
                        : NULL;
    awarenessFromContext = user32
                               ? (PFN_AwarenessFromCtx)GetProcAddress(
                                     user32, "GetAwarenessFromDpiAwarenessContext")
                               : NULL;
    setAwareness = shcore
                       ? (PFN_SetAwareness)GetProcAddress(shcore, "SetProcessDpiAwareness")
                       : NULL;
    processAwareness = shcore
                           ? (PFN_ProcessAwareness)GetProcAddress(shcore, "GetProcessDpiAwareness")
                           : NULL;
    /* 1) PMv2（Win10 1703+）。 */
    if (setContext &&
        setContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) {
        g_xpwnDpiAwareness = 1;
        return;
    }
    /* 2) shcore：PER_MONITOR_AWARE（Win8.1+）。声明失败（含 E_ACCESSDENIED
       ——已设置过/清单已声明）落 R7 反查。 */
    if (setAwareness &&
        SUCCEEDED(setAwareness(PROCESS_PER_MONITOR_DPI_AWARE))) {
        g_xpwnDpiAwareness = 1;
        return;
    }
    /* 3) 最低回落 SYSTEM_AWARE（无更高声明路径的旧系统；坐标仍为系统
       虚拟化口径，R7 定版：非 PER_MONITOR 一律按未感知 dpr=1 旧链）。 */
    if (user32) (void)SetProcessDPIAware();
    /* R7 反查真实态收口。 */
    if (threadContext && awarenessFromContext) {
        if (awarenessFromContext(threadContext()) ==
            XPWN_DPI_AWARENESS_PER_MONITOR)
            g_xpwnDpiAwareness = 1;
        return;
    }
    if (processAwareness) {
        int awareness = 0;
        if (SUCCEEDED(processAwareness(NULL, &awareness)) &&
            awareness == (int)PROCESS_PER_MONITOR_DPI_AWARE)
            g_xpwnDpiAwareness = 1;
    }
}

/** @brief 进程是否已按每监视器口径感知（进程级缓存；惰性触发声明）。 */
static bool xpwn_dpiAwarenessEnabled(void)
{
    if (g_xpwnDpiAwareness < 0) xpwn_dpiAwarenessInit();
    return g_xpwnDpiAwareness > 0;
}

#if XCURSOR_ON
/** @brief 光标后端注册前向声明（定义见光标后端节；xpwn_ensureInstance
 *  在连接建好后调用一次）。 */
static void xpwn_cursorBackendInstall(void);
#endif /* XCURSOR_ON */

/** @brief 建立进程级 Win32 连接（幂等；注册窗口类失败即整体不可用）。 */
static bool xpwn_ensureInstance(void)
{
    WNDCLASSEXW wc;
    if (g_xpwnInstance && g_xpwnClassRegistered) return true;
    /* R19 时序契约：本函数链覆盖三个 HWND/DC 创建点之一（原生窗口/
       剪贴板窗），感知声明必须先于窗口类注册完成。 */
    xpwn_dpiAwarenessInit();
    g_xpwnInstance = GetModuleHandleW(NULL);
    if (!g_xpwnInstance) return false;
    if (g_xpwnClassRegistered) return true;
    XMemset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS; /* CS_DBLCLKS：接收双击系列消息。 */
    wc.lpfnWndProc = xpwn_wndProc;
    wc.hInstance = g_xpwnInstance;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    /* 窗口类图标：取 exe 资源首个图标（.rc `1 ICON` 惯例，与资源管理
       器/任务栏同图源，对标 Qt win32 模板把图标编进 rc 后类注册即得）。
       无图标资源的工程 LoadIconW 返回 NULL，注册照旧（系统通用图标
       回落，与未接资源行为一致）。 */
    wc.hIcon = LoadIconW(g_xpwnInstance, (LPCWSTR)(uintptr_t)1);
    wc.hIconSm = wc.hIcon;
    wc.hbrBackground = NULL; /* 自绘窗口：不占用系统画刷，避免擦除闪烁。 */
    wc.lpszClassName = XPWN_CLASS_NAME;
    if (!RegisterClassExW(&wc)) {
        /* ERROR_CLASS_ALREADY_EXISTS：同一进程注册两次视为成功（幂等）。 */
        if (GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    }
    g_xpwnClassRegistered = true;
#if XCURSOR_ON
    /* 光标后端注册：连接（窗口类）建好后 XCursor 的 pos/setPos/窗口
       光标接口即走真实 Win32 通道（GetCursorPos/SetCursorPos/SetCursor，
       对标 posix 连接建好后的 xpwn_cursorBackendInstall）；本函数幂等，
       仅首次注册成功路径到达此处。 */
    xpwn_cursorBackendInstall();
#endif /* XCURSOR_ON */
    return true;
}

/** @brief 取窗口客户区域屏幕几何（【物理像素口径】：PMv2 下虚拟桌面坐标
 *         为每监视器物理像素；÷dpr 出框见 xpwn_nativeRectToLogical 调用
 *         点。XWindow 几何语义：客户区坐标即窗口位置）。 */
static bool xpwn_getClientGeometry(HWND hwnd, XRect* out)
{
    RECT rc;
    POINT pt;
    if (!hwnd || !out) return false;
    if (!GetClientRect(hwnd, &rc)) return false;
    pt.x = 0;
    pt.y = 0;
    if (!ClientToScreen(hwnd, &pt)) return false;
    out->x = pt.x;
    out->y = pt.y;
    out->width = rc.right - rc.left;
    out->height = rc.bottom - rc.top;
    return true;
}

/* ==================== dpr 换算（物理 = 逻辑 × dpr，全链同一 round） ==================== */

/** @brief 换算取整：几何出框/入框/去重记账/WM_SIZE 回写全链唯一 round
 *         函数（R8-③），dpr==1.0f 直通。 */
static int xpwn_dprRound(float value)
{
    return (int)(value >= 0.0f ? value + 0.5f : value - 0.5f);
}

/** @brief 逻辑 → 物理（×dpr；dpr==1.0f 直通）。 */
static int xpwn_dprMul(int value, float dpr)
{
    return dpr == 1.0f ? value : xpwn_dprRound((float)value * dpr);
}

/** @brief 物理 → 逻辑（÷dpr；dpr==1.0f 直通）。 */
static int xpwn_dprDiv(int value, float dpr)
{
    return dpr == 1.0f ? value : xpwn_dprRound((float)value / dpr);
}

/** @brief 每监视器有效 DPI → dpr（两位小数吸附：96→1.0、120→1.25、
 *         144→1.5；非法/亚 1.0 回落 1.0 直通——F3 守卫口径不支持缩小）。
 *         强制 DPI（XGUI_FORCE_DPI>0）：经统一切口替换原生读数
 *         （调试/特定屏放大，XPlatformScreen_applyDpiOverride）。 */
static float xpwn_dprFromDpi(int dpi)
{
    float raw;
    float snapped;
    if (dpi <= 0) return XPlatformScreen_applyDpiOverride(1.0f);
    raw = (float)dpi / 96.0f;
    snapped = (float)((int)(raw * 100.0f + 0.5f)) / 100.0f;
    return XPlatformScreen_applyDpiOverride(snapped >= 1.0f ? snapped : 1.0f);
}

/** @brief 物理矩形 → 逻辑（÷dpr；dpr==1.0f 原样直通）。 */
static XRect xpwn_nativeRectToLogical(const XRect* native, float dpr)
{
    XRect logical;
    logical.x = xpwn_dprDiv(native->x, dpr);
    logical.y = xpwn_dprDiv(native->y, dpr);
    logical.width = xpwn_dprDiv(native->width, dpr);
    logical.height = xpwn_dprDiv(native->height, dpr);
    return logical;
}

/** @brief 逻辑矩形 → 物理（×dpr；dpr==1.0f 原样直通）。 */
static XRect xpwn_logicalRectToNative(const XRect* logical, float dpr)
{
    XRect native;
    native.x = xpwn_dprMul(logical->x, dpr);
    native.y = xpwn_dprMul(logical->y, dpr);
    native.width = xpwn_dprMul(logical->width, dpr);
    native.height = xpwn_dprMul(logical->height, dpr);
    return native;
}

/* ==================== DPI/屏幕归属（定义见屏幕枚举节） ====================
 * 前向声明：窗口过程与几何出口先于定义使用；XSCREEN_ON 等裁剪配置下由
 * 同节空壳实现兜底（全链 dpr=1 直通）。 */
static float xpwn_dprForHwnd(HWND hwnd);
static float xpwn_outboundDpr(XWNPendingEntry* entry,
                              const XRect* requestedLogical);
static void xpwn_maintainScreenAssignment(XWNPendingEntry* entry);
static void xpwn_screenDpiChanged(HWND hwnd, UINT dpiX, UINT dpiY);
static void xpwn_screensRefresh(void);
static bool xpwn_primaryScreenNativeRect(RECT* out);
static float xpwn_primaryScreenDpr(void);
static void xpwn_mousePosToLogical(const XWNPendingEntry* entry, HWND hwnd,
                                   LPARAM lParam, bool isScreen,
                                   XPoint* position, XPoint* globalPosition);

/** @brief 把按窗口样式调整后的窗口矩形转换为客户端恰好等于目标几何。 */
static DWORD xpwn_windowExStyle(const XWindow* window);

/**
 * @brief      无边框窗（CSD 抑制/FramelessWindowHint）的原生样式。
 * @details    WS_POPUP 去除原生装饰；任务栏集成三件套照常携带：
 *             WS_MINIMIZEBOX 是 Win32 任务栏「点击任务栏按钮=最小化前台
 *             窗」切换的判定位（shell 按 GetWindowLong(GWL_STYLE) 位测决
 *             定是否投递 SC_MINIMIZE；缺位时点击只激活不最小化——mpv
 *             w32_common.c 同注 "WS_MINIMIZEBOX is required for minimizing
 *             from the taskbar to work"，Qt 无边框窗同款问题 QTBUG-8361；
 *             还原路径不查该位，故症状恰为「可还原、不可最小化」）；
 *             WS_SYSMENU/WS_MAXIMIZEBOX 让任务栏右键系统菜单（还原/移动/
 *             最小化/最大化/关闭）与原生应用一致，选择项经
 *             WM_SYSCOMMAND→DefWindowProc 落到既有 WM_CLOSE/WM_SIZE 通路。
 *             三位在无 WS_CAPTION 的窗口上无可见装饰、不参与
 *             AdjustWindowRectEx 外框换算，几何账本零扰动。
 */
#define XPWN_FRAMELESS_STYLE \
    (WS_POPUP | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX)

/** @brief 取窗口原生样式（创建/动态落地共用单一来源；客户端区恰好等
 *         于目标几何的换算见 xpwn_adjustWindowRect）。 */
static DWORD xpwn_windowStyle(const XWindow* window)
{
    DWORD style = WS_OVERLAPPEDWINDOW;
    /* 瞬态弹层族（与 posix 后端创建期的 override-redirect 判定同族：
       Popup/ToolTip/SplashScreen）：原生样式 WS_POPUP 无边框，绕过原生
       装饰与摆放。此前 Win32 端漏配 ToolTip——XToolTip 已显式设
       XWindowType_ToolTip（X11 端正常，落 _NET_WM_WINDOW_TYPE_TOOLTIP），
       Windows 端却落到 WS_OVERLAPPEDWINDOW→提示弹层带整条标题栏（最小/
       最大化/关闭钮）与厚边框上屏。对标 Qt::ToolTip（QWindowsWindow::
       setWindow：Tooltip/Splash 同走 WS_POPUP）。 */
    if (window && (XWindow_type(window) == XWindowType_Popup ||
                   XWindow_type(window) == XWindowType_ToolTip ||
                   XWindow_type(window) == XWindowType_SplashScreen))
        return WS_POPUP;
    /* CSD 激活（框架自绘标题栏接管，标记经 XWindow_setCsdFrameSuppressed
     * 置位）时按无边框组装：WS_POPUP 去除 WS_CAPTION/WS_THICKFRAME，
     * 抑制原生 WM 装饰、消除双重标题栏（对标 posix 管线创建期把
     * FramelessWindowHint 强制折入装饰组装；Qt 无边框窗同为 WS_POPUP）。
     * 缩放/拖拽由装饰层自有缩放区接管（XWindowDecoration xwd_resize-
     * ZoneAt），任务栏/Alt-Tab 不受 WS_POPUP 影响（对标 Qt 无边框窗仍
     * 受 WM 管理语义）；无边框最大化的工作区钳制见 wndProc WM_GETMINMAXINFO。
     * 任务栏集成三件套（含「点击任务栏按钮最小化」判定位 WS_MINIMIZEBOX）
     * 见 XPWN_FRAMELESS_STYLE——纯 WS_POPUP 缺位时任务栏点击不最小化
     * （2026-10-29 用户实测）。 */
    if (window && XWindow_isCsdFrameSuppressed(window))
        return XPWN_FRAMELESS_STYLE;
    /* 无边框提示（用户口径「显示边框」取消勾选）：与 CSD 抑制同款组装
       ——WS_POPUP 去除 WS_CAPTION/WS_THICKFRAME，原生装饰整体消失。此前
       本支只看 CSD 抑制位，FramelessWindowHint 在 Windows 上被静默忽略：
       取消边框后原生标题栏仍在，与框架自绘条并存 = 用户实测的双标题栏。
       判定读窗口侧 flags（XWindow_setFlags 先于本函数落位，见
       XWidget_setWindowFlags 调用序）。任务栏集成三件套同上。 */
    if (window && (XWindow_flags(window) &
                   (XWindowFlags)XWindowType_FramelessWindowHint))
        return XPWN_FRAMELESS_STYLE;
    if (window && XWindow_type(window) == XWindowType_Tool)
    {
        /* 对标 Qt::Tool（qdockwidget.cpp:1203 浮动停靠面板窗口旗标）：
           工具窗 = 普通框架去掉最小/最大化盒，原生标题只剩关闭钮。 */
        style &= ~(WS_MINIMIZEBOX | WS_MAXIMIZEBOX);
        return style;
    }
    /* 对标 Qt::MSWindowsFixedSizeDialogHint（QWindowsWindow::setWindow
       * 的固定尺寸对话框映射）：固定尺寸对话框 hint 去掉可拖拽改尺寸
       的厚边框与最大化盒，保留标题栏/系统菜单/关闭钮——消息盒默认
       hint 含此位（qmessagebox.cpp:838），拖拽边框不得改变尺寸。 */
    if (window && (XWindow_flags(window) &
                   (XWindowFlags)XWindowType_MSWindowsFixedSizeDialogHint))
        style &= ~(WS_THICKFRAME | WS_MAXIMIZEBOX);
    return style;
}

static void xpwn_adjustWindowRect(const XWindow* window,
                                  const XRect* geometry, RECT* rc)
{
    DWORD style;
    DWORD exStyle;
    if (!geometry || !rc) return;
    rc->left = geometry->x;
    rc->top = geometry->y;
    rc->right = geometry->x + geometry->width;
    rc->bottom = geometry->y + geometry->height;
    style = xpwn_windowStyle(window);
    /* exStyle 必须与建窗一致：WS_EX_TOOLWINDOW 工具窗标题高度小于普通
       标题，传 0 会按普通标题扩边，客户区比请求矮一截。 */
    exStyle = xpwn_windowExStyle(window);
    AdjustWindowRectEx(rc, style, FALSE, exStyle);
}

/** @brief 把矩形裁剪到图像范围；空矩形返回 false。 */
static bool xpwn_clipRectToImage(const XRect* rect, int w, int h, XRect* out)
{
    int x0, y0, x1, y1;
    if (!rect || !out) return false;
    if (rect->width <= 0 || rect->height <= 0) return false;
    x0 = rect->x;                  y0 = rect->y;
    x1 = rect->x + rect->width;    y1 = rect->y + rect->height;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > w) x1 = w;
    if (y1 > h) y1 = h;
    if (x1 <= x0 || y1 <= y0) return false;
    out->x = x0; out->y = y0;
    out->width = x1 - x0; out->height = y1 - y0;
    return true;
}

/** @brief 同步标题到原生窗口（UTF-8 -> UTF-16 -> SetWindowTextW）。 */
static void xpwn_applyTitle(HWND hwnd, const XString* title)
{
    const uint16_t* utf16;
    if (!hwnd) return;
    utf16 = title ? XString_toUtf16(title) : NULL;
    SetWindowTextW(hwnd, (LPCWSTR)(utf16 ? utf16 : L""));
}

/* ==================== 光标后端（XCursor 平台钩子，对标 Qt QPlatformCursor） ====================
 * XCursor 公共层经 XCursor_applyToWindow/XCursor_clearForWindow 转发窗口
 * 光标应用/清除（XWidget::setCursor 生效链），XCursor_pos/XCursor_setPos
 * 转发进程级光标查询/定位；本节把四钩子落到 Win32 通道：
 * GetCursorPos/SetCursorPos 与 SetCursor（WM_SETCURSOR HTCLIENT 分流，
 * 见 xpwn_wndProc）。钩子表为静态存储期（XCursor_installPlatformBackend
 * 只保存指针，不拷贝）。 */
#if XCURSOR_ON

/**
 * @brief      XGui 光标形状 → Win32 系统光标映射（LoadCursorW 共享句柄）。
 * @details    逐项对齐 posix 后端 xpwn_cursorShapeToFontGlyph 的字形口径
 *             （同 Qt 形状表）：SizeBDiag→IDC_SIZENESW（"/"，同 posix
 *             XC_top_right_corner）、SizeFDiag→IDC_SIZENWSE（"\"，同 posix
 *             XC_top_left_corner）；SplitV→IDC_SIZENS、SplitH→IDC_SIZEWE
 *             按 Qt qwindowscursor.cpp:375-378 的 `vsplit_bits`（上下双
 *             箭头）/`hsplit_bits`（左右双箭头）语义："Split" 说的是
 *             **分割方向**（垂直分割条上下拖），不是拖动方向。Win32 系统
 *             光标集无原生 Split 族，取方向同义的 IDC_SIZENS/IDC_SIZEWE
 *             近似。【P0-11 2026-11-11】旧实现两 case 交叉（SplitV→
 *             IDC_SIZEWE）与 Qt 相反，已与 posix 端成对交换。
 *             OpenHand/ClosedHand/DragCopy/DragMove/DragLink 在 Win32 系统
 *             光标集内无原生对应，以 IDC_ARROW 近似（posix 端同为语义最
 *             近字形的近似口径）。LoadCursorW 返回进程共享句柄，归系统
 *             所有，无需也绝不可 DestroyCursor。Blank 返回 NULL：
 *             SetCursor(NULL) 即客户区隐藏光标。Bitmap/Custom 暂以
 *             IDC_ARROW 兜底（TODO 见 case 注）。
 * @param      shape 内置光标形状。
 * @return     共享 HCURSOR；Blank/加载失败返回 NULL。
 */
static HCURSOR xpwn_cursorHandleForShape(XCursorShape shape)
{
    switch (shape) {
    case XCursor_Arrow:        return LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    case XCursor_UpArrow:      return LoadCursorW(NULL, (LPCWSTR)IDC_UPARROW);
    case XCursor_Cross:        return LoadCursorW(NULL, (LPCWSTR)IDC_CROSS);
    case XCursor_Wait:         return LoadCursorW(NULL, (LPCWSTR)IDC_WAIT);
    case XCursor_IBeam:        return LoadCursorW(NULL, (LPCWSTR)IDC_IBEAM);
    case XCursor_SizeVer:      return LoadCursorW(NULL, (LPCWSTR)IDC_SIZENS);
    case XCursor_SizeHor:      return LoadCursorW(NULL, (LPCWSTR)IDC_SIZEWE);
    case XCursor_SizeBDiag:    return LoadCursorW(NULL, (LPCWSTR)IDC_SIZENESW); /* "/"（同 posix XC_top_right_corner）。 */
    case XCursor_SizeFDiag:    return LoadCursorW(NULL, (LPCWSTR)IDC_SIZENWSE); /* "\"（同 posix XC_top_left_corner）。 */
    case XCursor_SizeAll:      return LoadCursorW(NULL, (LPCWSTR)IDC_SIZEALL);
    case XCursor_SplitV:       return LoadCursorW(NULL, (LPCWSTR)IDC_SIZENS);   /* 上下双箭头（同 posix/Qt）。 */
    case XCursor_SplitH:       return LoadCursorW(NULL, (LPCWSTR)IDC_SIZEWE);   /* 左右双箭头（同 posix/Qt）。 */
    case XCursor_PointingHand: return LoadCursorW(NULL, (LPCWSTR)IDC_HAND);
    case XCursor_Forbidden:    return LoadCursorW(NULL, (LPCWSTR)IDC_NO);
    case XCursor_WhatsThis:    return LoadCursorW(NULL, (LPCWSTR)IDC_HELP);
    case XCursor_Busy:         return LoadCursorW(NULL, (LPCWSTR)IDC_APPSTARTING);
    /* 手型/拖拽系列：Win32 系统集无原生对应，取箭头近似（同 posix 的
       语义最近字形近似口径）。 */
    case XCursor_OpenHand:
    case XCursor_ClosedHand:
    case XCursor_DragCopy:
    case XCursor_DragMove:
    case XCursor_DragLink:     return LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    case XCursor_Blank:        return NULL; /* SetCursor(NULL)：客户区隐藏。 */
    /* TODO：Bitmap/Custom 经 CreateIconIndirect 由 XBitmap/XPixmap 构造
       真彩 HCURSOR（对标 posix xpwn_cursorAcquireBitmapCursor/
       xpwn_cursorAcquirePixmapCursor），暂以箭头兜底。 */
    case XCursor_Bitmap:
    case XCursor_Custom:       return LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    default:                   return LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    }
}

/**
 * @brief  内建精灵位图（2bit）→ 原生 HCURSOR（CreateIconIndirect）。
 * @details [2026-10-27 跨平台外形一致] 五款内建形状（Arrow/PointingHand/
 *          Cross/IBeam/Wait）在**所有平台画同一份位图素材**（公共层
 *          XCursor_swSpriteBitsFor）——Windows 侧不再映射 IDC_* 系统形状
 *          （各平台系统样式不一致），而是把与 fbdev/安卓软件精灵逐位
 *          相同的 2bit 素材转成 32bpp ARGB 色位图 + 单色 AND 掩码：
 *          v=0(透明)→alpha 0 + mask 位 1；v=1(黑)→BGR 0 + alpha 0xFF；
 *          v=2(白)→BGR 0xFF + alpha 0xFF。热点取素材表值。
 *          结果按形状槽缓存（进程常驻，不 DestroyCursor——与
 *          LoadCursorW 共享句柄同生命周期语义）。非内建形状返回 NULL，
 *          调用方回落系统形状映射。
 * @param   shape 目标形状。
 * @return  原生 HCURSOR；无内建位图/创建失败返回 NULL。
 */
static HCURSOR xpwn_cursorBuiltinSpriteCursor(XCursorShape shape)
{
    static HCURSOR s_cache[26];
    const uint8_t* bits;
    int w, h, hotX, hotY;
    int row;
    size_t maskLineBytes;
    unsigned char* colorBits;
    unsigned char* maskBits;
    HBITMAP hbmColor;
    HBITMAP hbmMask;
    ICONINFO info;
    HCURSOR cur;

    if ((int)shape < 0 || (int)shape >= 26) return NULL;
    if (s_cache[(int)shape]) return s_cache[(int)shape];
    bits = XCursor_swSpriteBitsFor(shape, &w, &h, &hotX, &hotY);
    if (!bits || w <= 0 || h <= 0) return NULL;

    colorBits = (unsigned char*)XMemory_malloc((size_t)w * (size_t)h * 4u,
                                               XCLASS_DEFAULT_MEMORY_TYPE);
    maskLineBytes = (size_t)((w + 15) / 16) * 2;   /* 单色位图行 WORD 对齐。 */
    maskBits = (unsigned char*)XMemory_malloc(maskLineBytes * (size_t)h,
                                              XCLASS_DEFAULT_MEMORY_TYPE);
    if (!colorBits || !maskBits) {
        if (colorBits) XFree_System(colorBits);
        if (maskBits) XFree_System(maskBits);
        return NULL;
    }
    XMemset(maskBits, 0, maskLineBytes * (size_t)h);
    for (row = 0; row < h; ++row) {
        int col;
        for (col = 0; col < w; ++col) {
            uint8_t v = bits[(size_t)row * (size_t)w + (size_t)col];
            unsigned char* px = colorBits +
                ((size_t)row * (size_t)w + (size_t)col) * 4u;
            unsigned char* mb = maskBits + (size_t)row * maskLineBytes +
                                (size_t)(col >> 3);
            unsigned char mbit = (unsigned char)(1u << (col & 7));
            if (v == 0) {
                px[0] = px[1] = px[2] = 0;
                px[3] = 0;                      /* 透明。 */
                *mb |= mbit;                    /* AND mask：1=透写。 */
            } else {
                unsigned char gray = (v == 2) ? 0xFF : 0x00;
                px[0] = gray;                   /* B */
                px[1] = gray;                   /* G */
                px[2] = gray;                   /* R */
                px[3] = 0xFF;                   /* A 实色。 */
            }
        }
    }
    hbmColor = CreateBitmap(w, h, 1, 32, colorBits);
    hbmMask = CreateBitmap(w, h, 1, 1, maskBits);
    XFree_System(colorBits);
    XFree_System(maskBits);
    if (!hbmColor || !hbmMask) {
        if (hbmColor) DeleteObject(hbmColor);
        if (hbmMask) DeleteObject(hbmMask);
        return NULL;
    }
    ZeroMemory(&info, sizeof(info));
    info.fIcon = FALSE;
    info.xHotspot = (DWORD)hotX;
    info.yHotspot = (DWORD)hotY;
    info.hbmMask = hbmMask;
    info.hbmColor = hbmColor;
    cur = CreateIconIndirect(&info);
    DeleteObject(hbmColor);
    DeleteObject(hbmMask);
    if (!cur) return NULL;
    s_cache[(int)shape] = cur;   /* 进程常驻（同 LoadCursorW 共享语义）。 */
    return cur;
}

static bool xpwn_cursorBackendQueryPos(int* x, int* y)
{
    POINT pt;
    if (!GetCursorPos(&pt)) return false;
    if (x) *x = pt.x;
    if (y) *y = pt.y;
    return true;
}

static bool xpwn_cursorBackendWarpPos(int x, int y)
{
    /* 全局（屏幕）坐标定位；失败（桌面切换/无输入桌面等）返回 false，
       由 XCursor_setPos 保持缓存值兜底（公共层契约）。 */
    return SetCursorPos(x, y) != 0;
}

/** @brief 槽位光标复位（清除语义）：解除框架接管并交还系统默认箭头。 */
static void xpwn_cursorResetEntry(XWNPendingEntry* entry)
{
    entry->m_hcursor = NULL;
    entry->m_cursorSet = false;
    SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_ARROW));
}

static bool xpwn_cursorBackendApplyWindowCursor(uintptr_t nativeWindowId,
                                                const XCursor* cursor)
{
    XWNPendingEntry* entry;
    XCursorShape shape;
    HCURSOR handle;
    if (nativeWindowId == 0) return false;
    entry = xpwn_findByNativeWindow((HWND)(void*)nativeWindowId);
    if (!entry) return false; /* 非本后端登记窗口（外部/已销毁）：静默失败。 */
    if (!cursor) {
        /* 无光标对象按清除语义：恢复默认箭头（XUndefineCursor 的
           Win32 等价）。 */
        xpwn_cursorResetEntry(entry);
        return true;
    }
    shape = XCursor_shape(cursor);
    /* [2026-10-27 跨平台外形一致] 内建位图形状优先用自绘原生光标
     * （与 fbdev/安卓软件精灵同一份素材），其余形状才映射系统光标。 */
    handle = xpwn_cursorBuiltinSpriteCursor(shape);
    if (!handle)
        handle = xpwn_cursorHandleForShape(shape);
    if (!handle && shape != XCursor_Blank)
        return false; /* LoadCursorW 失败（预定义共享光标几乎不失败）。 */
    entry->m_hcursor = handle;
    entry->m_cursorSet = true;
    /* 立即 SetCursor 生效：WM_SETCURSOR 仅在指针移动时派发，指针已在
       客户区内时这里即时切换；离开/进入后由 xpwn_wndProc 的 WM_SETCURSOR
       分流维持。 */
    SetCursor(handle); /* NULL=Blank 隐藏语义。 */
    return true;
}

static bool xpwn_cursorBackendClearWindowCursor(uintptr_t nativeWindowId)
{
    XWNPendingEntry* entry;
    if (nativeWindowId == 0) return false;
    entry = xpwn_findByNativeWindow((HWND)(void*)nativeWindowId);
    if (!entry) return false;
    xpwn_cursorResetEntry(entry);
    return true;
}

/** @brief XCursor 平台后端钩子表（静态存储期；后端只保存指针）。 */
static const XCursorPlatformBackend g_xpwnCursorBackend = {
    xpwn_cursorBackendQueryPos,
    xpwn_cursorBackendWarpPos,
    xpwn_cursorBackendApplyWindowCursor,
    xpwn_cursorBackendClearWindowCursor
};

/** @brief 连接建立后向 XCursor 注册平台光标后端（幂等）。 */
static void xpwn_cursorBackendInstall(void)
{
    XCursor_installPlatformBackend(&g_xpwnCursorBackend);
}

#endif /* XCURSOR_ON */

/* GPU 直通模式下每帧脏区 BitBlt/SetDIBitsToDevice（dpr>1 经 Stretch 系
   拉伸）直投窗口 DC（本文件
   xpwn_presentRect 与 XPlatformBackingStore_win32 的零拷贝路径）。未开
   DWM 双缓冲合成时，远程显示栈（RDP/OrayIdd）可在一次脏区提交中途取样
   窗口重定向表面，交互/切换页期间表现为整窗黑帧/旧帧闪烁。WS_EX_COMPOSITED
   让 DWM 经双重缓冲重定向表面合成自绘窗口，多次脏区提交对外呈原子整帧，
   是经典 BitBlt 闪烁根治手段。
   【默认关闭（2026-09-26 四波 S 路实锤回归）】本机 OrayIdd 虚拟显示 +
   AMD 22.20 驱动栈上 WS_EX_COMPOSITED 令窗口重定向表面不被合成——客户
   区整体透底（桌面像素外露，GPU/软件双模式同病，屏幕零渲染），换驱动或
   物理显示栈验证前不得默认启用；XGPU_WS_COMPOSITED=1 显式启用（物理机
   验证抗闪收益用）。与 XGPU_PRESENT_MAX_FPS 同族（呈现链路开关，静态
   缓存一次读取）。 */
static DWORD xpwn_windowExStyle(const XWindow* window)
{
    static int cached = -1;
    DWORD exStyle;
    if (cached < 0)
    {
        const char* v = XSystem_environment("XGPU_WS_COMPOSITED");
        cached = (v && v[0] == '1' && v[1] == '\0') ? 1 : 0;
    }
    exStyle = cached ? WS_EX_COMPOSITED : 0;
    /* 对标 Qt::Tool（QWidgetWindow 工具窗旗标映射）：工具窗口不进任务
       栏/Alt-Tab，标题条为细条仅含关闭钮（qdockwidget.cpp:1203 浮动
       停靠面板走此形态）。ToolTip 同族：提示弹层同样不进任务栏/
       Alt-Tab（WS_POPUP 分支已无标题，此位补齐 Qt ToolTip 语义）。 */
    if (window && (XWindow_type(window) == XWindowType_Tool ||
                   XWindow_type(window) == XWindowType_ToolTip))
        exStyle |= WS_EX_TOOLWINDOW;
    return exStyle;
}

/* ==================== 键鼠翻译工具（Win32 -> 无关键码） ==================== */

/** @brief 把 Win32 虚拟键码翻译为与平台无关的按键码（XKey 枚举或 ASCII 码位）。
 * @details 与 X11 后端共用同一套无关键码约定：可打印字符直接取 ASCII 码位
 *          （字母固定用大写，与 X11 键盘映射语义一致），特殊功能键按
 *          XKey 枚举映射，取值与 Qt::Key 对齐；无法识别的键返回 XKey_None。
 * @param vk     虚拟键码（WM_KEYDOWN/UP 的 wParam）。
 * @param lParam 与键消息配套的 lParam（扩展键位 0x01000000 用于区分
 *               小键盘回车与主键盘回车）。
 */
static int xpwn_translateKey(WPARAM vk, LPARAM lParam)
{
    switch (vk) {
    case 0x08: return XKey_Backspace;
    case 0x09: return XKey_Tab;
    case 0x0d: return (lParam & 0x01000000L) ? XKey_Enter : XKey_Return;
    case 0x1b: return XKey_Escape;
    case 0x2d: return XKey_Insert;
    case 0x2e: return XKey_Delete;
    case 0x24: return XKey_Home;
    case 0x23: return XKey_End;
    case 0x25: return XKey_Left;
    case 0x26: return XKey_Up;
    case 0x27: return XKey_Right;
    case 0x28: return XKey_Down;
    case 0x21: return XKey_PageUp;
    case 0x22: return XKey_PageDown;
    case 0x13: return XKey_Pause;
    case 0x2c: return XKey_Print;
    case 0x0c: return XKey_Clear;
    case 0x10: return XKey_Shift;
    case 0x11: return XKey_Control;
    case 0x12: return XKey_Alt;
    case 0x5b:
    case 0x5c: return XKey_Meta;          /* Win/Super。 */
    case 0x14: return XKey_CapsLock;
    case 0x90: return XKey_NumLock;
    case 0x91: return XKey_ScrollLock;
    case 0x20: return XKey_Space;
    /* OEM 标点：返回基础字形（不随 Shift 变化；按键身份与 Qt::Key 一致）。 */
    case 0xba: return XKey_Semicolon;
    case 0xbb: return XKey_Equal;
    case 0xbc: return XKey_Comma;
    case 0xbd: return XKey_Minus;
    case 0xbe: return XKey_Period;
    case 0xbf: return XKey_Slash;
    case 0xc0: return XKey_QuoteLeft;
    case 0xdb: return XKey_BracketLeft;
    case 0xdc: return XKey_Backslash;
    case 0xdd: return XKey_BracketRight;
    case 0xde: return XKey_Apostrophe;
    case 0xe2: return XKey_Backslash;     /* OEM102（欧洲布局）。 */
    /* 小键盘：数字/符号复用主键盘码位（KeypadModifier 由调用方补充）。 */
    case 0x60: return XKey_0;
    case 0x61: return XKey_1;
    case 0x62: return XKey_2;
    case 0x63: return XKey_3;
    case 0x64: return XKey_4;
    case 0x65: return XKey_5;
    case 0x66: return XKey_6;
    case 0x67: return XKey_7;
    case 0x68: return XKey_8;
    case 0x69: return XKey_9;
    case 0x6a: return XKey_Asterisk;
    case 0x6b: return XKey_Plus;
    case 0x6c: return XKey_Comma;         /* 分隔符（多为逗号）。 */
    case 0x6d: return XKey_Minus;
    case 0x6e: return XKey_Period;        /* 小数点。 */
    case 0x6f: return XKey_Slash;
    default:
        /* 功能键 F1..F24（VK_F1=0x70..VK_F24=0x87）。 */
        if (vk >= 0x70 && vk <= 0x87) return XKey_F1 + (int)(vk - 0x70);
        /* 基本 ASCII 字母/数字。 */
        if (vk >= 'A' && vk <= 'Z') return (int)vk;
        if (vk >= '0' && vk <= '9') return (int)vk;
        return XKey_None;
    }
}

/** @brief 查询当前全局修饰键状态为 XKeyboardModifiers。 */
static XKeyboardModifiers xpwn_translateModifiers(void)
{
    XKeyboardModifiers modifiers = XKeyboardModifier_NoModifier;
    if (GetKeyState(VK_SHIFT) & 0x8000) modifiers |= XKeyboardModifier_ShiftModifier;
    if (GetKeyState(VK_CONTROL) & 0x8000) modifiers |= XKeyboardModifier_ControlModifier;
    if (GetKeyState(VK_MENU) & 0x8000) modifiers |= XKeyboardModifier_AltModifier;
    if ((GetKeyState(VK_LWIN) & 0x8000) || (GetKeyState(VK_RWIN) & 0x8000))
        modifiers |= XKeyboardModifier_MetaModifier;
    return modifiers;
}

/** @brief 从鼠标消息 wParam 的 MK_* 位掩码翻译为按下按键集合。 */
static XMouseButton xpwn_translateButtons(WPARAM wParam)
{
    XMouseButton buttons = XMouseButton_NoButton;
    if (wParam & MK_LBUTTON) buttons |= XMouseButton_LeftButton;
    if (wParam & MK_MBUTTON) buttons |= XMouseButton_MiddleButton;
    if (wParam & MK_RBUTTON) buttons |= XMouseButton_RightButton;
    if (wParam & MK_XBUTTON1) buttons |= XMouseButton_BackButton;
    if (wParam & MK_XBUTTON2) buttons |= XMouseButton_ForwardButton;
    return buttons;
}

/** @brief 从 Win32 鼠标按键消息推导事件类型与触发按键。
 * @details 左/中/右三键按消息号直接确定；WM_XBUTTON* 的附加键由
 *          wParam 的 HIWORD（XBUTTON1=后退、XBUTTON2=前进）确定。
 * @param msg      消息号（WM_L/R/M/XBUTTON* 系列）。
 * @param wParam   消息附加参数（WM_XBUTTON* 的 HIWORD 为具体键）。
 * @param outButton 输出触发按键；无法识别时置 XMouseButton_NoButton。
 * @return 对应事件类型（按下/释放/双击）；无法识别时返回 XEVENT_TYPE_NONE。
 */
static XEventType xpwn_mouseMessageEvent(UINT msg, WPARAM wParam,
                                         XMouseButton* outButton)
{
    XEventType type = XEVENT_TYPE_NONE;
    XMouseButton button = XMouseButton_NoButton;
    switch (msg) {
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_LBUTTONDBLCLK:
        button = XMouseButton_LeftButton;
        break;
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
    case WM_RBUTTONDBLCLK:
        button = XMouseButton_RightButton;
        break;
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP:
    case WM_MBUTTONDBLCLK:
        button = XMouseButton_MiddleButton;
        break;
    case WM_XBUTTONDOWN:
    case WM_XBUTTONUP:
    case WM_XBUTTONDBLCLK:
        /* 附加键：HIWORD 为 XBUTTON1（后退）/XBUTTON2（前进）。 */
        button = (HIWORD(wParam) == XBUTTON1)
                     ? XMouseButton_BackButton
                     : XMouseButton_ForwardButton;
        break;
    default:
        break;
    }
    switch (msg) {
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
    case WM_XBUTTONDOWN:
        type = XEVENT_TYPE_MOUSE_BUTTON_PRESS;
        break;
    case WM_LBUTTONUP:
    case WM_RBUTTONUP:
    case WM_MBUTTONUP:
    case WM_XBUTTONUP:
        type = XEVENT_TYPE_MOUSE_BUTTON_RELEASE;
        break;
    case WM_LBUTTONDBLCLK:
    case WM_RBUTTONDBLCLK:
    case WM_MBUTTONDBLCLK:
    case WM_XBUTTONDBLCLK:
        type = XEVENT_TYPE_MOUSE_BUTTON_DBL_CLICK;
        break;
    default:
        break;
    }
    if (outButton) *outButton = button;
    return type;
}

/* ==================== WM_POINTER 真触摸注入（对标 Qt qwindowspointerhandler.cpp） ====================
 * 触摸/笔输入不再依赖 OS 提升的合成鼠标消息：Win8+ 的 WM_POINTER* 系列
 * 消息在此直接消费并经 XWindowSystemInterface_handleTouchPoints_ex 注入
 * 真触摸事件（帧聚合：一次消息取同帧全部触点）。消息被消费（return 0）
 * 后 DefWindowProc 不再生成提升鼠标消息——真触摸与既有鼠标路防双投双
 * 保险（第二保险：鼠标分支入口的 MI_WP_SIGNATURE 签名过滤）。
 * winuser.h 的 pointer API 声明需 WINVER >= 0x0602（本文件基线
 * _WIN32_WINNT=0x0600），对齐 WM_DPICHANGED 的本地兜底口径：消息号本地
 * #define、结构本地镜像（逐字段对照 SDK tagPOINTER_*，二进制布局等价）、
 * 函数经 GetProcAddress 动态装载（Win7 无此 API：装载失败整节旁路，
 * WM_POINTER* 落回默认过程，行为与既往一致）。 */

/** @brief WM_POINTER 消息号与 id 提取宏（SDK 需 WINVER >= 0x0602，本地
 *         兜底）。注意消息族 0x0245/0x0246/0x0247 之后即 0x0249
 *         （WM_POINTERENTER）——不存在 WM_POINTERCANCELED（0x0248 未
 *         分配，现行 SDK winuser.h 与 MS Learn Pointer Input 消息清单
 *         同证）；触点取消经 POINTER_FLAG_CANCELED 位随常规消息（典型
 *         WM_POINTERUP）投递，见 xpwn_handlePointerTouch。 */
#ifndef WM_POINTERUPDATE
#define WM_POINTERUPDATE 0x0245
#endif
#ifndef WM_POINTERDOWN
#define WM_POINTERDOWN 0x0246
#endif
#ifndef WM_POINTERUP
#define WM_POINTERUP 0x0247
#endif
#ifndef WM_POINTERCAPTURECHANGED
#define WM_POINTERCAPTURECHANGED 0x024C
#endif
#ifndef GET_POINTERID_WPARAM
#define GET_POINTERID_WPARAM(wParam) (LOWORD(wParam))
#endif

/** @brief pointer 输入型别（SDK 为 enum tagPOINTER_INPUT_TYPE，需
 *         WINVER >= 0x0602；本地兜底取值一致）。 */
#ifndef PT_TOUCH
#define PT_POINTER 1
#define PT_TOUCH 2
#define PT_PEN 3
#define PT_MOUSE 4
#endif

/** @brief pointer 状态标志位（winuser.h 于 WINVER >= 0x0602 块内定义；
 *         对齐消息号兜底口径——SDK 有定义时直接用 winuser.h 宏，基线
 *         0x0600 下按 SDK 原值本地兜底。本节只读这两位）。 */
#ifndef POINTER_FLAG_INCONTACT
#define POINTER_FLAG_INCONTACT 0x00000004
#endif
#ifndef POINTER_FLAG_CANCELED
#define POINTER_FLAG_CANCELED 0x00008000
#endif

/** @brief POINTER_INFO 本地镜像（逐字段对照 winuser.h tagPOINTER_INFO，
 *         字段宽度/自然对齐与 SDK 完全一致，二进制布局等价）。 */
typedef struct XPwnPointerInfo
{
    DWORD  pointerType;      /**< POINTER_INPUT_TYPE（DWORD 型别枚举）。 */
    UINT32 pointerId;        /**< pointer 标识（WM_POINTER wParam LOWORD）。 */
    UINT32 frameId;          /**< 同帧计数（帧聚合分组）。 */
    UINT32 pointerFlags;     /**< POINTER_FLAGS 位集。 */
    HANDLE sourceDevice;     /**< 源设备句柄。 */
    HWND   hwndTarget;       /**< 目标窗口。 */
    POINT  ptPixelLocation;  /**< 屏幕物理像素坐标（PMv2 口径）。 */
    POINT  ptHimetricLocation;
    POINT  ptPixelLocationRaw;
    POINT  ptHimetricLocationRaw;
    DWORD  dwTime;           /**< 事件时刻（与 GetMessageTime 同源）。 */
    UINT32 historyCount;
    INT32  InputData;
    DWORD  dwKeyStates;
    UINT64 PerformanceCount;
    int    ButtonChangeType; /**< POINTER_BUTTON_CHANGE_TYPE（enum=int）。 */
} XPwnPointerInfo;

/** @brief POINTER_TOUCH_INFO 本地镜像（逐字段对照 winuser.h
 *         tagPOINTER_TOUCH_INFO）。 */
typedef struct XPwnPointerTouchInfo
{
    XPwnPointerInfo pointerInfo;
    UINT32 touchFlags;  /**< TOUCH_FLAGS。 */
    UINT32 touchMask;   /**< TOUCH_MASK（可选字段有效性位集）。 */
    RECT   rcContact;
    RECT   rcContactRaw;
    UINT32 orientation;
    UINT32 pressure;    /**< 0~1024 设备单位（本节未消费，压力取缺省）。 */
} XPwnPointerTouchInfo;

/** @brief POINTER_PEN_INFO 本地镜像（逐字段对照 winuser.h
 *         tagPOINTER_PEN_INFO）。 */
typedef struct XPwnPointerPenInfo
{
    XPwnPointerInfo pointerInfo;
    UINT32 penFlags;    /**< PEN_FLAGS。 */
    UINT32 penMask;     /**< PEN_MASK。 */
    UINT32 pressure;    /**< 0~1024 设备单位（1024=满压）。 */
    UINT32 rotation;
    INT32  tiltX;
    INT32  tiltY;
} XPwnPointerPenInfo;

/** @brief 单帧触点聚合容量上限（防御；多点触控实际远达不到）。 */
#define XPWN_MAX_POINTER_FRAME 8

typedef BOOL(WINAPI* XPWN_PFN_GetPointerType)(UINT32 pointerId,
                                              DWORD* pointerType);
typedef BOOL(WINAPI* XPWN_PFN_GetPointerFrameTouchInfo)(
    UINT32 pointerId, UINT32* pointerCount,
    XPwnPointerTouchInfo* touchInfo);
typedef BOOL(WINAPI* XPWN_PFN_GetPointerPenInfo)(UINT32 pointerId,
                                                 XPwnPointerPenInfo* penInfo);
typedef BOOL(WINAPI* XPWN_PFN_SkipPointerFrameMessages)(UINT32 pointerId);

/** @brief pointer API 装载态缓存：<0 未初始化；0 不可用；1 可用。 */
static int g_xpwnPointerApis = -1;
static XPWN_PFN_GetPointerType g_xpwnGetPointerType;
static XPWN_PFN_GetPointerFrameTouchInfo g_xpwnGetPointerFrameTouchInfo;
static XPWN_PFN_GetPointerPenInfo g_xpwnGetPointerPenInfo;
static XPWN_PFN_SkipPointerFrameMessages g_xpwnSkipPointerFrameMessages;

/** @brief 惰性装载 user32 pointer API（Win8+；前置四 API 任一缺失整节
 *         旁路；SkipPointerFrameMessages 可选，缺席仅退化为重复帧）。 */
static bool xpwn_pointerApisInit(void)
{
    HMODULE user32;
    if (g_xpwnPointerApis >= 0) return g_xpwnPointerApis > 0;
    g_xpwnPointerApis = 0;
    user32 = GetModuleHandleW(L"user32.dll");
    if (!user32) return false;
    g_xpwnGetPointerType = (XPWN_PFN_GetPointerType)GetProcAddress(
        user32, "GetPointerType");
    g_xpwnGetPointerFrameTouchInfo =
        (XPWN_PFN_GetPointerFrameTouchInfo)GetProcAddress(
            user32, "GetPointerFrameTouchInfo");
    g_xpwnGetPointerPenInfo = (XPWN_PFN_GetPointerPenInfo)GetProcAddress(
        user32, "GetPointerPenInfo");
    g_xpwnSkipPointerFrameMessages =
        (XPWN_PFN_SkipPointerFrameMessages)GetProcAddress(
            user32, "SkipPointerFrameMessages");
    g_xpwnPointerApis =
        (g_xpwnGetPointerType && g_xpwnGetPointerFrameTouchInfo &&
         g_xpwnGetPointerPenInfo)
            ? 1
            : 0;
    return g_xpwnPointerApis > 0;
}

/** @brief      OS 提升的合成鼠标消息签名过滤（防双投第二保险）。
 *  @details    触摸/笔提升出的 legacy 鼠标消息 GetMessageExtraInfo 携带
 *              MI_WP_SIGNATURE 签名（Qt qwindowsmousehandler 同款判定）；
 *              真鼠标无签名。本后端已整节消费 WM_POINTER，本过滤兜住
 *              迟到的提升消息/外部注入。 */
#define XPWN_MI_WP_SIGNATURE 0xFF515700u
#define XPWN_MI_WP_SIGNATURE_MASK 0xFFFFFF00u

static bool xpwn_mouseExtraInfoFromPointer(void)
{
    return ((DWORD)GetMessageExtraInfo() & XPWN_MI_WP_SIGNATURE_MASK)
           == XPWN_MI_WP_SIGNATURE;
}

/** @brief      从 POINTER_INFO.ptPixelLocation（屏幕物理像素）取客户区/
 *              全局坐标并统一 ÷dpr 出框（dpr 口径同 xpwn_mousePosToLogical
 *              的 xpwn_dprForHwnd；换算物理口径执行，dpr==1 直通）。
 *  @details    pointer 路不走 xpwn_mousePosToLogical：该 helper 吃消息
 *              LPARAM（客户/屏幕二口径），pointer 坐标在结构内且恒为
 *              屏幕物理像素，客户区出口经 ScreenToClient。 */
/** @brief 指针客户坐标 → 逻辑内容坐标（R⁻¹，win32 旋转接入）。
 *  @details 原生窗的物理 footprint 在 90/270 已按角对调（setGeometry），
 *           Windows 报告的客户区指针坐标是**设备轴**；反查基准优先取
 *           **最近一次 present 的逻辑宽高+角**（m_presentLogW/H/Rot，
 *           2026-10-24 根修）：与 present 严格同源，且「所见即所点」——
 *           0↔90/270 换向原生 footprint 不变、WM_SIZE 不来，m_client
 *           记账停在旧角口径（代际补偿判据 m_appliedRotation!=rot 在
 *           稳态恒假，修不得），上屏帧状态才是命中的唯一真值（安卓
 *           present/输入统一 devPos 同一纪律）。present 基准缺位
 *           （尚无帧上屏）才回退 m_client+代际补偿旧口径。全局坐标不
 *           参与换算：装饰拖拽锚按全局系计算（与 dpr 出框同纪律）。
 *           基准角==0（含 dpr>1 能力闸回落、RGB16 构建）时本函数为
 *           空操作。 */
static void xpwn_rotationClientToLogical(const XWNPendingEntry* entry,
                                         XPoint* position)
{
    int rot;
    int W, H, lx, ly;
    if (!entry || !position) return;
    if (entry->m_presentLogW > 0 && entry->m_presentLogH > 0) {
        rot = entry->m_presentRot;
        if (rot == 0) return; /* 上屏帧 0°：客户坐标即逻辑坐标。 */
        W = entry->m_presentLogW;
        H = entry->m_presentLogH;
        XWindow_rotationUnmapPoint(rot, W, H, position->x, position->y,
                                   &lx, &ly);
        position->x = lx;
        position->y = ly;
        return;
    }
    rot = entry->m_window
        ? XWindow_contentRotationDegrees(entry->m_window) : 0;
    if (rot == 0) return;
    /* 逻辑 W/H：m_client 记账恒逻辑轴（WM_SIZE 侧已按角对调回逻辑）。
       仅当**代际落后**（换角已发生、m_client 还是旧角记的账）时才需按
       swapsAxes 归位——与 posix xpwn_eventPosToLogical 同口径。 */
    W = entry->m_client.width;
    H = entry->m_client.height;
    if (entry->m_appliedRotation != rot &&
        XWindow_rotationSwapsAxes(rot)) {
        W = entry->m_client.height;
        H = entry->m_client.width;
    }
    XWindow_rotationUnmapPoint(rot, W, H, position->x, position->y, &lx, &ly);
    position->x = lx;
    position->y = ly;
}

static void xpwn_pointerPosToLogical(HWND hwnd, const POINT* ptPixelScreen,
                                     XPoint* position,
                                     XPoint* globalPosition)
{
    POINT local;
    float dpr;
    local = *ptPixelScreen;
    dpr = xpwn_dprForHwnd(hwnd);
    if (hwnd) ScreenToClient(hwnd, &local);
    if (position) {
        position->x = xpwn_dprDiv(local.x, dpr);
        position->y = xpwn_dprDiv(local.y, dpr);
    }
    if (globalPosition) {
        globalPosition->x = xpwn_dprDiv(ptPixelScreen->x, dpr);
        globalPosition->y = xpwn_dprDiv(ptPixelScreen->y, dpr);
    }
    /* 触摸/笔命中内容：设备轴客户坐标 R⁻¹ 回逻辑轴（与鼠标漏斗同口径，
       2026-10-21 win32 旋转接入；global 不换算，同鼠标纪律）。 */
    {
        XWNPendingEntry* entry = xpwn_findByNativeWindow(hwnd);
        xpwn_rotationClientToLogical(entry, position);
    }
}

/** @brief 活动触摸序列簿记（CAPTURECHANGED 取消收口的注入源）。
 *  @details 抓取被系统转移/解除（WM_POINTERCAPTURECHANGED）时触点已
 *           离场，帧信息不可再取（GetPointerFrameTouchInfo 失败），
 *           只能回放簿记的最后已知坐标。BEGIN/UPDATE 注入成功即登记，
 *           END/CANCEL 注入成功即除名（与框架收到的触点流保持同步）；
 *           对标 Qt m_lastTouchPoints（qwindowspointerhandler.cpp
 *           handleTouchCancelEvent 全量取消后 clear 同职）。 */
typedef struct XPwnTouchSeqPoint
{
    bool        active; /**< 槽位有效。 */
    HWND        hwnd;   /**< 所属原生窗口（多窗互不串扰）。 */
    XTouchPoint point;   /**< 最后已知触点（id/坐标/压力）。 */
} XPwnTouchSeqPoint;

/** @brief 活动触摸序列簿记表（容量与单帧聚合同源：并行触点数不超过
 *         XPWN_MAX_POINTER_FRAME）。 */
static XPwnTouchSeqPoint g_xpwnTouchSeq[XPWN_MAX_POINTER_FRAME];

/** @brief 触摸注入成功后登记/刷新活动序列簿记（BEGIN/UPDATE 调用）。 */
static void xpwn_touchSeqTrack(HWND hwnd, const XTouchPoint* pts, int count)
{
    int i;
    for (i = 0; i < count; ++i) {
        int slot = -1;
        UINT32 j;
        for (j = 0; j < (UINT32)XPWN_MAX_POINTER_FRAME; ++j) {
            if (g_xpwnTouchSeq[j].active && g_xpwnTouchSeq[j].hwnd == hwnd &&
                g_xpwnTouchSeq[j].point.m_id == pts[i].m_id) {
                slot = (int)j;
                break;
            }
        }
        if (slot < 0) {
            for (j = 0; j < (UINT32)XPWN_MAX_POINTER_FRAME; ++j) {
                if (!g_xpwnTouchSeq[j].active) {
                    slot = (int)j;
                    break;
                }
            }
        }
        if (slot < 0) continue; /* 簿记满：放弃追踪（防御，正常达不到）。 */
        g_xpwnTouchSeq[slot].active = true;
        g_xpwnTouchSeq[slot].hwnd = hwnd;
        g_xpwnTouchSeq[slot].point = pts[i];
    }
}

/** @brief END/CANCEL 注入成功后把已释放触点从活动序列簿记除名（只除
 *         RELEASED 成员：UP 帧携带的 STATIONARY 伴指仍在按压，留簿）。 */
static void xpwn_touchSeqUntrack(HWND hwnd, const XTouchPoint* pts, int count)
{
    int i;
    UINT32 j;
    for (i = 0; i < count; ++i) {
        if (pts[i].m_state != XTOUCHPOINT_STATE_RELEASED) continue;
        for (j = 0; j < (UINT32)XPWN_MAX_POINTER_FRAME; ++j) {
            if (g_xpwnTouchSeq[j].active && g_xpwnTouchSeq[j].hwnd == hwnd &&
                g_xpwnTouchSeq[j].point.m_id == pts[i].m_id) {
                g_xpwnTouchSeq[j].active = false;
                break;
            }
        }
    }
}

/** @brief      CAPTURECHANGED 取消收口：本窗活动触点整序列按 CANCEL 注入。
 *  @details    对标 Qt qwindowspointerhandler.cpp:437-443（CAPTURECHANGED
 *              → handleTouchCancelEvent + m_lastTouchPoints.clear()）：
 *              整序列释放（state 恒 RELEASED，坐标回放簿记最后已知值），
 *              框架 CANCEL 语义收口手势状态机/抓取表/长按定时器。簿记
 *              空（无活动序列，如悬停/纯鼠标路径）只清理不注入。 */
static void xpwn_touchCancelForHwnd(HWND hwnd, XWindow* window)
{
    XTouchPoint pts[XPWN_MAX_POINTER_FRAME];
    int count = 0;
    UINT32 i;
    if (!window) return;
    for (i = 0; i < (UINT32)XPWN_MAX_POINTER_FRAME; ++i) {
        if (!g_xpwnTouchSeq[i].active || g_xpwnTouchSeq[i].hwnd != hwnd)
            continue;
        g_xpwnTouchSeq[i].active = false;
        if (count < XPWN_MAX_POINTER_FRAME) {
            pts[count] = g_xpwnTouchSeq[i].point;
            pts[count].m_state = XTOUCHPOINT_STATE_RELEASED;
            ++count;
        }
    }
    if (count < 1) return; /* 无活动触摸序列：不注入。 */
    XWindowSystemInterface_handleTouchPoints_ex(
        window, XEVENT_TYPE_TOUCH_CANCEL, pts, count,
        (uint32_t)GetMessageTime());
}

/** @brief      WM_POINTER* -> 真触摸注入（帧聚合；PT_TOUCH/PT_PEN 双型）。
 *  @details    触点坐标取 ptPixelLocation（屏幕物理像素）经
 *              xpwn_pointerPosToLogical ÷dpr 出框。状态判定：本消息 id
 *              DOWN->PRESSED、UP->RELEASED；UPDATE 仅本消息 id UPDATED，
 *              帧内其余 id STATIONARY（并行式 digitizer 每帧重报全部
 *              接触点，帧成员≠本帧变化者；整帧 UPDATED 会让静止伴指被
 *              重复派发，架空控件层 STATIONARY 过滤）；DOWN/UP 帧内其
 *              余 id STATIONARY。整帧取走后按 pointerId 调
 *              SkipPointerFrameMessages 丢弃同帧其余排队消息（帧内每
 *              个 id 各有一条消息，不丢弃则整帧被重复注入 N 次，Qt
 *              translateTouchEvent 同款去重）。取消判定：无
 *              WM_POINTERCANCELED 消息（0x0248 未分配），帧内任一成员
 *              带 POINTER_FLAG_CANCELED（拒掌/系统取消，随常规 UP 消
 *              息投递）即整帧按 TOUCH_CANCEL/RELEASED 注入（框架 CANCEL
 *              语义=序列异常收口：手势状态机/抓取表/长按定时器全清），
 *              不作为干净 tap 放行。UPDATE 悬停（未接触）不注入，防无
 *              按压序列扰乱触点抓取表。PT_PEN 单点（笔不成帧）：压力取
 *              POINTER_PEN_INFO.pressure ÷1024 归一（0 压回落 1.0 满压，
 *              Qt 同款），取消位同触摸口径，其余同触摸。
 *              BEGIN 注入成功后 SetCapture 本窗，END/CANCEL 释放；
 *              CAPTURECHANGED 时本窗若有活动触摸序列（注入成功即由
 *              g_xpwnTouchSeq 簿记跟踪），整序列补注入 TOUCH_CANCEL
 *              收口（对标 Qt qwindowspointerhandler.cpp handleTouchCancelEvent），
 *              无活动序列只做释放清理不注入。PT_MOUSE/PT_TOUCHPAD
 *              等非触摸/笔型与 API 缺失时返回 false 落回默认过程（真
 *              鼠标与触摸板维持既有通道）。
 * @return     true=消息已消费（调用方 return 0，抑制 OS 提升）。
 */
static bool xpwn_handlePointerTouch(HWND hwnd, XWNPendingEntry* entry,
                                    UINT msg, WPARAM wParam)
{
    XTouchPoint pts[XPWN_MAX_POINTER_FRAME];
    XEventType type;
    POINT ptScreen;
    UINT32 pointerId = (UINT32)GET_POINTERID_WPARAM(wParam);
    DWORD pointerType = 0;
    int count = 0;
    UINT32 i;

    if (msg == WM_POINTERCAPTURECHANGED) {
        /* 抓取被系统转移/解除：先清理本侧抓取；本窗有活动触摸序列时
           整序列按 TOUCH_CANCEL 收口（对标 Qt qwindowspointerhandler.cpp
           handleTouchCancelEvent 的 CAPTURECHANGED 取消路），无活动序
           列不注入（触点已被常规 UP/CANCEL 走完，簿记为空）。 */
        XWNPendingEntry* captureEntry = xpwn_findByNativeWindow(hwnd);
        ReleaseCapture();
        xpwn_touchCancelForHwnd(hwnd,
                                captureEntry ? captureEntry->m_window : NULL);
        return true;
    }
    if (!xpwn_pointerApisInit()) return false;    /* Win7：整节旁路。 */
    if (!entry || !entry->m_window) return false; /* 未登记窗口：旁路。 */
    if (!g_xpwnGetPointerType(pointerId, &pointerType)) return false;
    if (pointerType != PT_TOUCH && pointerType != PT_PEN)
        return false; /* 真鼠标/触摸板/未知型：维持既有通道。 */

    switch (msg) {
    case WM_POINTERDOWN:
        type = XEVENT_TYPE_TOUCH_BEGIN;
        break;
    case WM_POINTERUPDATE:
        type = XEVENT_TYPE_TOUCH_UPDATE;
        break;
    case WM_POINTERUP:
        type = XEVENT_TYPE_TOUCH_END;
        break;
    default:
        return false;
    }

    XMemset(pts, 0, sizeof(pts));
    if (pointerType == PT_TOUCH) {
        XPwnPointerTouchInfo frame[XPWN_MAX_POINTER_FRAME];
        UINT32 frameCount = 0;
        int frameCanceled;
        /* 两段式帧聚合：空缓冲先取帧内触点数（cap 8 防御），再整帧取出。 */
        if (!g_xpwnGetPointerFrameTouchInfo(pointerId, &frameCount, NULL) ||
            frameCount == 0)
            return true; /* 无可注入帧：仍消费（抑制提升）。 */
        if (frameCount > XPWN_MAX_POINTER_FRAME)
            frameCount = XPWN_MAX_POINTER_FRAME;
        if (!g_xpwnGetPointerFrameTouchInfo(pointerId, &frameCount, frame))
            return true;
        /* 帧已整帧取走：丢弃本帧其余排队消息（帧内每个 id 各一条消息，
         * 不丢弃则整帧被重复注入 N 次；Qt translateTouchEvent 同款）。 */
        if (g_xpwnSkipPointerFrameMessages)
            g_xpwnSkipPointerFrameMessages(pointerId);
        /* 取消判定：帧内任一成员带 POINTER_FLAG_CANCELED 即整帧按
         * CANCEL 注入（见函数 @details）。 */
        frameCanceled = 0;
        for (i = 0; i < frameCount; ++i) {
            if (frame[i].pointerInfo.pointerFlags & POINTER_FLAG_CANCELED) {
                frameCanceled = 1;
                break;
            }
        }
        if (frameCanceled) type = XEVENT_TYPE_TOUCH_CANCEL;
        for (i = 0; i < frameCount; ++i) {
            ptScreen = frame[i].pointerInfo.ptPixelLocation;
            if (!frameCanceled && msg == WM_POINTERUPDATE &&
                !(frame[i].pointerInfo.pointerFlags &
                  POINTER_FLAG_INCONTACT))
                continue; /* 悬停（未接触）不注入（取消帧放行）。 */
            xpwn_pointerPosToLogical(hwnd, &ptScreen, &pts[count].m_position,
                                     &pts[count].m_globalPosition);
            pts[count].m_id = (int32_t)frame[i].pointerInfo.pointerId;
            pts[count].m_pressure = 1.0f; /* 触摸：无归一源，满压缺省。 */
            if (frameCanceled) {
                pts[count].m_state = XTOUCHPOINT_STATE_RELEASED;
            } else if (frame[i].pointerInfo.pointerId == pointerId) {
                if (msg == WM_POINTERDOWN)
                    pts[count].m_state = XTOUCHPOINT_STATE_PRESSED;
                else if (msg == WM_POINTERUP)
                    pts[count].m_state = XTOUCHPOINT_STATE_RELEASED;
                else
                    pts[count].m_state = XTOUCHPOINT_STATE_UPDATED;
            } else if (msg == WM_POINTERUPDATE) {
                /* 帧内其余 id：并行 digitizer 每帧重报全部接触点，未变
                 * 化者标 STATIONARY（控件层只派发 UPDATED 点，整帧
                 * UPDATED 会让静止伴指被重复派发）。 */
                pts[count].m_state = XTOUCHPOINT_STATE_STATIONARY;
            } else {
                pts[count].m_state = XTOUCHPOINT_STATE_STATIONARY;
            }
            ++count;
        }
    } else {
        XPwnPointerPenInfo penInfo;
        int penCanceled;
        XMemset(&penInfo, 0, sizeof(penInfo));
        if (!g_xpwnGetPointerPenInfo(pointerId, &penInfo))
            return true; /* 取笔信息失败：仍消费（抑制提升）。 */
        /* 帧去重同触摸分支：笔信息取走后丢弃同帧其余排队消息。 */
        if (g_xpwnSkipPointerFrameMessages)
            g_xpwnSkipPointerFrameMessages(pointerId);
        penCanceled =
            (penInfo.pointerInfo.pointerFlags & POINTER_FLAG_CANCELED)
                ? 1
                : 0;
        if (!penCanceled && msg == WM_POINTERUPDATE &&
            !(penInfo.pointerInfo.pointerFlags & POINTER_FLAG_INCONTACT))
            return true; /* 笔尖悬停不注入（同触摸悬停口径）。 */
        ptScreen = penInfo.pointerInfo.ptPixelLocation;
        xpwn_pointerPosToLogical(hwnd, &ptScreen, &pts[0].m_position,
                                 &pts[0].m_globalPosition);
        pts[0].m_id = (int32_t)pointerId;
        pts[0].m_pressure = penInfo.pressure
                                ? (float)penInfo.pressure / 1024.0f
                                : 1.0f;
        if (penCanceled) {
            type = XEVENT_TYPE_TOUCH_CANCEL;
            pts[0].m_state = XTOUCHPOINT_STATE_RELEASED;
        } else if (msg == WM_POINTERDOWN) {
            pts[0].m_state = XTOUCHPOINT_STATE_PRESSED;
        } else if (msg == WM_POINTERUP) {
            pts[0].m_state = XTOUCHPOINT_STATE_RELEASED;
        } else {
            pts[0].m_state = XTOUCHPOINT_STATE_UPDATED;
        }
        count = 1;
    }
    if (count < 1) return true; /* 整帧悬停被滤空：消费但不注入。 */

    /* 注入（时间戳取消息入队时刻，与鼠标四路同源）；BEGIN 成功后抓取，
       END/CANCEL 释放（CAPTURECHANGED 已在函数头收口）；序列簿记随注
       入成败登记/除名（见 g_xpwnTouchSeq，CAPTURECHANGED 取消路取材）。 */
    if (XWindowSystemInterface_handleTouchPoints_ex(
            entry->m_window, type, pts, count, (uint32_t)GetMessageTime())) {
        if (type == XEVENT_TYPE_TOUCH_BEGIN) SetCapture(hwnd);
        if (type == XEVENT_TYPE_TOUCH_BEGIN ||
            type == XEVENT_TYPE_TOUCH_UPDATE)
            xpwn_touchSeqTrack(hwnd, pts, count);
        else
            xpwn_touchSeqUntrack(hwnd, pts, count);
    }
    if (type == XEVENT_TYPE_TOUCH_END || type == XEVENT_TYPE_TOUCH_CANCEL)
        ReleaseCapture();
    return true;
}

/* ==================== WndProc（原生事件 -> WSI 注入） ==================== */

/** @brief 窗口过程：翻译 Win32 窗口消息为窗口事件并经 WSI 注入。 */
static LRESULT CALLBACK xpwn_wndProc(HWND hwnd, UINT msg,
                                     WPARAM wParam, LPARAM lParam)
{
    XWNPendingEntry* entry;
    XWindow* window = NULL;
    XEvent* ev;
    bool accepted;

    /* WM_NCCREATE 最先到达：从创建参数恢复 XWindow* 并存入用户数据。 */
    if (msg == WM_NCCREATE) {
        CREATESTRUCTW* cs = (CREATESTRUCTW*)lParam;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                          (LONG_PTR)(cs ? cs->lpCreateParams : NULL));
        return TRUE;
    }
    if (msg == WM_NCDESTROY) {
        WNDPROC oldProc = NULL;
        entry = xpwn_findByNativeWindow(hwnd);
        if (entry) {
            oldProc = entry->m_oldProc;
            entry->m_hwnd = NULL;
            entry->m_window = NULL;
            entry->m_oldProc = NULL;
            entry->m_visible = false;
            entry->m_mouseInside = false;
            entry->m_client = (XRect){0, 0, 0, 0};
            entry->m_hcursor = NULL;
            entry->m_cursorSet = false;
            entry->m_appliedRotation = 0; /* 旋转记账随槽位清零链复位。 */
            entry->m_presentLogW = 0;     /* present 基准随槽位清零链复位。 */
            entry->m_presentLogH = 0;
            entry->m_presentRot = 0;
            entry->m_fullscreenApplied = false; /* 全屏簿记随清零链复位。 */
#if XSCREEN_ON
            entry->m_screen = NULL; /* R20-③：指派簿记随清零链一并复位。 */
#endif
        }
        /* 窗口被销毁（无论谁发起）：清除用户数据，预防悬挂指针。 */
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)NULL);
        if (oldProc)
            return CallWindowProcW(oldProc, hwnd, msg, wParam, lParam);
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    window = (XWindow*)(void*)(uintptr_t)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    entry = window ? xpwn_findByXWindow(window) : NULL;
    if (!entry) entry = xpwn_findByNativeWindow(hwnd);
    if (entry) window = entry->m_window;

    switch (msg) {
    case WM_GETOBJECT:
    {
        LRESULT uiaResult = 0;
#if XACCESSIBLE_ON && XPLATFORMACCESSIBILITY_UIA_ON
        if (XPlatformAccessibilityWin32_handleGetObject(hwnd, wParam, lParam,
                                                        &uiaResult))
            return uiaResult;
#endif
        (void)uiaResult;
        break; /* 非 UiaRootObjectId：交 DefWindowProc 的默认处理。 */
    }
    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        RECT r;
        XRegion region;
        XRect rect;
        if (BeginPaint(hwnd, &ps) != 0) {
            r = ps.rcPaint;
            /* EndPaint must validate the system update region before XGui
             * submits its persistent backing DIB. Presenting with a second
             * DC while BeginPaint is active leaves the original update region
             * pending on some Win32 paths and continuously re-enters
             * WM_PAINT. */
            EndPaint(hwnd, &ps);
            if (entry && entry->m_window && !IsRectEmpty(&r)) {
                float dpr;
                XRegion_init(&region);
                /* rcPaint 为物理像素口径（PMv2）：÷dpr 出框为逻辑脏区
                   （dpr==1 直通）。 */
                dpr = xpwn_outboundDpr(entry, NULL);
                rect.x = xpwn_dprDiv(r.left, dpr);
                rect.y = xpwn_dprDiv(r.top, dpr);
                rect.width = xpwn_dprDiv(r.right - r.left, dpr);
                rect.height = xpwn_dprDiv(r.bottom - r.top, dpr);
                XRegion_addRect(&region, &rect);
                /* 注入暴露：XBackingStore/绘制槽通过 paintEvent 重绘并上屏。 */
                XWindowSystemInterface_handleExposeEvent(entry->m_window,
                                                         &region);
                XRegion_deinit(&region);
            }
        }
        return 0;
    }
    case WM_ERASEBKGND:
        /* 自绘窗口：返回非 0 抑制系统背景擦除，消除闪烁。 */
        return 1;
    case WM_SIZE:
    case WM_MOVE:
    {
        XRect client;
        float dpr;
        if (!entry) return 0;
        /* 【最小化几何豁免+状态回填 2026-10-29】shell 发起的最小化/还原
           （任务栏点击切换、任务栏右键系统菜单）经 DefWindowProc 落地，
           WM_SIZE 以 SIZE_MINIMIZED 到达，GetClientRect/ClientToScreen
           给出 (±32000, 0×0) 哑几何——照单灌进框架会让整树零布局、去重
           账本毒化。iconic 期间几何无意义：保持最小化前账本，只向框架
           回填 Minimized 状态（对标 QWindowsWindow::handleResized 的
           SIZE_MINIMIZED 分支只报状态不报几何），还原后 WM_SIZE 以真实
           几何走下方通路补齐。 */
        if (IsIconic(hwnd)) {
            if (entry->m_window)
                XWindowSystemInterface_handleWindowStateChanged(
                    entry->m_window, XWindowState_Minimized);
            return 0;
        }
        /* 先维护后换算（R13）：归属/dpr 收敛在几何出框之前——跨屏拖动/
           WM_DPICHANGED 后首个几何事件在此完成指派（heal 经
           xpwn_setGeometryForced 豁免通道，R18）。 */
        xpwn_maintainScreenAssignment(entry);
        if (!xpwn_getClientGeometry(hwnd, &client)) return 0;
        dpr = xpwn_outboundDpr(entry, NULL);
        client = xpwn_nativeRectToLogical(&client, dpr); /* dpr==1 直通。 */
        /* 内容旋转：原生窗的物理 footprint 在 90/270 已按角对调（见
           setGeometry），WM_SIZE 报告的是**设备轴**客户区——按角对调回
           **逻辑轴**后再记账/出框，保证框架侧几何、m_client 去重比对与
           demo 页「逻辑几何不变仅换角」契约三方一致（对标 posix
           ConfigureNotify 的 m_client 恒逻辑口径）。此处与 setGeometry
           的对调必须成对存在：只留一边会让记账与原生尺寸互相矛盾。 */
        if (entry->m_window) {
            int rot = XWindow_contentRotationDegrees(entry->m_window);
            /* [弹层位置账本 2026-10-24] Popup 的设备位置是 setGeometry
               锚定正变换的产物，与「逻辑全局」账本分家（主窗位置旋转
               不变、无此问题）。设备位置直接回灌框架账本（弹层契约恒
               逻辑全局，见 XWindow_setGeometryFields 分流注）会让继承
               resize/重开以脏位置重锚——180° 实测弹层偏 (36,74)px=「下
               拉飘」残余根因。此处按 opener 做锚定逆变换收回逻辑全局
               （与 setGeometry 弹层块互为正逆，尺寸一并归位，代替下方
               手动对调）；无 opener 的弹层从未被锚定，按原值记账。 */
            if (rot != 0 &&
                XWindow_type(entry->m_window) == XWindowType_Popup) {
                XWindow* opener = XWindow_transientParent(entry->m_window);
                if (opener) {
                    int ox = XWindow_x(opener);
                    int oy = XWindow_y(opener);
                    XWindow_rotationUnmapRect(rot,
                                              XWindow_width(opener),
                                              XWindow_height(opener),
                                              client.x - ox, client.y - oy,
                                              client.width, client.height,
                                              &client.x, &client.y,
                                              &client.width, &client.height);
                    client.x += ox;
                    client.y += oy;
                    rot = 0; /* 已整矩形归位，跳过下方手动对调。 */
                }
            }
            if (XWindow_rotationSwapsAxes(rot)) {
                int t = client.width;
                client.width = client.height;
                client.height = t;
            }
        }
        /* 先更新本后端记录（逻辑口径），再注入几何变化：setGeometry 去重
           比对以此为准，从源头切断「setGeometry -> WM_SIZE/MOVE ->
           handleGeometryChange -> setGeometry」回环（与 X11
           ConfigureNotify 处理同构）。 */
        {
            bool sizeChanged = (client.width != entry->m_client.width ||
                                client.height != entry->m_client.height);
            bool posChanged = (client.x != entry->m_client.x ||
                               client.y != entry->m_client.y);
            entry->m_client = client;
            if (entry->m_window) {
                XWindowSystemInterface_handleGeometryChange(
                    entry->m_window, &client);
                /* [尺寸/移动收尾 2026-10-23 win32 对齐 posix] resized 后补一次
                   整窗 PAINT（对标 posix ConfigureNotify 的 sizeChanged 分支）：
                   SetWindowPos/ShowWindow 同步派发 WM_SIZE 时，重排链若没产生
                   脏区（纯换角、纯尺寸收缩、子控件几何未变），present 会停在
                   旧帧——旋转后整窗不刷新正是用户看到的「切方向就卡死」。
                   移动同理：自绘窗口抑制了 WM_ERASEBKGND，旧位置像素没有任何
                   失效者。用 PAINT 而非 EXPOSE：handleExposeEvent 会置
                   m_exposed，隐藏窗口的几何事件会误标已暴露（posix 同教训）。
                   同值重复事件由上面两个 changed 判定去重，零开销。 */
                /* [移动窗口黑屏根修 2026-11-27] 上面的「不再补帧」只覆盖
                   程序化 SetWindowPos（它同步派发 WM_PAINT）；OS 标题栏拖动
                   走系统模态移动循环（DefWindowProc 的 SC_MOVE），纯位移
                   不产生 WM_PAINT——窗口类仅 CS_HREDRAW|CS_VREDRAW（尺寸
                   变化才失效），WM_ERASEBKGND 又恒返回 1。GPU 直通下屏幕
                   内容靠每帧 present 填充，移动期间无 present ⇒ DWM 重定向
                   表面整窗黑（VK/GL 同病，实测拖动中非黑像素 0~1%，松手后
                   因下一拍时钟 present 恢复 99%）；软件模式靠 GDI 后备位图
                   自动搬移不受影响。
                   治法：纯位移时把客户区标脏（InvalidateRect 只投递异步
                   WM_PAINT，不 SendMessage，绝不在同步 setGeometry 栈内
                   重入绘制），由既有 EXPOSE→flush→present 链补一帧——
                   Qt 在系统移动时同样复用后备存储重绘，而非强制同步重画。
                   bErase=FALSE：不触发 WM_ERASEBKGND，避免擦除闪烁。 */
                if (sizeChanged || posChanged)
                {
                    InvalidateRect(hwnd, NULL, FALSE);
                }
            }
        }
        /* 状态回填（原生实测 → 框架）：posix 后端经 xpwn_queryWmWindowState
           上报 WM 实测状态，win32 此前只出不进——shell 强制改态（任务栏
           点击最小化/还原）后框架状态位永久失同步（demo 状态栏「已最大
           化显示」类口径漂移）。report 通道不回写平台层（无注入回环），
           同值由框架侧 before/after 判等静默。全屏生效期原生窗非 zoomed，
           按平台事实报 FullScreen 而非 IsZoomed 实测（进全屏的
           SetWindowPos 同步派发本消息，m_fullscreenApplied 已先行置位）。 */
        if (entry->m_window)
            XWindowSystemInterface_handleWindowStateChanged(
                entry->m_window,
                entry->m_fullscreenApplied
                    ? XWindowState_FullScreen
                    : (IsZoomed(hwnd) ? XWindowState_Maximized
                                      : XWindowState_NoState));
        return 0;
    }
    case WM_SETCURSOR:
        /* 框架光标生效链：XWidget/XWindow_setCursor → 光标后端记录 →
           本处 HTCLIENT 命中应用（DefWindowProc 每次移动重置为类光标，
           必须截获才能稳定生效）；NC 命中（系统条模式原生帧缘）走默认
           过程取系统尺寸光标。 */
        if (LOWORD(lParam) == HTCLIENT && entry && entry->m_cursorSet) {
            SetCursor(entry->m_hcursor); /* NULL=Blank 隐藏语义。 */
            return TRUE;
        }
        break;
    case WM_GETMINMAXINFO:
    {
        /* CSD 无边框窗（WS_POPUP）最大化默认盖住任务栏：Win32 只对带
         * WS_CAPTION 的窗口按工作区最大化。对标 QWindowsWindow::get-
         * SizeHints，把最大化尺寸钳制到最近显示器工作区，其余字段
         * （最小/最大追踪尺寸等）仍走默认过程。entry 可为空
         * （WM_GETMINMAXINFO 先于 WM_NCCREATE 到达，用户数据尚未登
         * 记），空窗直接交默认过程。
         * 【R8 口径审计】MonitorFromWindow/rcWork/MINMAXINFO 两侧同为
         * 物理像素口径（PMv2）或同为虚拟化口径（未感知），坐标系一致，
         * 无需 ÷dpr。
         *
         * 2026-10-10 只钳尺寸、不钳位置：本消息在最大化**过程中**会多次
         * 到达（Windows 先按自身逻辑搬移窗口、落定后再问一次尺寸）。此
         * 前连 ptMaxPosition 一并覆写，第二次询问时窗口已被搬到上一轮指
         * 定的位置，MonitorFromWindow 据此选到另一块屏，ptMaxPosition 再
         * 指向那块屏——窗口被放到错误的屏；跨屏时尤其明显（用户实测：拖
         * 到副屏一半后最大化，窗口消失）。
         * 位置交回默认过程：DefWindowProc 已按「窗口当前所在屏」填好
         * ptMaxPosition，与原生非 CSD 窗口一致，正是期望行为。我们只额
         * 外做一件事——把尺寸压到工作区，消除 WS_POPUP 盖住任务栏的
         * 问题（位置-尺寸自洽：工作区原点与整屏原点相同时两者等价）。 */
        if (entry && entry->m_window &&
            XWindow_isCsdFrameSuppressed(entry->m_window)) {
            HMONITOR monitor;
            MONITORINFO info;
            MINMAXINFO* mmi = (MINMAXINFO*)lParam;
            info.cbSize = sizeof(info);
            monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
            if (monitor && GetMonitorInfoW(monitor, &info) && mmi) {
                /* 取默认过程填好的 ptMaxPosition（位置交系统决定），
                 * 仅覆盖尺寸：WS_POPUP 默认是整屏（含任务栏），换成
                 * 工作区。 */
                DefWindowProcW(hwnd, msg, wParam, lParam);
                mmi->ptMaxSize.x = info.rcWork.right - info.rcWork.left;
                mmi->ptMaxSize.y = info.rcWork.bottom - info.rcWork.top;
                return 0;
            }
        }
        break;
    }
    case WM_HOTKEY:
        /* [台账 §B12 2026-11-15] 平台全局快捷键命中：wParam 是
           RegisterHotKey 分配的线程级热键 id，lParam 低字为修饰位、
           高字为虚拟键码。翻译回公共键码/修饰位后投给归属窗口，
           走与普通按键完全相同的派发链（快捷键语义只有一份）。 */
        {
            int slot = xpwn_findHotkeySlotById((int)wParam);
            if (slot >= 0 && g_xpwnHotkeys[slot].m_enabled) {
                XWindow* owner = g_xpwnHotkeys[slot].m_window;
                if (!owner) owner = entry ? entry->m_window : NULL;
                if (owner) {
                    XWindowSystemInterface_handleKeyEvent_ex(
                        owner, XEVENT_TYPE_KEY_PRESS,
                        g_xpwnHotkeys[slot].m_key,
                        g_xpwnHotkeys[slot].m_modifiers, false,
                        (uint32_t)((lParam >> 16) & 0xFF),
                        (uint32_t)GetMessageTime());
                }
            }
            return 0;
        }
    case WM_SETFOCUS:
        if (entry && entry->m_window) {
            XWindowSystemInterface_handleFocusWindowChanged(
                entry->m_window, XFocusReason_ActiveWindow);
        }
        return 0;
    case WM_KILLFOCUS:
        if (entry && entry->m_window) {
            /* WSI 无 FocusOut 注入入口（Qt 只有 handleFocusWindowChanged），
               这里直接自发投递 FOCUS_OUT 事件（与 X11 约定一致）。 */
            ev = (XEvent*)XFocusEvent_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                                XEVENT_TYPE_FOCUS_OUT,
                                                XFocusReason_ActiveWindow);
            if (ev) {
                XGuiApplication_sendSpontaneousEvent((XObject*)entry->m_window,
                                                     ev);
                XClassDelete((XClass*)ev);
            }
        }
        return 0;
    case WM_CLOSE:
        if (entry && entry->m_window) {
            accepted = XWindowSystemInterface_handleCloseEvent(
                entry->m_window);
            if (accepted) {
                /* Qt：WM_CLOSE 被接受后即视为窗口关闭，隐藏并销毁原生
                   资源（XWindow_destroy 幂等）。 */
                XWindow_setVisible(entry->m_window, false);
                XWindow_destroy(entry->m_window);
            }
            return 0;
        }
        break;
    case WM_DROPFILES:
        /* HDROP 由 shell 分配，必须 DragFinish 释放且与是否找到目标窗口
           无关：else 路径（entry/m_window 为空）不释放即每次漏 150~500B。 */
        {
            HDROP drop = (HDROP)wParam;
            if (entry && entry->m_window) {
                POINT point;
                POINT global;
                char* uriList;
                float dpr = xpwn_dprForHwnd(hwnd);
                point.x = 0;
                point.y = 0;
                (void)DragQueryPoint(drop, &point);
                global = point;
                ClientToScreen(hwnd, &global);
                uriList = xpwn_dropFilesUriList(drop);
                /* 拖放点物理口径 ÷dpr 出框（与鼠标四路同规则）。 */
                (void)XWindowSystemInterface_handleDropEvent(
                    entry->m_window, XEVENT_TYPE_DROP,
                    (XPoint){ xpwn_dprDiv(point.x, dpr),
                              xpwn_dprDiv(point.y, dpr) },
                    &(XPoint){ xpwn_dprDiv(global.x, dpr),
                               xpwn_dprDiv(global.y, dpr) }, "text/uri-list",
                    uriList ? uriList : "");
                if (uriList) XFree_Hybrid(uriList);
            }
            DragFinish(drop);
        }
        return 0;
    /* ============ 输入法组合/提交（IMM32 -> XInputMethodEvent） ============ */
    case WM_IME_STARTCOMPOSITION:
        return 0;
    case WM_IME_COMPOSITION:
        if (entry && entry->m_window) {
            HIMC imeContext = ImmGetContext(hwnd);
            char* preedit = NULL;
            char* commit = NULL;
            int cursor = -1;
            if (imeContext) {
                if (lParam & GCS_COMPSTR)
                    preedit = xpwn_imeCompositionString(imeContext, GCS_COMPSTR);
                if (lParam & GCS_RESULTSTR)
                    commit = xpwn_imeCompositionString(imeContext, GCS_RESULTSTR);
                if (lParam & GCS_CURSORPOS)
                    cursor = (int)ImmGetCompositionStringW(
                        imeContext, GCS_CURSORPOS, NULL, 0);
                (void)XWindowSystemInterface_handleInputMethodEvent(
                    entry->m_window, preedit ? preedit : "",
                    commit ? commit : "", 0, 0, cursor, cursor);
                if (preedit) XFree_Hybrid(preedit);
                if (commit) XFree_Hybrid(commit);
                ImmReleaseContext(hwnd, imeContext);
            }
        }
        return 0;
    case WM_IME_ENDCOMPOSITION:
        if (entry && entry->m_window)
            (void)XWindowSystemInterface_handleInputMethodEvent(
                entry->m_window, "", "", 0, 0, -1, -1);
        return 0;
    /* ============ 键盘事件（对标 Qt qwindowswindow.cpp 键消息翻译） ============ */
    case WM_KEYDOWN:
    case WM_KEYUP:
    case WM_SYSKEYDOWN:
    case WM_SYSKEYUP:
    {
        int key;
        XKeyboardModifiers modifiers;
        bool autoRepeat;
        if (entry && entry->m_window) {
            key = xpwn_translateKey(wParam, lParam);
            if (key != XKey_None) {
                modifiers = xpwn_translateModifiers();
                /* 小键盘键（VK 0x60..0x6f 数字区）或扩展回车补充 Keypad
                   标记：Win32 不自动携带键源，用 VK 区间与扩展位识别，
                   与 X11 后端 Mod2Mask->Keypad 的翻译约定一致。 */
                if ((wParam >= 0x60 && wParam <= 0x6f) ||
                    (wParam == 0x0d && (lParam & 0x01000000L)))
                    modifiers |= XKeyboardModifier_KeypadModifier;
                if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) {
                    /* bit30 由系统在按住键期间标记自动重复节奏。 */
                    autoRepeat = (lParam & 0x40000000L) != 0;
                    XWindowSystemInterface_handleKeyEvent(
                        entry->m_window, XEVENT_TYPE_KEY_PRESS,
                        key, modifiers, autoRepeat);
                } else {
                    XWindowSystemInterface_handleKeyEvent(
                        entry->m_window, XEVENT_TYPE_KEY_RELEASE,
                        key, modifiers, false);
                }
            }
        }
        return 0;
    }

    /* ============ 鼠标按键（含系统双击，对标 Qt 键鼠消息翻译） ============ */
    /* ============ 非客户区左键：Tool 窗标题条转译为控件事件 ============ */
    /* 对标 Qt QWidgetWindow::handleNonClientAreaEvent → QDockWidget
       nativeDeco 路径（qdockwidget.cpp:1097-1128）：浮动工具窗（Tool
       窗型，当前仅浮动停靠面板使用）标题条按下启动控件拖拽（拖回宿主
       可落位停靠）、双击切换浮/停。坐标换算：NC 消息 lParam 为屏幕坐
       标，转客户区后标题条位于负 y 带（控件侧以 pos.y<0 识别）。吞掉
       消息不走 DefWindowProc，避免进入系统移动循环（拖拽由控件抓取鼠
       标接管）。仅限 Tool 窗且命中 HTCAPTION：普通窗口/边框/关闭钮等
       保持原生行为。 */
    case WM_NCLBUTTONDOWN:
    case WM_NCLBUTTONDBLCLK:
        if (entry && entry->m_window &&
            XWindow_type(entry->m_window) == XWindowType_Tool &&
            DefWindowProcW(hwnd, WM_NCHITTEST, 0, lParam) == HTCAPTION) {
            XPoint position;
        /* NC 消息 lParam 为屏幕坐标：R3 收拢点——客户区出口经
        ScreenToClient（物理口径执行）后 ÷dpr（标题条位于负 y 带，
        控件侧以 pos.y<0 识别）。NC 命中为系统过程消费（设备轴语义），
        不参与内容命中，rotationClientToLogical 豁免（entry=NULL）。 */
        xpwn_mousePosToLogical(NULL, hwnd, lParam, true, &position, NULL);
            XWindowSystemInterface_handleMouseEvent(
                entry->m_window,
                msg == WM_NCLBUTTONDOWN
                    ? XEVENT_TYPE_MOUSE_BUTTON_PRESS
                    : XEVENT_TYPE_MOUSE_BUTTON_DBL_CLICK,
                XMouseButton_LeftButton, XMouseButton_LeftButton,
                xpwn_translateModifiers(), position);
            return 0;
        }
        break;

    /* ============ 触摸/笔：WM_POINTER 真触摸注入（对标 Qt qwindowspointerhandler.cpp） ============ */
    case WM_POINTERDOWN:
    case WM_POINTERUPDATE:
    case WM_POINTERUP:
    case WM_POINTERCAPTURECHANGED:
        /* 消费即 return 0：不经 DefWindowProc，OS 不再把触摸/笔提升为
           合成鼠标消息（防双投第一保险）。PT_MOUSE 等非触摸/笔型与
           API 缺失在 handler 内返回未消费，落回默认过程。注意无
           WM_POINTERCANCELED case：0x0248 未分配（消息族 0x0247 后即
           0x0249），取消经 POINTER_FLAG_CANCELED 位随 UP 消息到达，
           在 handler 内判定。 */
        if (xpwn_handlePointerTouch(hwnd, entry, msg, wParam)) return 0;
        break;

    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_LBUTTONDBLCLK:
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
    case WM_RBUTTONDBLCLK:
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP:
    case WM_MBUTTONDBLCLK:
    case WM_XBUTTONDOWN:
    case WM_XBUTTONUP:
    case WM_XBUTTONDBLCLK:
        /* 防双投第二保险：触摸/笔提升的合成鼠标消息（GetMessageExtraInfo
           携带 MI_WP_SIGNATURE）一律吞掉；真鼠标无签名不受影响。 */
        if (xpwn_mouseExtraInfoFromPointer()) return 0;
    {
        XMouseButton button;
        XEventType type;
        XPoint position;
        XPoint globalPosition;
        XMouseButton buttons;
        XKeyboardModifiers modifiers;
        if (entry && entry->m_window) {
            type = xpwn_mouseMessageEvent(msg, wParam, &button);
            if (type != XEVENT_TYPE_NONE &&
                button != XMouseButton_NoButton) {
                /* 按键消息 lParam 为客户区坐标：R3 收拢点——客户区取
                   raw、全局经 ClientToScreen（物理口径执行），两出口统一
                   ÷dpr。全局坐标逐事件换算：装饰拖拽/改尺寸增量锚按全局
                   系计算（缺省 (0,0) 会使按下锚失真、CSD 拖动首跳后自指
                   归零——拖动/缩放双双无效根因）。时间戳取 GetMessageTime
                   （消息入队时刻，Qt Windows 后端同源）。 */
                xpwn_mousePosToLogical(entry, hwnd, lParam, false,
                                       &position, &globalPosition);
                /* 按下集合：消息 wParam 的 MK_* 位并上触发键（释放时
                   wParam 不含本键，OR 不改变集合），与 X11 后端一致。 */
                buttons = xpwn_translateButtons(wParam) | button;
                modifiers = xpwn_translateModifiers();
                XWindowSystemInterface_handleMouseEvent_ex(
                    entry->m_window, type, button, buttons, modifiers,
                    position, &globalPosition, (uint32_t)GetMessageTime());
            }
        }
        return 0;
    }

    /* ============ 鼠标移动与进入/离开追踪（对标 Qt Windows 后端） ============ */
    case WM_MOUSEMOVE:
        /* 防双投第二保险：签名过滤同按键分支（触摸/笔提升的合成移动）。 */
        if (xpwn_mouseExtraInfoFromPointer()) return 0;
        if (entry && entry->m_window) {
            XPoint position;
            XPoint globalPosition;
            /* 移动消息 lParam 为客户区坐标：R3 收拢点（同按键路径）。 */
            xpwn_mousePosToLogical(entry, hwnd, lParam, false,
                                   &position, &globalPosition);
            if (!entry->m_mouseInside) {
                /* 指针首次进入客户区：先注入进入事件，再开启一次性离开
                   追踪（TME_LEAVE），收到 WM_MOUSELEAVE 后清标记。 */
                TRACKMOUSEEVENT tme;
                XWindowSystemInterface_handleEnterEvent(
                    entry->m_window, position, &globalPosition);
                entry->m_mouseInside = true;
                XMemset(&tme, 0, sizeof(tme));
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd;
                TrackMouseEvent(&tme);
            }
            XWindowSystemInterface_handleMouseEvent_ex(
                entry->m_window, XEVENT_TYPE_MOUSE_MOVE,
                XMouseButton_NoButton, xpwn_translateButtons(wParam),
                xpwn_translateModifiers(), position, &globalPosition,
                (uint32_t)GetMessageTime());
        }
        return 0;
    case WM_MOUSELEAVE:
        if (entry) entry->m_mouseInside = false;
        if (entry && entry->m_window) {
            XWindowSystemInterface_handleLeaveEvent(entry->m_window);
        }
        return 0;

    /* ============ 滚轮事件（垂直/水平，Qt 约定 ±120/格） ============ */
    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL:
        /* 防双投第二保险：签名过滤同按键分支（触摸/笔提升的合成滚轮）。 */
        if (xpwn_mouseExtraInfoFromPointer()) return 0;
    {
        XPoint position;
        XPoint globalPosition;
        XPoint angleDelta;
        short delta;
        if (entry && entry->m_window) {
            /* 滚轮消息 lParam 为屏幕坐标：R3 收拢点——全局取 raw、客户区
               经 ScreenToClient（物理口径执行），两出口统一 ÷dpr。 */
            xpwn_mousePosToLogical(entry, hwnd, lParam, true,
                                   &position, &globalPosition);
            delta = (short)HIWORD(wParam);
            angleDelta.x = 0;
            angleDelta.y = 0;
            if (msg == WM_MOUSEWHEEL) {
                /* 远离用户滚动为正（向上）：Qt 约定 y 正向。 */
                angleDelta.y = delta > 0 ? 120 : -120;
            } else {
                /* WM_MOUSEHWHEEL 正值为向右倾斜：Qt 约定 x 正向。 */
                angleDelta.x = delta > 0 ? 120 : -120;
            }
            XWindowSystemInterface_handleWheelEvent(
                entry->m_window, xpwn_translateButtons(wParam),
                xpwn_translateModifiers(), position, &angleDelta);
        }
        return 0;
    }

    /* ============ 每监视器 DPI 变化（PMv2；R2 建议矩形 / R9 LOWORD） ============ */
    case WM_DPICHANGED:
    {
        RECT* suggested = (RECT*)lParam;
        UINT dpiX;
        UINT dpiY;
        if (!xpwn_dpiAwarenessEnabled()) break; /* 未感知不收到；防御兜底。 */
        dpiX = LOWORD(wParam);
        dpiY = HIWORD(wParam);
        /* 固定次序（R2 五步）：
           ① dpr 取 X 向 LOWORD（R9；Y 向差 >1px 的各向异性缩放取均值）；
           ② 屏差分回填（dpr + 归一化 logicalDpi + 几何，R4 铁律同式）；
           ③ 先维护后换算：跨屏拖动即此切换指派（heal 走
              xpwn_setGeometryForced，R18）；同屏仅 DPI 变化时 setScreen
              no-op，dpr 经 setter 信号→公共层槽→逐窗推送+请求重绘；
           ④ R2：PMv2 下系统只发建议矩形不代劳 resize——以建议矩形
              SetWindowPos（物理口径）；DPI 已变，不会再次触发
              WM_DPICHANGED，无循环；
           ⑤ SetWindowPos 同步派发 WM_SIZE/WM_MOVE → handler（维护已完成）
              ÷新 dpr 出框 → handleGeometryChange，框架逻辑几何单一来源。 */
        xpwn_screenDpiChanged(hwnd, dpiX, dpiY);
        if (entry) xpwn_maintainScreenAssignment(entry);
        if (suggested && entry && !IsRectEmpty(suggested))
            SetWindowPos(hwnd, NULL, suggested->left, suggested->top,
                         suggested->right - suggested->left,
                         suggested->bottom - suggested->top,
                         SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        return 0;
    }
    /* ============ 显示拓扑变化（R6 差分 / R14 同步迁移 / R22 压实） ============ */
    case WM_DISPLAYCHANGE:
        /* 基于注册表重跑 EnumDisplayMonitors 差分：新增登记、消失走
           xpwn_screenRemove（同步迁移+槽位压实）；未感知（XPWN_DPI_
           AWARENESS=unaware）保持旧行为。广播消息多窗重复触发，刷新
           幂等无害。 */
        xpwn_screensRefresh();
        break;

#if XCLIPBOARD_ON
    /* [2026-11-21 迁移] WM_CLIPBOARDUPDATE 不再经此窗口：剪贴板监听窗已
     * 收敛到 XNetIoRingWin32 的 ring 级窗口（registerWindowSource 路由到
     * xpwn_clipUpdateCb）。本进程写入触发的更新由处理函数按属主判断忽略，
     * 口径不变。 */
#endif /* XCLIPBOARD_ON */
    case WM_SHOWWINDOW:
        if (entry) entry->m_visible = (wParam != FALSE);
        return 0;
    default:
        break;
    }
    (void)window;
    return xpwn_callPreviousProc(entry, hwnd, msg, wParam, lParam);
}

/* ==================== 屏幕枚举与 DPI（对标 QWindowsScreenManager） ==================== */
#if XSCREEN_ON && XGUIAPPLICATION_ON && XWINDOWSYSTEMINTERFACE_ON

/** @brief 单轮枚举登记上限（桌面场景远达不到；防回调失控）。 */
#define XPWN_MAX_SCREENS 8

static bool g_xpwnScreensInitDone = false;

/** @brief win32 屏幕注册表（平台层所有；对标 posix g_xpwnScreens
 *         posix.c:1203-1211 的数组管理方式，槽位压实见 xpwn_screenRemove）。 */
static XScreen* g_xpwnScreens[XPWN_MAX_SCREENS];          /**< 已登记屏幕（拥有）。 */
static wchar_t g_xpwnScreenDevices[XPWN_MAX_SCREENS][32]; /**< 匹配键：MONITORINFOEXW.szDevice。 */
static RECT g_xpwnScreenNativeRects[XPWN_MAX_SCREENS];    /**< 登记时整屏原生矩形（物理虚拟桌面
                                                               坐标；R21 仿射折算基准，差分
                                                               刷新/DPICHANGED 随动更新）。 */
static int g_xpwnScreenCount;

/** @brief EnumDisplayMonitors 差分枚举状态（首轮登记与刷新共用）。 */
typedef struct XPwnScreenEnumState
{
    bool m_matched[XPWN_MAX_SCREENS]; /**< 槽位屏幕本轮仍存在的差分标记。 */
    int m_registered;                 /**< 本轮新登记的屏幕数。 */
    int m_seen;                       /**< 本轮见到的监视器数（0=枚举整体失败）。 */
} XPwnScreenEnumState;

static void xpwn_screenRemove(XScreen* screen);
static void xpwn_screensReselectPrimary(void);
static bool xpwn_setGeometryForced(XWindow* window, const XRect* logical);

/** @brief 定宽拷贝设备名（含结束符；避开 MSVC strn/wcsn 系安全告警）。 */
static void xpwn_screenCopyDeviceName(wchar_t* dst, const wchar_t* src)
{
    size_t i;
    size_t capacity = sizeof(g_xpwnScreenDevices[0]) /
                      sizeof(g_xpwnScreenDevices[0][0]);
    for (i = 0; i + 1 < capacity && src && src[i]; ++i) dst[i] = src[i];
    dst[i] = L'\0';
}

/** @brief 屏幕注册（登记表尾追加；表满静默丢弃——调用方先行判定）。
 *  @return 登记槽位下标；表满未登记返回 -1（差分刷新据此置 matched）。 */
static int xpwn_screenRegister(XScreen* screen, const wchar_t* deviceName,
                               const RECT* nativeRect)
{
    int index;
    if (g_xpwnScreenCount >= XPWN_MAX_SCREENS) return -1;
    index = g_xpwnScreenCount++;
    g_xpwnScreens[index] = screen;
    xpwn_screenCopyDeviceName(g_xpwnScreenDevices[index], deviceName);
    g_xpwnScreenNativeRects[index] = nativeRect ? *nativeRect : (RECT){0, 0, 0, 0};
    return index;
}

/** @brief 按设备名查既有屏（命中返回借用指针，未命中 NULL）。 */
static XScreen* xpwn_screenForDevice(const wchar_t* deviceName)
{
    int i;
    if (!deviceName || !deviceName[0]) return NULL;
    for (i = 0; i < g_xpwnScreenCount; ++i) {
        if (g_xpwnScreens[i] &&
            wcscmp(g_xpwnScreenDevices[i], deviceName) == 0)
            return g_xpwnScreens[i];
    }
    return NULL;
}

/** @brief 按屏幕对象反查注册表槽位（未登记返回 -1）。 */
static int xpwn_screenIndexOf(const XScreen* screen)
{
    int i;
    if (!screen) return -1;
    for (i = 0; i < g_xpwnScreenCount; ++i) {
        if (g_xpwnScreens[i] == screen) return i;
    }
    return -1;
}

/** @brief 按 HWND 定位所属屏（MonitorFromWindow(MONITOR_DEFAULTTONEAREST)
 *         → MONITORINFOEXW.szDevice → 注册表查找）。 */
static XScreen* xpwn_screenForHwnd(HWND hwnd)
{
    HMONITOR monitor;
    MONITORINFOEXW info;
    if (!hwnd) return NULL;
    monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    if (!monitor) return NULL;
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, (MONITORINFO*)&info)) return NULL;
    return xpwn_screenForDevice(info.szDevice);
}

/** @brief      按请求几何定位所属屏（R13/R21，两段式定版）。
 *  @details    ①先按注册表【逻辑】几何包含判定（请求几何中心为逻辑坐标，
 *              注册表屏幕几何同为逻辑口径——同空间直接判定，混合 DPI 无
 *              歧义；接缝/越界按最近逻辑矩形取）；②未命中才 MonitorFromPoint
 *              兜底——其入参是【物理】虚拟桌面坐标，须先把逻辑点经最近
 *              逻辑矩形 S 仿射折算：物理 = 逻辑 − S.logOrigin + S.natOrigin，
 *              禁止逻辑点直传（物理桌面比逻辑「长」，混合 DPI 直传落错屏）。
 *              未命中且无注册表（枚举失败极端环境）回落主屏。 */
static XScreen* xpwn_screenForPoint(int logicalCenterX, int logicalCenterY,
                                    int logicalW, int logicalH)
{
    XScreen* best = NULL;
    int bestIndex = -1;
    long bestDistance = 0;
    int i;
    (void)logicalW; /* 定版以中心点判定；宽高为签名契约预留。 */
    (void)logicalH;
    /* ① 注册表逻辑几何包含/最近判定（同空间，无歧义）。 */
    for (i = 0; i < g_xpwnScreenCount; ++i) {
        XRect g;
        long dx;
        long dy;
        long distance;
        if (!g_xpwnScreens[i]) continue;
        g = XScreen_geometry(g_xpwnScreens[i]);
        dx = 0;
        dy = 0;
        if (logicalCenterX < g.x)
            dx = (long)g.x - logicalCenterX;
        else if (logicalCenterX > g.x + g.width - 1)
            dx = (long)logicalCenterX - (g.x + g.width - 1);
        if (logicalCenterY < g.y)
            dy = (long)g.y - logicalCenterY;
        else if (logicalCenterY > g.y + g.height - 1)
            dy = (long)logicalCenterY - (g.y + g.height - 1);
        if (dx == 0 && dy == 0) return g_xpwnScreens[i]; /* 中心包含。 */
        distance = dx * dx + dy * dy;
        if (!best || distance < bestDistance) {
            best = g_xpwnScreens[i];
            bestIndex = i;
            bestDistance = distance;
        }
    }
    if (!best) return XScreen_primaryScreen(); /* 无注册表：回落主屏。 */
    /* ② MonitorFromPoint 兜底：逻辑点经最近矩形仿射折算成物理点。 */
    {
        XRect logical = XScreen_geometry(best);
        POINT point;
        HMONITOR monitor;
        MONITORINFOEXW info;
        point.x = logicalCenterX - logical.x +
                  g_xpwnScreenNativeRects[bestIndex].left;
        point.y = logicalCenterY - logical.y +
                  g_xpwnScreenNativeRects[bestIndex].top;
        monitor = MonitorFromPoint(point, MONITOR_DEFAULTTONEAREST);
        if (monitor) {
            info.cbSize = sizeof(info);
            if (GetMonitorInfoW(monitor, (MONITORINFO*)&info)) {
                XScreen* screen = xpwn_screenForDevice(info.szDevice);
                if (screen) return screen;
            }
        }
    }
    return best; /* 兜底未命中：最近逻辑矩形即归属。 */
}

/** @brief GetDpiForMonitor 动态装载缓存（Shcore.dll，Win8.1+）。 */
static int xpwn_monitorDpi(const wchar_t* deviceName, HMONITOR monitor)
{
    typedef HRESULT(WINAPI* PFN_GetDpiForMonitor)(HMONITOR, int, UINT*, UINT*);
    static PFN_GetDpiForMonitor getDpiForMonitor;
    static bool probed = false;
    UINT dpiX = 96;
    UINT dpiY = 96;
    HDC dc;
    int dpi;
    if (!probed) {
        HMODULE shcore = GetModuleHandleW(L"Shcore.dll");
        if (!shcore) shcore = LoadLibraryW(L"Shcore.dll");
        getDpiForMonitor = shcore
                               ? (PFN_GetDpiForMonitor)GetProcAddress(
                                     shcore, "GetDpiForMonitor")
                               : NULL;
        probed = true;
    }
    /* 每监视器有效 DPI（物理口径，含显示缩放）。 */
    if (getDpiForMonitor && monitor &&
        SUCCEEDED(getDpiForMonitor(monitor, MDT_EFFECTIVE_DPI,
                                   &dpiX, &dpiY)) &&
        dpiX > 0)
        return (int)dpiX;
    /* 回落：显示器 DC 的 LOGPIXELSX（PMv2 下非虚拟化）。 */
    dc = CreateDCW(deviceName, NULL, NULL, NULL);
    if (!dc) return 96;
    dpi = GetDeviceCaps(dc, LOGPIXELSX);
    DeleteDC(dc);
    return dpi > 0 ? dpi : 96;
}

/** @brief      用一块显示器的信息回填 XScreen。
 *  @param      screen 目标屏幕对象。
 *  @param      deviceName 显示器设备名（MONITORINFOEXW::szDevice）。
 *  @param      monitor 该监视器句柄（真实 DPI 查询用；兜底路径可为
 *              MonitorFromPoint 结果）。
 *  @param      monitorRect 整屏几何（rcMonitor，物理虚拟桌面坐标）。
 *  @param      work 可用工作区（rcWork，剔除任务栏后的可用区）。
 *  @details    感知启用分支：dpr=round2(effectiveDpi/96)、几何/可用区
 *              ÷dpr 出框为逻辑口径、logicalDpi 按 R4 归一化铁律上报
 *              round(rawDpi/dpr)（整数缩放档恒 96——缩放由 dpr 单独承载，
 *              防止 dpr×(rawDpi/96) 复合爆炸，H1 同源）；感知未启用分支
 *              与历史逐位一致（虚拟化口径、dpr 缺省 1.0 全直通）。 */
static void xpwn_screenFill(XScreen* screen, const wchar_t* deviceName,
                            HMONITOR monitor, const RECT* monitorRect,
                            const RECT* work)
{
    XRect geometry;
    XRect available;
    XSizeF physical;
    char name[64];
    HDC dc;
    int dpiX = 96;
    int dpiY = 96;
    int depth = 32;
    float dpr = 1.0f;

    geometry.x = monitorRect->left;
    geometry.y = monitorRect->top;
    geometry.width = monitorRect->right - monitorRect->left;
    geometry.height = monitorRect->bottom - monitorRect->top;
    available.x = work->left;
    available.y = work->top;
    available.width = work->right - work->left;
    available.height = work->bottom - work->top;
    if (xpwn_dpiAwarenessEnabled()) {
        /* 真实每监视器口径：物理 DPI/矩形 ÷dpr 出框为逻辑。 */
        int dpi = xpwn_monitorDpi(deviceName, monitor);
        dpr = xpwn_dprFromDpi(dpi);
        dpiX = dpi;
        dpiY = dpi;
        if (dpr > 1.0f) {
            geometry = xpwn_nativeRectToLogical(&geometry, dpr);
            available = xpwn_nativeRectToLogical(&available, dpr);
        }
    }
    /* 设备名落 UTF-8 并剥去 \\.\ 前缀（对标 QWindowsScreen 命名）。 */
    WideCharToMultiByte(CP_UTF8, 0, deviceName, -1,
                        name, (int)sizeof(name) - 1, NULL, NULL);
    name[sizeof(name) - 1] = '\0';
    if (name[0] == '\\' && name[1] == '\\' &&
        name[2] == '.' && name[3] == '\\')
        XMemmove(name, name + 4, strlen(name + 4) + 1);
    XScreen_setName_2(screen, name);
    XScreen_setGeometry(screen, &geometry);
    XScreen_setAvailableGeometry(screen, &available);
    /* 物理尺寸/位深取自该显示器的设备 DC：HORZSIZE/VERTSIZE/BITSPIXEL 为
       显示器物理属性，与进程感知态无关；LOGPIXELS 仅在未感知分支消费
       （虚拟化口径，与同进程窗口坐标体系一致——历史行为）。 */
    dc = CreateDCW(deviceName, NULL, NULL, NULL);
    if (dc) {
        if (dpr <= 1.0f) {
            dpiX = GetDeviceCaps(dc, LOGPIXELSX);
            dpiY = GetDeviceCaps(dc, LOGPIXELSY);
        }
        depth = GetDeviceCaps(dc, BITSPIXEL);
        if (depth <= 0) depth = 32;
        physical.width = (float)GetDeviceCaps(dc, HORZSIZE);
        physical.height = (float)GetDeviceCaps(dc, VERTSIZE);
        DeleteDC(dc);
        XScreen_setPhysicalSize(screen, &physical);
        if (dpr <= 1.0f)
            XScreen_setLogicalDotsPerInch(screen, (float)dpiX, (float)dpiY);
    }
    if (dpr > 1.0f) {
        /* 归一化铁律（R4）：dpr>1 时 logicalDpi 上报 round(rawDpi/dpr)，
           运行期回填（WM_DPICHANGED）同式。 */
        int logical = xpwn_dprRound((float)dpiX / dpr);
        XScreen_setDevicePixelRatio(screen, dpr);
        XScreen_setLogicalDotsPerInch(screen, (float)logical, (float)logical);
    }
    XScreen_setDepth(screen, depth);
}

/** @brief EnumDisplayMonitors 回调：差分登记/回填（首轮与刷新共用）。 */
static BOOL CALLBACK xpwn_monitorEnumProc(HMONITOR monitor, HDC dc,
                                          LPRECT rect, LPARAM lParam)
{
    XPwnScreenEnumState* state = (XPwnScreenEnumState*)lParam;
    MONITORINFOEXW info;
    XScreen* screen;
    int index;
    (void)dc;
    (void)rect;
    if (!state) return TRUE;
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, (MONITORINFO*)&info)) return TRUE;
    ++state->m_seen;
    screen = xpwn_screenForDevice(info.szDevice);
    if (screen) {
        /* 已登记：差分回填（setter 内部差分，静默无信号），原生矩形簿记
           随动（R21 仿射折算基准）。 */
        index = xpwn_screenIndexOf(screen);
        if (index >= 0) {
            state->m_matched[index] = true;
            g_xpwnScreenNativeRects[index] = info.rcMonitor;
        }
        xpwn_screenFill(screen, info.szDevice, monitor,
                        &info.rcMonitor, &info.rcWork);
        return TRUE;
    }
    if (g_xpwnScreenCount >= XPWN_MAX_SCREENS)
        return TRUE; /* 表满：跳过该监视器（其余继续，防回调失控）。 */
    screen = XScreen_create();
    if (!screen) return FALSE; /* 分配失败：停止枚举。 */
    xpwn_screenFill(screen, info.szDevice, monitor,
                    &info.rcMonitor, &info.rcWork);
    /* 登记统一经 WSI 入口（注册表 + screenAdded 信号，对标
       QGuiApplication::screenAdded）。返回 false=未登记（无应用单例/
       注册失败），所有权仍在平台层：此处回收新建对象，防泄漏。 */
    if (!XWindowSystemInterface_handleScreenAdded(screen)) {
        XClassDelete(screen);
        return TRUE;
    }
    /* 本轮新登记：立即置差分标记，防 xpwn_screensRefresh 的移除循环把
       刚登记的屏当消失监视器误删（对标 Qt QWindowsScreenManager::
       handleScreenChange——仅把本轮未出现的屏入 removed 集）。 */
    index = xpwn_screenRegister(screen, info.szDevice, &info.rcMonitor);
    if (index >= 0)
        state->m_matched[index] = true;
    if (info.dwFlags & MONITORINFOF_PRIMARY)
        XGuiApplication_setPrimaryScreen(screen);
    ++state->m_registered;
    return TRUE;
}

/** @brief      枚举系统监视器并登记屏幕注册表（幂等；对标
 *              QWindowsScreenManager::initializeScreens）。
 *  @details    首个原生窗口创建与事件泵入口逐监视器登记（几何取 rcMonitor
 *              ÷dpr、可用区取 rcWork ÷dpr、dpr/logicalDpi 取
 *              GetDpiForMonitor 真实口径、物理尺寸/位深取显示器 DC），
 *              MONITORINFOF_PRIMARY 者设为主屏；枚举失败回落 GetSystemMetrics
 *              单屏（SPI_GETWORKAREA 供可用区）。多屏热切换经 WM_DISPLAYCHANGE
 *              差分刷新（xpwn_screensRefresh）。 */
static void xpwn_screensInit(void)
{
    XPwnScreenEnumState state;
    XMemset(&state, 0, sizeof(state));
    if (g_xpwnScreensInitDone) return;
    g_xpwnScreensInitDone = true;
    /* R19 时序契约：本函数创建屏幕 DC（xpwn_screenFill → CreateDCW），
       感知声明必须先于它完成（「无窗先查屏」路径无 ensureInstance 前置）。 */
    xpwn_dpiAwarenessInit();
    EnumDisplayMonitors(NULL, NULL, xpwn_monitorEnumProc, (LPARAM)&state);
    if (state.m_registered > 0) return;
    /* 回落路径：主显示器单屏（EnumDisplayMonitors 不可用的极端环境）。
       GetSystemMetrics 口径审计（R8）：兜底屏 dpr 取 MonitorFromPoint({0,0})
       主屏值，几何仍取 SM_CXSCREEN（未感知等价，感知环境注册表通常已
       建成不走此路径）。 */
    {
        XScreen* screen = XScreen_create();
        if (screen) {
            HMONITOR monitor;
            POINT origin;
            RECT work;
            RECT monitorRect;
            work.left = 0;
            work.top = 0;
            work.right = 0;
            work.bottom = 0;
            monitorRect.left = 0;
            monitorRect.top = 0;
            monitorRect.right = GetSystemMetrics(SM_CXSCREEN);
            monitorRect.bottom = GetSystemMetrics(SM_CYSCREEN);
            SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
            origin.x = 0;
            origin.y = 0;
            monitor = MonitorFromPoint(origin, MONITOR_DEFAULTTONEAREST);
            xpwn_screenFill(screen, L"\\\\.\\DISPLAY1", monitor,
                            &monitorRect, &work);
            /* 返回 false=未登记（所有权仍在平台层）：回收防泄漏。 */
            if (XWindowSystemInterface_handleScreenAdded(screen)) {
                xpwn_screenRegister(screen, L"\\\\.\\DISPLAY1", &monitorRect);
                XGuiApplication_setPrimaryScreen(screen);
            } else {
                XClassDelete(screen);
            }
        }
    }
}

/** @brief 显示拓扑/DPI 变化差分刷新（WM_DISPLAYCHANGE；R6/R14/R22）。
 *  @details 重跑 EnumDisplayMonitors：新增监视器登记、已登记差分回填；
 *           消失监视器走 xpwn_screenRemove（同步迁移+槽位压实）。本轮
 *           一个监视器都没见到（枚举整体失败）时不做移除，防瞬时失败
 *           清空注册表。未感知（退出开关）保持旧行为（不跟踪）。 */
static void xpwn_screensRefresh(void)
{
    XPwnScreenEnumState state;
    int i;
    if (!g_xpwnScreensInitDone) return; /* 未登记过：交给惰性 init。 */
    if (!xpwn_dpiAwarenessEnabled()) return; /* unaware 旧行为。 */
    XMemset(&state, 0, sizeof(state));
    EnumDisplayMonitors(NULL, NULL, xpwn_monitorEnumProc, (LPARAM)&state);
    if (state.m_seen <= 0) return;
    /* 消失监视器：倒序移除+压实，保证 memmove 不影响未处理槽位。 */
    for (i = g_xpwnScreenCount - 1; i >= 0; --i) {
        XScreen* screen = g_xpwnScreens[i];
        if (!screen || state.m_matched[i]) continue;
        xpwn_screenRemove(screen);
    }
    xpwn_screensReselectPrimary();
}

/** @brief      主屏重选：包含原点 (0,0) 的监视器，否则取第一块登记屏幕。
 *  @details    对标 posix xpwn_screensReselectPrimary（与 QXcbConnection::
 *              updateScreen 同语义）；handleScreenRemoved 内部已晋升，此处
 *              兜底几何挪动使 (0,0) 落到别的监视器的场景。 */
static void xpwn_screensReselectPrimary(void)
{
    XScreen* best = NULL;
    int i;
    for (i = 0; i < g_xpwnScreenCount; ++i) {
        XRect geometry;
        if (!g_xpwnScreens[i]) continue;
        geometry = XScreen_geometry(g_xpwnScreens[i]);
        if (geometry.x <= 0 && geometry.y <= 0 &&
            geometry.x + geometry.width > 0 &&
            geometry.y + geometry.height > 0) {
            best = g_xpwnScreens[i];
            break;
        }
    }
    if (!best && g_xpwnScreenCount > 0) best = g_xpwnScreens[0];
    if (best) XGuiApplication_setPrimaryScreen(best);
}

/** @brief      移除一块屏幕（热拔/拓扑变化；R14 同步迁移序 + R22 压实）。
 *  @details    ①注册表注销 + screenRemoved 信号（主屏晋升在内部完成）；
 *              ②同步迁移其上全部窗口（遍历 allWindows 取 XWindow_screen
 *              ==被移除屏者：几何钳位 → setScreen → handleGeometryChange →
 *              xpwn_setGeometryForced 原生重落地——钳位后几何常与原客户区
 *              相同，普通 setGeometry 会被 :2313 去重吞掉，统一走豁免通道；
 *              禁止异步等 WM_MOVE，隐藏窗口可永不收，悬空 m_screen 被消费
 *              方解引用即 UAF）；③最后释放屏幕对象；④注册表槽位压实
 *              （memmove 前移 + count−−，防固定表反复拔插耗尽与陈旧
 *              szDevice 错配）；⑤压实后复查全部 entry->m_screen 无指向
 *              已释放屏（R20-④；迁移经 XWindow_setScreen 直改框架归属，
 *              未经 maintain——清扫仍指向已释放屏的残留簿记，NULL=未指派，
 *              下个事件由 maintain 重解析）。 */
static void xpwn_screenRemove(XScreen* screen)
{
    XScreen* target;
    XVector* windows;
    size_t k;
    int index;
    if (!screen) return;
    index = xpwn_screenIndexOf(screen);
    if (index < 0) return; /* 非本注册表对象：不处理。 */
    /* 1) 注册表注销 + screenRemoved 信号（主屏晋升在内部完成）。 */
    XWindowSystemInterface_handleScreenRemoved(screen);
    /* 2) 窗口同步迁移：屏幕已不在注册表，XWindow_screen 仍指向它的顶层
       窗口全部迁往现主屏；无主屏（全移除）时跳过。 */
    target = XScreen_primaryScreen();
    windows = XGuiApplication_allWindows();
    for (k = 0; windows && k < XVector_size_base((const XContainer*)windows);
         ++k) {
        XWindow* window = XVector_At_Base(windows, (int64_t)k, XWindow*);
        if (!window || XWindow_screen(window) != screen) continue;
        if (target) {
            XRect g = XWindow_geometry(window);
            XRect pg = XScreen_geometry(target);
            /* 几何钳位到主屏（逻辑口径）：宽高先压入，再拉回越界偏移。 */
            if (g.width > pg.width) g.width = pg.width;
            if (g.height > pg.height) g.height = pg.height;
            if (g.x < pg.x) g.x = pg.x;
            if (g.y < pg.y) g.y = pg.y;
            if (g.x + g.width > pg.x + pg.width)
                g.x = pg.x + pg.width - g.width;
            if (g.y + g.height > pg.y + pg.height)
                g.y = pg.y + pg.height - g.height;
            XWindow_setScreen(window, target); /* 发 screenChanged + dpr 直同步。 */
            XWindowSystemInterface_handleGeometryChange(window, &g);
            /* R18：框架侧重落地走去重豁免通道。 */
            xpwn_setGeometryForced(window, &g);
        } else {
            XWindow_setScreen(window, NULL); /* 无屏可迁，回退主屏语义。 */
        }
    }
    if (windows) XClassDelete((XClass*)windows);
    /* 3) 平台层持有所有权，负责释放。 */
    XClassDelete((XClass*)screen);
    /* 4) R22 槽位压实：尾段前移 + count−−（对标 posix 数组管理）。 */
    if (index < g_xpwnScreenCount - 1) {
        XMemmove(&g_xpwnScreens[index], &g_xpwnScreens[index + 1],
                sizeof(XScreen*) * (size_t)(g_xpwnScreenCount - 1 - index));
        XMemmove(&g_xpwnScreenDevices[index], &g_xpwnScreenDevices[index + 1],
                sizeof(g_xpwnScreenDevices[0]) *
                    (size_t)(g_xpwnScreenCount - 1 - index));
        XMemmove(&g_xpwnScreenNativeRects[index],
                &g_xpwnScreenNativeRects[index + 1],
                sizeof(RECT) * (size_t)(g_xpwnScreenCount - 1 - index));
    }
    --g_xpwnScreenCount;
    g_xpwnScreens[g_xpwnScreenCount] = NULL;
    XMemset(&g_xpwnScreenDevices[g_xpwnScreenCount], 0,
           sizeof(g_xpwnScreenDevices[0]));
    XMemset(&g_xpwnScreenNativeRects[g_xpwnScreenCount], 0, sizeof(RECT));
    /* 5) R20-④ 复查簿记：残留 m_screen 清零（防复用槽投毒）。 */
    for (k = 0; k < XPWN_MAX_WINDOWS; ++k) {
        if (g_xpwnEntries[k].m_screen == screen)
            g_xpwnEntries[k].m_screen = NULL;
    }
}

/** @brief      WM_DPICHANGED 屏差分回填（五步之②；R4 归一化同式）。
 *  @details    dpr=X 向 LOWORD/96（R9；Y 向差 >1px 的各向异性缩放取均值）；
 *              命中注册表屏时同步：dpr + 归一化 logicalDpi + 几何/可用区
 *              （新物理 ÷ 新 dpr）+ 原生矩形簿记。 */
static void xpwn_screenDpiChanged(HWND hwnd, UINT dpiX, UINT dpiY)
{
    XScreen* screen = xpwn_screenForHwnd(hwnd);
    HMONITOR monitor;
    MONITORINFOEXW info;
    float dpr;
    int logical;
    int index;
    if (!screen) return;
    if (dpiY > dpiX + 1 || dpiX > dpiY + 1)
        dpr = xpwn_dprFromDpi((int)((dpiX + dpiY) / 2)); /* R9 均值兜底。 */
    else
        dpr = xpwn_dprFromDpi((int)dpiX);
    /* 归一化铁律（R4）：与 xpwn_screenFill 静态回填同式。 */
    logical = (dpr > 1.0f) ? xpwn_dprRound((float)dpiX / dpr) : (int)dpiX;
    monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    if (monitor && GetMonitorInfoW(monitor, (MONITORINFO*)&info)) {
        XRect native;
        XRect nativeWork;
        native.x = info.rcMonitor.left;
        native.y = info.rcMonitor.top;
        native.width = info.rcMonitor.right - info.rcMonitor.left;
        native.height = info.rcMonitor.bottom - info.rcMonitor.top;
        nativeWork.x = info.rcWork.left;
        nativeWork.y = info.rcWork.top;
        nativeWork.width = info.rcWork.right - info.rcWork.left;
        nativeWork.height = info.rcWork.bottom - info.rcWork.top;
        index = xpwn_screenIndexOf(screen);
        XScreen_setDevicePixelRatio(screen, dpr);
        if (dpr > 1.0f) {
            XRect geometry = xpwn_nativeRectToLogical(&native, dpr);
            XRect available = xpwn_nativeRectToLogical(&nativeWork, dpr);
            XScreen_setGeometry(screen, &geometry);
            XScreen_setAvailableGeometry(screen, &available);
        } else {
            XScreen_setGeometry(screen, &native);
            XScreen_setAvailableGeometry(screen, &nativeWork);
        }
        if (index >= 0) g_xpwnScreenNativeRects[index] = info.rcMonitor;
    } else {
        XScreen_setDevicePixelRatio(screen, dpr);
    }
    XScreen_setLogicalDotsPerInch(screen, (float)logical, (float)logical);
}

/** @brief 出框换算 dpr 源（按 HWND 定位；R13）。
 *  @details 已指派窗口读 XWindow_devicePixelRatio（单源）；未指派期按
 *           窗口所在屏直查 XScreen_devicePixelRatio，禁止读缺省 1.0 快照。 */
static float xpwn_dprForHwnd(HWND hwnd)
{
    XWNPendingEntry* entry = xpwn_findByNativeWindow(hwnd);
    XScreen* screen;
    if (entry && entry->m_screen && entry->m_window)
        return XWindow_devicePixelRatio(entry->m_window);
    screen = xpwn_screenForHwnd(hwnd);
    if (screen) return XScreen_devicePixelRatio(screen);
    return 1.0f;
}

/** @brief      出框换算的 dpr 源（R13 单点定版）。
 *  @details    entry->m_screen 非空（已指派）→ XWindow_devicePixelRatio；
 *              NULL（create/首几何期）→ 按请求几何所在屏直查
 *              XScreen_devicePixelRatio；无请求几何（事件路径）→ 按窗口
 *              所在屏。禁止读缺省 1.0 快照做未指派期换算。 */
static float xpwn_outboundDpr(XWNPendingEntry* entry,
                              const XRect* requestedLogical)
{
    XScreen* screen;
    if (entry && entry->m_screen && entry->m_window)
        return XWindow_devicePixelRatio(entry->m_window);
    if (requestedLogical && requestedLogical->width > 0 &&
        requestedLogical->height > 0) {
        screen = xpwn_screenForPoint(
            requestedLogical->x + requestedLogical->width / 2,
            requestedLogical->y + requestedLogical->height / 2,
            requestedLogical->width, requestedLogical->height);
        return screen ? XScreen_devicePixelRatio(screen) : 1.0f;
    }
    if (entry && entry->m_hwnd) return xpwn_dprForHwnd(entry->m_hwnd);
    return 1.0f;
}

/** @brief      窗口→屏幕归属维护（WM_SIZE/WM_MOVE/WM_DPICHANGED handler
 *              头部、几何换算之前调用——先维护后换算）。
 *  @details    xpwn_screenForHwnd 与 entry->m_screen 比对：首次指派或变化
 *              时 XWindow_setScreen（screenChanged 信号 + dpr 快照直同步）
 *              并同步 entry->m_screen。【首次指派 heal（R13+R18）】指派
 *              变化时若落地口径与现屏 dpr 不一致（mis-pick 双向：×1.0
 *              落入 1.5 屏或反之，检测式=物理客户区 ≠ 簿记逻辑 × 现 dpr），
 *              以框架几何经 xpwn_setGeometryForced 原生重落地——普通
 *              setGeometry 的去重守卫在两方向下都逐字段相等，heal 会被
 *              静默吞掉。最小化/最大化窗口跳过 heal（客户区不代表框架
 *              几何；跨屏 DPICHANGED 的建议矩形链负责）。仅顶层（setScreen
 *              契约）；entry 无 window 借用时跳过。 */
static void xpwn_maintainScreenAssignment(XWNPendingEntry* entry)
{
    XScreen* screen;
    XWindow* window;
    float dpr;
    XRect native;
    bool changed;
    if (!entry || !entry->m_hwnd || !entry->m_window) return;
    window = entry->m_window;
    screen = xpwn_screenForHwnd(entry->m_hwnd);
    if (!screen) return;
    changed = (entry->m_screen != screen);
    if (changed) {
        entry->m_screen = screen;
        /* 首派/变化即 setScreen：发 screenChanged + dpr 快照直同步
           （XWindow_setScreen 尾部，等值短路）。 */
        XWindow_setScreen(window, screen);
    }
    if (!changed) return;
    dpr = XWindow_devicePixelRatio(window);
    /* 不按 dpr==1.0 早退：mis-pick 双向（×1.0 落入 1.5 屏或 ×1.5 落入
       1.0 屏），dpr==1.0 时检测式同样能命中反向口径差（R13+R18）。 */
    if (IsIconic(entry->m_hwnd) || IsZoomed(entry->m_hwnd)) return;
    if (!xpwn_getClientGeometry(entry->m_hwnd, &native)) return;
    /* 口径检测含原点（原仅宽高：纯位置失真永不触发 heal——外部移动在
       首派期会被静默忽略）。物理实况 vs 簿记逻辑 × 现 dpr，逐字段比对
       （xpwn_dprRound 全链唯一 round，R8-③）。
       [旋转感知 2026-10-24] 90/270 旋转态 m_client 恒逻辑轴、native 恒
       设备轴，宽高必须先按角对调投影再比对——否则旋转窗跨屏时口径检测
       恒失配，heal 把设备轴矩形当逻辑重落地、footprint 再对调一次，
       窗口被压成对调形状（账本修真后必然暴露的坑，成对修）。 */
    {
        int cw = entry->m_client.width;
        int ch = entry->m_client.height;
        int rot = XWindow_contentRotationDegrees(window);
        XRect logical;
        if (XWindow_rotationSwapsAxes(rot)) {
            int t = cw; cw = ch; ch = t;
        }
        if (entry->m_client.width > 0 &&
            native.x == xpwn_dprMul(entry->m_client.x, dpr) &&
            native.y == xpwn_dprMul(entry->m_client.y, dpr) &&
            native.width == xpwn_dprMul(cw, dpr) &&
            native.height == xpwn_dprMul(ch, dpr))
            return; /* 口径一致（含原点）：无需 heal。 */
        /* heal 采纳实况（账本归 XWindow、实况唯一真值）：以本函数头部
           取到的物理客户区按新 dpr 出框为落地口径。此前以陈旧账本
           XWindow_geometry 重落地，首派前的外部移动/落位调整（Windows
           工作区钳制、harness MoveWindow 等）会被「还原」而非「采纳」。
           重落地对实况幂等（logical×dpr==native），簿记经嵌套
           WM_SIZE/WM_MOVE 链（handler 内维护已完成）自然收敛。
           旋转态按角对调回逻辑轴再落地（与 WM_SIZE 记账同口径）。 */
        logical = xpwn_nativeRectToLogical(&native, dpr);
        if (XWindow_rotationSwapsAxes(rot)) {
            int t = logical.width;
            logical.width = logical.height;
            logical.height = t;
        }
        xpwn_setGeometryForced(window, &logical);
    }
}

/** @brief      去重豁免的重落地（R18；仅 heal 与屏移除迁移使用）。
 *  @details    跳过 xpwn_setGeometry 的 m_client 逐字段去重（相等即跳过
 *              落地），其余同链：xpwn_logicalRectToNative(×当前 dpr) →
 *              xpwn_adjustWindowRect（chrome 增量物理口径）→ SetWindowPos
 *              → 嵌套 WM_SIZE/WM_MOVE 同步派发记账收敛；消息被裁剪（如
 *              窗口未显示）时 m_client 仍为空或整场未被本次 SetWindowPos
 *              更新（陈旧值），名义写 m_client 收口（R18）。 */
static bool xpwn_setGeometryForced(XWindow* window, const XRect* logical)
{
    XWNPendingEntry* entry;
    XRect native;
    RECT rc;
    XRect before;
    float dpr;
    if (!logical) return false;
    if (!xpwn_ensureInstance()) return false;
    entry = xpwn_findByXWindow(window);
    if (!entry || !entry->m_hwnd) return false;
    dpr = xpwn_outboundDpr(entry, logical);
    native = xpwn_logicalRectToNative(logical, dpr);
    /* 内容旋转 footprint：heal 重落地与常规 setGeometry 同口径（90/270
       原生宽高对调），否则重落地会把旋转窗打回 0° footprint。 */
    if (XWindow_rotationSwapsAxes(XWindow_contentRotationDegrees(window))) {
        int t = native.width;
        native.width = native.height;
        native.height = t;
    }
    xpwn_adjustWindowRect(window, &native, &rc);
    before = entry->m_client;
    SetWindowPos(entry->m_hwnd, NULL, rc.left, rc.top,
                 rc.right - rc.left, rc.bottom - rc.top,
                 SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOOWNERZORDER);
    /* 名义兜底：SetWindowPos 消息被裁剪时（窗口未显示等）簿记不悬空——
       m_client 仍为空，或嵌套 WM_SIZE/WM_MOVE 根本没跑（与入场快照逐
       字段相等=未更新，含陈旧非零值场景）都名义写；真实落地后本式恰为
       幂等（落地客户区=logical×dpr÷dpr）。 */
    if (entry->m_client.width == 0 ||
        (entry->m_client.x == before.x && entry->m_client.y == before.y &&
         entry->m_client.width == before.width &&
         entry->m_client.height == before.height))
        entry->m_client = *logical;
    return true;
}

/** @brief 主屏 dpr（grabWindow 全屏路径用；无屏回落 1.0 直通）。 */
static float xpwn_primaryScreenDpr(void)
{
    XScreen* screen = XScreen_primaryScreen();
    return screen ? XScreen_devicePixelRatio(screen) : 1.0f;
}

/** @brief 主屏整屏原生矩形（物理虚拟桌面坐标；注册表空返回 false）。 */
static bool xpwn_primaryScreenNativeRect(RECT* out)
{
    XScreen* screen;
    int index;
    if (!out) return false;
    screen = XScreen_primaryScreen();
    if (!screen) return false;
    index = xpwn_screenIndexOf(screen);
    if (index < 0) return false;
    *out = g_xpwnScreenNativeRects[index];
    return true;
}

#else /* !XSCREEN_ON || !XGUIAPPLICATION_ON || !XWINDOWSYSTEMINTERFACE_ON */

static void xpwn_screensInit(void) { }
static void xpwn_screensRefresh(void) { }
static void xpwn_screenDpiChanged(HWND hwnd, UINT dpiX, UINT dpiY)
{ (void)hwnd; (void)dpiX; (void)dpiY; }
static float xpwn_dprForHwnd(HWND hwnd) { (void)hwnd; return 1.0f; }
static float xpwn_outboundDpr(XWNPendingEntry* entry, const XRect* rect)
{ (void)entry; (void)rect; return 1.0f; }
static void xpwn_maintainScreenAssignment(XWNPendingEntry* entry) { (void)entry; }
static bool xpwn_primaryScreenNativeRect(RECT* out) { (void)out; return false; }
static float xpwn_primaryScreenDpr(void) { return 1.0f; }

#endif /* XSCREEN_ON && XGUIAPPLICATION_ON && XWINDOWSYSTEMINTERFACE_ON */

/** @brief      从鼠标消息 lParam 取客户区/全局坐标并统一 ÷dpr 出框
 *              （R3 四路收拢点：滚轮/按键/移动/NC Tool 共用；dpr==1 直通）。
 *  @details    屏幕类消息（滚轮/NC）lParam 为全局物理坐标：全局出口取
 *              raw、客户区出口经 ScreenToClient；客户类消息（按键/移动）
 *              相反，全局经 ClientToScreen——换算保持物理口径执行，仅
 *              出口 ÷dpr。失败时坐标不被改写，按输入口径兜底（与既有
 *              分支同语义）。装饰层拖拽/改尺寸的增量锚按全局系计算
 *              （客户区系随窗口移动自指——posix 同教训）。 */
static void xpwn_mousePosToLogical(const XWNPendingEntry* entry, HWND hwnd,
                                   LPARAM lParam, bool isScreen,
                                   XPoint* position, XPoint* globalPosition)
{
    POINT pt;
    POINT global;
    float dpr = xpwn_dprForHwnd(hwnd);
    pt.x = (int)(short)LOWORD(lParam);
    pt.y = (int)(short)HIWORD(lParam);
    global = pt;
    if (hwnd) {
        if (isScreen)
            ScreenToClient(hwnd, &pt);
        else
            ClientToScreen(hwnd, &global);
    }
    if (position) {
        position->x = xpwn_dprDiv(pt.x, dpr);
        position->y = xpwn_dprDiv(pt.y, dpr);
    }
    if (globalPosition) {
        globalPosition->x = xpwn_dprDiv(global.x, dpr);
        globalPosition->y = xpwn_dprDiv(global.y, dpr);
    }
    /* 内容旋转：设备轴客户坐标 R⁻¹ 回逻辑轴（NC 命中路径 position 归
       消费方系统过程，不参与内容命中，由调用方传 NULL 豁免）。 */
    xpwn_rotationClientToLogical(entry, position);
}

/* ==================== 事件泵（平台后端提供） ==================== */

bool XPlatformNativeWindow_processPendingEvents(void)
{
    MSG msg;
    bool delivered = false;
    BOOL got;
    if (!g_xpwnClassRegistered) return false;
    /* 首次泵时惰性登记屏幕（枚举/主屏选定；此后幂等）。与 X11 后端
       同构：放在泵而非连接期，保证应用单例已发布、信号有接收方。 */
    xpwn_screensInit();
    /* 移动压缩（降低低配主机拖拽负载；对标 Qt Windows 侧合帧与本仓
       fbdev/X11 输入泵同圈口径）：同 hwnd 同键位的连续 WM_MOUSEMOVE
       只派发末条——预读下条消息（PM_NOREMOVE），仍是同窗 MOVE 才取走
       当前条保留新条继续折叠。拖拽语义按绝对位置无状态重算，中间移
       动帧丢尾无损；重排昂贵时一圈积压的移动帧折叠为一次注入，重排
       频率自动钳到事件循环圈频率。非同窗 MOVE 即断链照常派发，时序
       逐位不变（触摸/笔合成 MOVE 已在 WndProc 签名过滤，不入队列）。 */
    while ((got = PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) != 0) {
        if (got == -1) break; /* 出错：终止本次泵空。 */
        if (msg.message == WM_QUIT) {
            /* WM_QUIT 不派发；仅记录，供未来退出策略使用。 */
            g_xpwnQuitReceived = true;
            continue;
        }
        if (msg.message == WM_MOUSEMOVE) {
            bool latest = false;
            while (!latest) {
                MSG next;
                if (!PeekMessageW(&next, msg.hwnd, WM_MOUSEMOVE,
                                  WM_MOUSEMOVE, PM_NOREMOVE)) {
                    latest = true;
                    break;
                }
                if (next.hwnd == msg.hwnd &&
                    next.wParam == msg.wParam) {
                    MSG drop;
                    /* 同窗同键位的新 MOVE 在队：取走旧条，新条留队供
                       下轮继续折叠（wParam=按键掩码，键位变化=手势状
                       态变化不可折叠）。 */
                    PeekMessageW(&drop, msg.hwnd, WM_MOUSEMOVE,
                                 WM_MOUSEMOVE, PM_REMOVE);
                    msg = next;
                } else {
                    latest = true;
                }
            }
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
        delivered = true;
    }
    return delivered;
}

/* 主循环双源等待（对标 QEventDispatcher 的统一等待点，与 POSIX 端
 * waitForEvents 的 X11 fd + ring fd 双源 poll 语义镜像）：消息队列经
 * QS_ALLINPUT 参与，全局 ring 的 IOCP 端口句柄作为可等待对象参与
 * （完成包入队即变信号态）。醒来分源处理：IOCP 就绪先非阻塞批量
 * drain（processReady 内部 pollPlatform -> 排空 SQ -> drainCQ ->
 * dispatchCQEntry），消息就绪再泵空——先 IOCP 后消息，避免高频消息
 * 反复抢占饿死网络完成。网络模块裁剪（XAbstractNetIoRing_ON=0）或
 * ring 未启用时退化为单源等待，行为与既往一致。约定：启用双源等待
 * 期间，ring 自身的 waitForEvents 阻塞路径不得另处使用（单线程模型
 * 下自然成立；两处竞争同一 IOCP 队列会互偷完成包）。 */
bool XPlatformNativeWindow_waitForEvents(int maxMilliseconds)
{
    DWORD rc;
    DWORD msec;
#if XAbstractNetIoRing_ON
    HANDLE handles[1];
    DWORD handleCount = 0;
    bool ringReady = false;
    XAbstractNetIoRing* ring = NULL;
    ring = XAbstractNetIoRing_global();
    if (ring && XAbstractNetIoRing_isEnabled(ring)) {
        HANDLE iocp = XNetIoRingWin32_iocpHandle(
            (XNetIoRingWin32*)ring);
        if (iocp && iocp != INVALID_HANDLE_VALUE) {
            handles[handleCount++] = iocp;
        }
    }
#endif /* XAbstractNetIoRing_ON */
    if (!xpwn_ensureInstance()) return false;
    msec = maxMilliseconds < 0 ? INFINITE : (DWORD)maxMilliseconds;
#if XAbstractNetIoRing_ON
    rc = MsgWaitForMultipleObjects(handleCount, handleCount ? handles : NULL,
                                   FALSE, msec, QS_ALLINPUT);
    if (handleCount && rc == WAIT_OBJECT_0) {
        /* IOCP 就绪：批量 drain 完成包并投递事件（非阻塞语义由
           processReady 内部 pollPlatform 的 GQCS(timeout=0) 保证）。 */
        ring = XAbstractNetIoRing_global();
        if (ring && XAbstractNetIoRing_isEnabled(ring)) {
            XAbstractNetIoRing_processReady(ring);
            ringReady = true;
        }
    }
    if (rc == WAIT_OBJECT_0 + handleCount || rc == WAIT_TIMEOUT) {
        /* 消息信号（WAIT_OBJECT_0 + nCount）或超时（超时也可能是 IOCP
           句柄在 msec 内未入包）：消息侧一律再尝试泵一轮，保持与
           单源版本相同的唤醒后必泵语义。 */
        return XPlatformNativeWindow_processPendingEvents();
    }
    if (rc > WAIT_OBJECT_0 && rc <= WAIT_OBJECT_0 + handleCount) {
        /* 句柄区间其他索引（当前仅 1 个句柄，防御性处理）。 */
        ring = XAbstractNetIoRing_global();
        if (ring && XAbstractNetIoRing_isEnabled(ring)) {
            XAbstractNetIoRing_processReady(ring);
            ringReady = true;
        }
        return XPlatformNativeWindow_processPendingEvents();
    }
    if (rc == WAIT_FAILED) return false;
    /* ringReady 分支未泵消息：网络事件已投递，本次无 GUI 事件可泵，
       与 POSIX 版「仅 ring 就绪返回 false」的语义一致。 */
    (void)ringReady;
    return false;
#else
    rc = MsgWaitForMultipleObjects(0u, NULL, FALSE, msec, QS_ALLINPUT);
    if (rc != WAIT_OBJECT_0) return false;
    return XPlatformNativeWindow_processPendingEvents();
#endif /* XAbstractNetIoRing_ON */
}

bool XPlatformNativeWindow_queryKeyboardModifiers(
        XKeyboardModifiers* outModifiers)
{
    if (!outModifiers || !xpwn_ensureInstance()) return false;
    *outModifiers = xpwn_translateModifiers();
    return true;
}

/* ==================== Win32 CLIPBOARD 后端（系统剪贴板 API） ====================
 * 对标 QWindowsClipboard：应用复制时 OpenClipboard + EmptyClipboard
 * 认领系统剪贴板并立即渲染数据（不做延迟渲染，无需 WM_RENDERFORMAT），
 * 其他应用粘贴由系统直接回数；本进程属主状态经 WM_CLIPBOARDUPDATE
 * 监听，外部应用认领时经 selectionRevoked 反向通知上层（对标
 * QXcbClipboard 的 SelectionClear 通知路径）。文本走 CF_UNICODETEXT
 * （UTF-8 <-> UTF-16 转换，旧程序 ANSI 文本回退），HTML 走
 * "HTML Format"（CF_HTML 0.9 协议头，片段偏移按 UTF-8 字节计），
 * image/png 走注册格式 "PNG"/"image/png" 原样透传（解码在
 * XClipboard_image 经 XImageCodec 完成，与 X11 后端透传策略一致）。
 * 分配器纪律：text 回调结果按契约以 XMalloc_System 分配（调用方
 * XFree_System 释放），mimeData 借用接收缓冲同为 System 族，各分配
 * 与释放严格同族配对；GlobalAlloc 块在 SetClipboardData 成功后归
 * 系统所有，失败路径自行 GlobalFree。 */
#if XCLIPBOARD_ON

/** @brief 本进程写入会话的 mime 格式名单容量（与 X11 后端镜像同规模）。 */
#define XPWN_CLIP_MAX_FORMATS 8

/** @brief 剪贴板属主状态（写入会话）：mime 名单 + 持有标志。 */
static bool g_xpwnClipOwnSession; /**< 本进程当前持有系统剪贴板。 */
static char g_xpwnClipFormatNames[XPWN_CLIP_MAX_FORMATS]
                                 [XCLIPBOARD_FORMAT_NAME_MAX];
static int g_xpwnClipFormatCount; /**< 会话名单实际个数。 */

/** @brief mimeData 借用语义接收缓冲（System 分配；数据在下次后端调用
 *  前有效，对标 X11 后端 m_recv）。 */
static unsigned char* g_xpwnClipRecv;
static int g_xpwnClipRecvLen;

/** @brief 注册格式句柄缓存（RegisterClipboardFormatW 进程内幂等）。 */
static UINT g_xpwnClipFmtHtml;
static UINT g_xpwnClipFmtPng;
static UINT g_xpwnClipFmtPngMime;

/** @brief 复位写入会话（仅本地名单与标志；不动系统剪贴板）。 */
static void xpwn_clipResetSession(void)
{
    g_xpwnClipFormatCount = 0;
    g_xpwnClipOwnSession = false;
}

/** @brief 定长拷贝 mime 格式名（含结束符；避免 MSVC strn* 安全告警）。 */
static void xpwn_clipCopyFormatName(char* dst, const char* src)
{
    int i;
    for (i = 0; i + 1 < XCLIPBOARD_FORMAT_NAME_MAX && src[i]; ++i)
        dst[i] = src[i];
    dst[i] = '\0';
}

/** @brief 在会话名单登记 mime 格式（已存在或名单满则跳过）。 */
static void xpwn_clipSessionAdd(const char* mime)
{
    int i;
    if (!mime || !mime[0]) return;
    for (i = 0; i < g_xpwnClipFormatCount; ++i) {
        if (strcmp(g_xpwnClipFormatNames[i], mime) == 0) return;
    }
    if (g_xpwnClipFormatCount >= XPWN_CLIP_MAX_FORMATS) return;
    xpwn_clipCopyFormatName(g_xpwnClipFormatNames[g_xpwnClipFormatCount],
                            mime);
    ++g_xpwnClipFormatCount;
}

/** @brief ring 窗口消息源回调：WM_CLIPBOARDUPDATE → 剪贴板更新处理。 */
static void xpwn_clipUpdateCb(void* ud, HWND hwnd, WPARAM wp, LPARAM lp);

/** @brief 取剪贴板监听窗口并注册更新通知（幂等）。
 *  [2026-11-21 迁移] 不再自建窗口：Windows 上进程的窗口消息源统一收敛到
 *  XNetIoRingWin32 的 message-only 窗口（ring 级事件源）——剪贴板经
 *  registerWindowSource(WM_CLIPBOARDUPDATE) 挂靠，监听也加在 ring 窗口上。
 *  此前本文件自建「XinYueCClipboard」专用隐藏窗（对标 QWindowsClipboard），
 *  与 ring 窗口重复；收敛后 GUI/非 GUI 一律一个窗口。 */
static bool xpwn_clipEnsureWindow(void)
{
    XAbstractNetIoRing* ring;
    XNetIoRingWin32*    wring;
    if (g_xpwnClipHwnd) return true;
#if !XAbstractNetIoRing_ON
    /* 环裁剪构建（嵌入式；win32 桌面恒 ON）：无 ring 可挂靠，保留旧的自建
     * 专用窗路径作为裁剪态回退。桌面正常构建不走此分支。 */
    if (!xpwn_ensureInstance()) return false;
    g_xpwnClipHwnd = CreateWindowExW(0, XPWN_CLASS_NAME, L"XinYueCClipboard",
                                     WS_POPUP, 0, 0, 0, 0,
                                     NULL, NULL, g_xpwnInstance, NULL);
    if (!g_xpwnClipHwnd) return false;
    AddClipboardFormatListener(g_xpwnClipHwnd);
    return true;
#else
    ring = XAbstractNetIoRing_global();
    if (!ring) return false;                    /* ring 未就绪：剪贴板不可用 */
    wring = (XNetIoRingWin32*)ring;
    g_xpwnClipHwnd = XNetIoRingWin32_msgWindow(wring);
    if (!g_xpwnClipHwnd) return false;
    if (!AddClipboardFormatListener(g_xpwnClipHwnd)) return false;
    if (!XNetIoRingWin32_registerWindowSource(
            wring, WM_CLIPBOARDUPDATE, xpwn_clipUpdateCb, NULL))
        return false;
    return true;
#endif
}

/** @brief ring 窗口消息源回调：WM_CLIPBOARDUPDATE → 剪贴板更新处理。 */
static void xpwn_clipUpdateCb(void* ud, HWND hwnd, WPARAM wp, LPARAM lp)
{
    (void)ud; (void)hwnd; (void)wp; (void)lp;
    xpwn_clipHandleClipboardUpdate();
}

/** @brief 打开剪贴板（独占资源，与其他进程竞争时短退避重试）。 */
static bool xpwn_clipOpen(void)
{
    int attempt;
    for (attempt = 0; attempt < 5; ++attempt) {
        if (OpenClipboard(g_xpwnClipHwnd)) return true;
        Sleep(2);
    }
    return false;
}

/** @brief 取注册格式句柄（惰性注册并缓存；失败返回 0）。 */
static UINT xpwn_clipRegisteredFormat(LPCWSTR name, UINT* cache)
{
    if (*cache == 0) *cache = RegisterClipboardFormatW(name);
    return *cache;
}

/** @brief 全局块内 UTF-16 文本的有效长度（按第一个 NUL 截断，返回
 *  wchar 元素个数；GlobalSize 为分配粒度，可能大于实际文本）。 */
static int xpwn_clipWideCount(const wchar_t* wide, SIZE_T bytes)
{
    SIZE_T i;
    SIZE_T count = bytes / sizeof(wchar_t);
    for (i = 0; i < count; ++i) {
        if (wide[i] == L'\0') break;
    }
    return (int)i;
}

/** @brief UTF-16 转 UTF-8（System 分配器分配；clipboard text 契约要求
 *  调用方 XFree_System 释放，与 Hybrid 系分配器不可混用）。 */
static char* xpwn_clipWideToUtf8System(const wchar_t* wide, int wcharCount)
{
    char* utf8;
    int bytes;
    if (!wide || wcharCount <= 0) return NULL;
    bytes = WideCharToMultiByte(CP_UTF8, 0, wide, wcharCount,
                                NULL, 0, NULL, NULL);
    if (bytes <= 0) return NULL;
    utf8 = (char*)XMalloc_System((size_t)bytes + 1u);
    if (!utf8) return NULL;
    if (WideCharToMultiByte(CP_UTF8, 0, wide, wcharCount,
                            utf8, bytes, NULL, NULL) != bytes) {
        XFree_System(utf8);
        return NULL;
    }
    utf8[bytes] = '\0';
    return utf8;
}

/** @brief CF_TEXT（ANSI）转 UTF-8：CP_ACP -> UTF-16 两跳（旧程序仅登记
 *  ANSI 文本的兜底路径）。 */
static char* xpwn_clipAnsiToUtf8System(const char* ansi)
{
    int wchars;
    wchar_t* wide;
    char* utf8;
    if (!ansi || !ansi[0]) return NULL;
    wchars = MultiByteToWideChar(CP_ACP, 0, ansi, -1, NULL, 0); /* 含 NUL。 */
    if (wchars <= 1) return NULL;
    wide = (wchar_t*)XMalloc_Hybrid(sizeof(wchar_t) * (size_t)wchars);
    if (!wide) return NULL;
    MultiByteToWideChar(CP_ACP, 0, ansi, -1, wide, wchars);
    utf8 = xpwn_clipWideToUtf8System(wide, wchars - 1); /* 去掉 NUL。 */
    XFree_Hybrid(wide);
    return utf8;
}

/** @brief 字节串复制进 GMEM_MOVEABLE 全局块（SetClipboardData 前置；
 *  成功提交后所有权移交系统，失败路径由调用方 GlobalFree）。 */
static HGLOBAL xpwn_clipRawGlobal(const unsigned char* data, int len)
{
    HGLOBAL handle;
    void* dst;
    if (len <= 0) return NULL;
    handle = GlobalAlloc(GMEM_MOVEABLE, (SIZE_T)len);
    if (!handle) return NULL;
    dst = GlobalLock(handle);
    if (!dst) {
        GlobalFree(handle);
        return NULL;
    }
    XMemcpy(dst, data, (size_t)len);
    GlobalUnlock(handle);
    return handle;
}

/** @brief 写 10 位定宽十进制（CF_HTML 偏移字段，含前导零）。 */
static void xpwn_clipWriteOffset10(char* dst, int value)
{
    int i;
    for (i = 9; i >= 0; --i) {
        dst[i] = (char)('0' + value % 10);
        value /= 10;
    }
}

/** @brief 构造 "HTML Format"（CF_HTML 0.9 协议）全局块；布局对标
 *  QWindowsMimeHtml::convertFromMime：定宽偏移头 + 固定包裹骨架，
 *  偏移按 UTF-8 字节计。失败返回 NULL。 */
static HGLOBAL xpwn_clipBuildHtmlFormat(const unsigned char* html, int len)
{
    static const char kHead[] =
        "Version:0.9\r\n"
        "StartHTML:0000000000\r\nEndHTML:0000000000\r\n"
        "StartFragment:0000000000\r\nEndFragment:0000000000\r\n";
    static const char kPre[] = "<html><body>\r\n<!--StartFragment-->";
    static const char kPost[] = "<!--EndFragment-->\r\n</body>\r\n</html>";
    const int headLen = (int)sizeof(kHead) - 1;
    const int startHtml = headLen;
    const int fragStart = startHtml + (int)(sizeof(kPre) - 1);
    const int fragEnd = fragStart + len;
    const int endHtml = fragEnd + (int)(sizeof(kPost) - 1);
    HGLOBAL handle;
    char* payload;
    char* dst;
    if (len <= 0) return NULL;
    handle = GlobalAlloc(GMEM_MOVEABLE, (SIZE_T)endHtml + 1u);
    if (!handle) return NULL;
    payload = (char*)GlobalLock(handle);
    if (!payload) {
        GlobalFree(handle);
        return NULL;
    }
    XMemcpy(payload, kHead, (size_t)headLen);
    dst = payload + headLen;
    XMemcpy(dst, kPre, sizeof(kPre) - 1);
    dst += (int)(sizeof(kPre) - 1);
    XMemcpy(dst, html, (size_t)len);
    dst += len;
    XMemcpy(dst, kPost, sizeof(kPost) - 1);
    /* 回填偏移：Version 行后依次 StartHTML/EndHTML/StartFragment/
       EndFragment 的 10 位数字段（段长为协议定长，逐段推进填写）。 */
    dst = payload;
    dst += sizeof("Version:0.9\r\n") - 1;
    dst += sizeof("StartHTML:") - 1;
    xpwn_clipWriteOffset10(dst, startHtml);
    dst += 10 + (int)(sizeof("\r\n") - 1);
    dst += sizeof("EndHTML:") - 1;
    xpwn_clipWriteOffset10(dst, endHtml);
    dst += 10 + (int)(sizeof("\r\n") - 1);
    dst += sizeof("StartFragment:") - 1;
    xpwn_clipWriteOffset10(dst, fragStart);
    dst += 10 + (int)(sizeof("\r\n") - 1);
    dst += sizeof("EndFragment:") - 1;
    xpwn_clipWriteOffset10(dst, fragEnd);
    GlobalUnlock(handle);
    return handle;
}

/** @brief 在 CF_HTML 头部找 "Key:<十进制>" 偏移值（缺省返回 -1）。 */
static int xpwn_clipHtmlHeaderValue(const char* payload, int payloadLen,
                                    const char* key)
{
    int keyLen = (int)strlen(key);
    int limit = payloadLen - keyLen;
    int i;
    if (limit > 512) limit = 512; /* 协议头区域恒在载荷前部。 */
    for (i = 0; i < limit; ++i) {
        if (payload[i] == key[0] &&
            XMemcmp(payload + i, key, (size_t)keyLen) == 0) {
            int value = 0;
            int j = i + keyLen;
            if (j >= payloadLen || payload[j] != ':') continue;
            for (++j; j < payloadLen && payload[j] >= '0'
                      && payload[j] <= '9'; ++j) {
                value = value * 10 + (payload[j] - '0');
            }
            return value;
        }
    }
    return -1;
}

/** @brief 把字节串落入接收缓冲并返回借用指针（mimeData 借用语义落点；
 *  缓冲复用/扩容均在 System 族内配对）。 */
static const unsigned char* xpwn_clipRecvStore(const unsigned char* data,
                                               int len)
{
    unsigned char* buf;
    if (len <= 0) return NULL;
    buf = (unsigned char*)XRealloc_System(g_xpwnClipRecv, (size_t)len);
    if (!buf) return NULL;
    XMemcpy(buf, data, (size_t)len);
    g_xpwnClipRecv = buf;
    g_xpwnClipRecvLen = len;
    return buf;
}

/* 后端 mimeData 回调：按 mime 名读系统剪贴板并落入接收缓冲（借用
 * 语义：*data 仅在下次后端调用前有效）。text/plain 读 CF_UNICODETEXT
 * （回退 CF_TEXT）；text/html 解析 CF_HTML 片段偏移后截取片段；
 * image/png 读注册格式原始字节。 */
static bool xpwn_clipBackendMimeData(void* ud, int mode, const char* format,
                                     const unsigned char** data, int* len)
{
    const unsigned char* payload = NULL;
    int payloadLen = 0;
    (void)ud;
    if (!data || !len || !format ||
        mode != (int)XClipboardMode_Clipboard)
        return false;
    *data = NULL;
    *len = 0;
    if (!xpwn_clipEnsureWindow()) return false;
    if (strcmp(format, "text/plain") == 0) {
        HGLOBAL handle;
        if (!IsClipboardFormatAvailable(CF_UNICODETEXT) &&
            !IsClipboardFormatAvailable(CF_TEXT))
            return false;
        if (!xpwn_clipOpen()) return false;
        handle = (HGLOBAL)GetClipboardData(CF_UNICODETEXT);
        if (handle) {
            const wchar_t* wide = (const wchar_t*)GlobalLock(handle);
            if (wide) {
                SIZE_T bytes = GlobalSize(handle);
                char* utf8 = NULL;
                if (bytes >= sizeof(wchar_t))
                    utf8 = xpwn_clipWideToUtf8System(
                        wide, xpwn_clipWideCount(wide, bytes));
                GlobalUnlock(handle);
                if (utf8) {
                    payloadLen = (int)strlen(utf8);
                    payload = xpwn_clipRecvStore((const unsigned char*)utf8,
                                                 payloadLen);
                    XFree_System(utf8);
                }
            }
        } else {
            handle = (HGLOBAL)GetClipboardData(CF_TEXT);
            if (handle) {
                const char* ansi = (const char*)GlobalLock(handle);
                if (ansi) {
                    char* utf8 = xpwn_clipAnsiToUtf8System(ansi);
                    GlobalUnlock(handle);
                    if (utf8) {
                        payloadLen = (int)strlen(utf8);
                        payload = xpwn_clipRecvStore(
                            (const unsigned char*)utf8, payloadLen);
                        XFree_System(utf8);
                    }
                }
            }
        }
        CloseClipboard();
    } else if (strcmp(format, "text/html") == 0) {
        UINT fmt = xpwn_clipRegisteredFormat(L"HTML Format",
                                             &g_xpwnClipFmtHtml);
        HGLOBAL handle;
        if (!fmt || !IsClipboardFormatAvailable(fmt)) return false;
        if (!xpwn_clipOpen()) return false;
        handle = (HGLOBAL)GetClipboardData(fmt);
        if (handle) {
            const char* raw = (const char*)GlobalLock(handle);
            if (raw) {
                SIZE_T bytes = GlobalSize(handle);
                int start = xpwn_clipHtmlHeaderValue(raw, (int)bytes,
                                                     "StartFragment");
                int end = xpwn_clipHtmlHeaderValue(raw, (int)bytes,
                                                   "EndFragment");
                int from;
                int to;
                GlobalUnlock(handle);
                /* 头部解析成功取片段字节（CF_HTML 片段偏移按字节计）；
                   缺头/越界回退整段载荷。 */
                if (start >= 0 && end > start && end <= (int)bytes) {
                    from = start;
                    to = end;
                } else {
                    from = 0;
                    to = (int)bytes;
                }
                payloadLen = to - from;
                payload = xpwn_clipRecvStore((const unsigned char*)raw + from,
                                             payloadLen);
            }
        }
        CloseClipboard();
    } else if (strcmp(format, "image/png") == 0) {
        UINT fmt = xpwn_clipRegisteredFormat(L"PNG", &g_xpwnClipFmtPng);
        HGLOBAL handle;
        if (!fmt || !IsClipboardFormatAvailable(fmt))
            fmt = xpwn_clipRegisteredFormat(L"image/png",
                                            &g_xpwnClipFmtPngMime);
        if (!fmt || !IsClipboardFormatAvailable(fmt)) return false;
        if (!xpwn_clipOpen()) return false;
        handle = (HGLOBAL)GetClipboardData(fmt);
        if (handle) {
            const unsigned char* raw = (const unsigned char*)GlobalLock(handle);
            if (raw) {
                /* 注册格式载荷按 GlobalSize 透传（PNG 解码止于 IEND 块，
                   分配粒度补零不影响；对标 X11 原样透传策略）。 */
                payloadLen = (int)GlobalSize(handle);
                payload = xpwn_clipRecvStore(raw, payloadLen);
                GlobalUnlock(handle);
            }
        }
        CloseClipboard();
    } else {
        return false;
    }
    if (!payload || payloadLen <= 0) return false;
    *data = payload;
    *len = payloadLen;
    return true;
}

/* 后端 setMimeData 回调：认领所有权（首次 EmptyClipboard）后逐格式
 * 写系统板（对标 QXcbClipboard::setMimeData 逐格式登记；XClipboard
 * 上层先行的 clear 后端回调已 Empty，此处对独立调用兜底）。 */
static bool xpwn_clipBackendSetMimeData(void* ud, int mode, const char* format,
                                        const unsigned char* data, int len)
{
    UINT winFmt;
    HGLOBAL handle = NULL;
    bool ok = false;
    (void)ud;
    if (!format || !data || len <= 0 ||
        mode != (int)XClipboardMode_Clipboard)
        return false;
    if (!xpwn_clipEnsureWindow() || !xpwn_clipOpen()) return false;
    if (!g_xpwnClipOwnSession || GetClipboardOwner() != g_xpwnClipHwnd) {
        /* 首次认领（或外部期间被夺）：清空系统板并把属主设为专用
           窗口，同时开启本进程写入会话。 */
        EmptyClipboard();
        xpwn_clipResetSession();
        g_xpwnClipOwnSession = true;
    }
    if (strcmp(format, "text/plain") == 0) {
        /* UTF-8 -> UTF-16 后按 CF_UNICODETEXT 登记（Windows 文本标准
           格式，须 NUL 结尾；对标 QWindowsMimeText）。 */
        int wchars = MultiByteToWideChar(CP_UTF8, 0, (const char*)data,
                                         len, NULL, 0);
        if (wchars > 0) {
            handle = GlobalAlloc(GMEM_MOVEABLE,
                                 sizeof(wchar_t) * ((size_t)wchars + 1u));
            if (handle) {
                wchar_t* wide = (wchar_t*)GlobalLock(handle);
                if (wide) {
                    MultiByteToWideChar(CP_UTF8, 0, (const char*)data,
                                        len, wide, wchars);
                    wide[wchars] = L'\0';
                    GlobalUnlock(handle);
                } else {
                    GlobalFree(handle);
                    handle = NULL;
                }
            }
        }
        winFmt = CF_UNICODETEXT;
    } else if (strcmp(format, "text/html") == 0) {
        winFmt = xpwn_clipRegisteredFormat(L"HTML Format",
                                           &g_xpwnClipFmtHtml);
        handle = xpwn_clipBuildHtmlFormat(data, len);
    } else if (strcmp(format, "image/png") == 0) {
        /* 注册格式 "PNG"（Chromium/Office 等的剪贴板约定名）原样透传。 */
        winFmt = xpwn_clipRegisteredFormat(L"PNG", &g_xpwnClipFmtPng);
        handle = xpwn_clipRawGlobal(data, len);
    } else {
        /* 其余 mime 名原样注册为 Windows 注册格式后透传（对标 X11
           后端以 mime 名作目标原子）。 */
        winFmt = RegisterClipboardFormatA(format);
        if (winFmt == 0) {
            CloseClipboard();
            return false;
        }
        handle = xpwn_clipRawGlobal(data, len);
    }
    if (handle) {
        /* SetClipboardData 成功后 HGLOBAL 归系统所有；失败必须自释放。 */
        if (SetClipboardData(winFmt, handle)) {
            xpwn_clipSessionAdd(format);
            ok = true;
        } else {
            GlobalFree(handle);
        }
    }
    CloseClipboard();
    return ok;
}

/* 后端 text 回调：读系统剪贴板文本（CF_UNICODETEXT 优先，回退
 * CF_TEXT）转 UTF-8 返回；结果按契约以 System 分配器分配（调用方
 * XFree_System 释放）。不支持模式（Selection/FindBuffer）返回 false，
 * 与 X11 后端原子为 None 的分支一致。 */
static bool xpwn_clipBackendText(void* ud, int mode, char** outText)
{
    char* utf8 = NULL;
    (void)ud;
    if (!outText || mode != (int)XClipboardMode_Clipboard) return false;
    *outText = NULL;
    if (!IsClipboardFormatAvailable(CF_UNICODETEXT) &&
        !IsClipboardFormatAvailable(CF_TEXT))
        return false;
    if (!xpwn_clipEnsureWindow() || !xpwn_clipOpen()) return false;
    if (IsClipboardFormatAvailable(CF_UNICODETEXT)) {
        HGLOBAL handle = (HGLOBAL)GetClipboardData(CF_UNICODETEXT);
        const wchar_t* wide =
            handle ? (const wchar_t*)GlobalLock(handle) : NULL;
        if (wide) {
            SIZE_T bytes = GlobalSize(handle);
            if (bytes >= sizeof(wchar_t))
                utf8 = xpwn_clipWideToUtf8System(
                    wide, xpwn_clipWideCount(wide, bytes));
            GlobalUnlock(handle);
        }
    } else {
        HGLOBAL handle = (HGLOBAL)GetClipboardData(CF_TEXT);
        const char* ansi = handle ? (const char*)GlobalLock(handle) : NULL;
        if (ansi) {
            utf8 = xpwn_clipAnsiToUtf8System(ansi);
            GlobalUnlock(handle);
        }
    }
    CloseClipboard();
    if (!utf8) return false;
    *outText = utf8;
    return true;
}

/* 后端 setText 回调：归一到 setMimeData 的 text/plain 写入路径（与
 * X11 后端 setText/setMimeData 镜像互通设计一致）。 */
static bool xpwn_clipBackendSetText(void* ud, int mode, const char* text)
{
    if (!text) return false;
    return xpwn_clipBackendSetMimeData(ud, mode, "text/plain",
                                       (const unsigned char*)text,
                                       (int)strlen(text));
}

/* 后端 clear 回调：EmptyClipboard 清空数据并把属主设为本进程专用
 * 窗口（空板同样登记为本进程会话，使后续逐格式写入不再重复 Empty）；
 * 不支持模式无操作（对齐 X11 后端原子为 None 的分支）。 */
static bool xpwn_clipBackendClear(void* ud, int mode)
{
    (void)ud;
    if (mode != (int)XClipboardMode_Clipboard) return true;
    if (!xpwn_clipEnsureWindow() || !xpwn_clipOpen()) return false;
    EmptyClipboard();
    xpwn_clipResetSession();
    g_xpwnClipOwnSession = true;
    CloseClipboard();
    return true;
}

/* 后端 formats 回调：本进程会话→回报名单；外部所有→枚举系统格式并
 * 把已知代理名映射为 mime（text/plain、text/html、image/png；未知
 * 注册格式暂不暴露，对标 Qt 平台映射已知格式集合）。 */
static int xpwn_clipBackendFormats(void* ud, int mode,
                                   char outFormats[][64], int max)
{
    int count = 0;
    (void)ud;
    if (!outFormats || max <= 0 || mode != (int)XClipboardMode_Clipboard)
        return 0;
    if (!xpwn_clipEnsureWindow()) return 0;
    if (g_xpwnClipOwnSession && GetClipboardOwner() == g_xpwnClipHwnd) {
        int i;
        for (i = 0; i < g_xpwnClipFormatCount && count < max; ++i) {
            xpwn_clipCopyFormatName(outFormats[count],
                                    g_xpwnClipFormatNames[i]);
            ++count;
        }
        return count;
    }
    if (CountClipboardFormats() == 0) return 0; /* 空板快速返回。 */
    if (!xpwn_clipOpen()) return 0;
    {
        UINT fmt = 0;
        bool havePlain = false;
        wchar_t name[XCLIPBOARD_FORMAT_NAME_MAX];
        while ((fmt = EnumClipboardFormats(fmt)) != 0 && count < max) {
            const char* mapped = NULL;
            if (fmt == CF_UNICODETEXT || fmt == CF_TEXT) {
                if (!havePlain) {
                    mapped = "text/plain";
                    havePlain = true;
                }
            } else if (fmt >= 0xC000u) {
                /* 注册格式：已知代理名映射为 mime（对标 X11 TARGETS
                   的原子名映射）。 */
                if (GetClipboardFormatNameW(
                        fmt, name,
                        (int)(sizeof(name) / sizeof(name[0]) - 1)) > 0) {
                    if (wcscmp(name, L"HTML Format") == 0)
                        mapped = "text/html";
                    else if (wcscmp(name, L"PNG") == 0 ||
                             wcscmp(name, L"image/png") == 0)
                        mapped = "image/png";
                }
            }
            if (mapped) {
                xpwn_clipCopyFormatName(outFormats[count], mapped);
                ++count;
            }
        }
    }
    CloseClipboard();
    return count;
}

/** @brief WM_CLIPBOARDUPDATE 处理：外部应用认领系统剪贴板时复位本
 *  进程会话并经后端契约反向通知上层（对标 QXcbClipboard 的
 *  SelectionClear -> handleSelectionClearRequest：复位 ownerData 并
 *  发射 changed）。本进程写入触发的更新（属主仍为专用窗口）忽略。
 *  定义位于 g_xpwnClipBackend 之后（引用其成员）。 */
static XClipboardBackend g_xpwnClipBackend = {
    .ud = NULL,                        /* ud（平台用户数据）。 */
    .text = xpwn_clipBackendText,      /* text */
    .setText = xpwn_clipBackendSetText, /* setText */
    .clear = xpwn_clipBackendClear,    /* clear */
    .supportsSelection = false,        /* supportsSelection（Win32 无
                                          PRIMARY 选择区，Selection 模式
                                          保持进程内语义）。 */
    .selectionRevoked = XClipboard_backendSelectionRevoked, /* selectionRevoked（反向通知
                                                             入口）。 */
    .formats = xpwn_clipBackendFormats, /* formats（mime 多格式枚举）。 */
    .mimeData = xpwn_clipBackendMimeData, /* mimeData（按格式借用读取）。 */
    .setMimeData = xpwn_clipBackendSetMimeData, /* setMimeData（逐格式写系统板）。 */
    /* 尾字段 setIncrTimeoutMs：原位置初始化省略（结构体补零 NULL）。
     * Win32 无 INCR 语义，留 NULL 为 no-op（见 XClipboard.h 尾字段注释）。 */
    .setIncrTimeoutMs = NULL
};

static void xpwn_clipHandleClipboardUpdate(void)
{
    if (GetClipboardOwner() == g_xpwnClipHwnd) return;
    if (!g_xpwnClipOwnSession) return;
    xpwn_clipResetSession();
    if (g_xpwnClipBackend.selectionRevoked)
        g_xpwnClipBackend.selectionRevoked(g_xpwnClipBackend.ud,
                                           (int)XClipboardMode_Clipboard);
}

void XPlatformNativeWindow_installClipboardBackend(void)
{
    XClipboard_installBackend(&g_xpwnClipBackend);
}

#endif /* XCLIPBOARD_ON */

/* ==================== 可用性与生命周期（平台后端提供） ==================== */

bool XPlatformNativeWindow_isAvailable(void)
{
    return xpwn_ensureInstance();
}

bool XPlatformNativeWindow_create(XWindow* window)
{
    XWNPendingEntry* entry;
    HWND hwnd;
    XRect geom;
    XRect native;
    XRect client;
    RECT rc;
    int w, h;
    XString* title;
    float createDpr;
    if (!window) return false;
    if (!xpwn_ensureInstance()) return false;
    /* 窗口几何落位前保证屏幕注册表就绪：首个窗口之前 Widget 层可能
       查询主屏做首显居中（xpwn_screensInit 幂等）。 */
    xpwn_screensInit();
    entry = xpwn_findByXWindow(window);
    if (entry) return true; /* 幂等：已登记直接成功。 */
    entry = xpwn_findFreeSlot();
    if (!entry) return false;

    geom = XWindow_geometry(window);
    w = geom.width < 1 ? 1 : geom.width;
    h = geom.height < 1 ? 1 : geom.height;
    /* R13：create 期 dpr 按请求几何所在屏直查（未指派期禁读缺省 1.0
       快照）；chrome 增量在 ×dpr 之后调用（物理口径）。 */
    createDpr = xpwn_outboundDpr(NULL, &geom);
    native = xpwn_logicalRectToNative(&geom, createDpr);
    /* 内容旋转 footprint（对标 posix 建窗期 applyRotationFootprint）：
       create 前已 setContentRotation 的窗口，原生 footprint 按角对调
       （逻辑 700x1000 ↔ 设备 1000x700），内容在 present 层转置上屏。 */
    {
        int createRot = XWindow_contentRotationDegrees(window);
        if (XWindow_rotationSwapsAxes(createRot)) {
            int t = native.width;
            native.width = native.height;
            native.height = t;
        }
    }
    xpwn_adjustWindowRect(window, &native, &rc);
    /* Owner 归属（对标 qwindowswindow.cpp:784-786「Parent: Use transient
       parent for top levels」+ 921-923 传入 CreateWindowEx）：transient
       parent 作为 hWndParent——对话框合并进父窗任务栏项、保持「对话框
       在父之上」Z 序、父窗销毁连带收掉 owned 窗（与 XWindow_destroy
       次序天然对齐）。未设 transient parent 时保持 NULL（独立顶层）。 */
    {
        XWindow* tp = XWindow_transientParent(window);
        XWNPendingEntry* tpe = tp ? xpwn_findByXWindow(tp) : NULL;
        hwnd = CreateWindowExW(xpwn_windowExStyle(window), XPWN_CLASS_NAME,
                               L"", xpwn_windowStyle(window),
                               rc.left, rc.top,
                               rc.right - rc.left, rc.bottom - rc.top,
                               (tpe && tpe->m_hwnd && IsWindow(tpe->m_hwnd))
                                   ? tpe->m_hwnd
                                   : NULL,
                               NULL, g_xpwnInstance, window);
    }
    if (!hwnd) return false;

    entry->m_hwnd = hwnd;
    entry->m_window = window;
    entry->m_visible = false;
    /* 内部窗口无回链（头文件字段契约「内部窗口为 NULL」）：槽位复用时
     * 显式落盘，杜绝继承回池槽位的陈旧 m_oldProc。 */
    entry->m_oldProc = NULL;
    entry->m_hcursor = NULL;   /* 新窗口无框架光标：类光标（箭头）兜底。 */
    entry->m_cursorSet = false;
#if XSCREEN_ON
    /* R20-①：create 期未指派（NULL）；首个 WM_SIZE/MOVE 由
       xpwn_maintainScreenAssignment 收敛指派（mis-pick 经 heal 重落地）。 */
    entry->m_screen = NULL;
#endif
    /* 客户区簿记为逻辑口径：create 物理客户区 ÷ create 期 dpr（与请求
       几何同空间，R8-③/R18）；读取失败按请求几何兜底。旋转窗的原生
       footprint 已按角对调（见上方 createRot 段），故此处再对调回逻辑轴
       （与 WM_SIZE 侧同口径）。 */
    if (xpwn_getClientGeometry(hwnd, &client))
        client = xpwn_nativeRectToLogical(&client, createDpr);
    else
        client = geom;
    entry->m_appliedRotation = XWindow_contentRotationDegrees(window);
    entry->m_presentLogW = 0; /* 复用槽位防陈旧（正常路径 destroy 已清）。 */
    entry->m_presentLogH = 0;
    entry->m_presentRot = 0;
    entry->m_fullscreenApplied = false;
    if (XWindow_rotationSwapsAxes(entry->m_appliedRotation)) {
        int t = client.width;
        client.width = client.height;
        client.height = t;
    }
    entry->m_client = client;
#if XSCREEN_ON
    /* 创建即收敛屏幕指派/dpr 快照（+50 根因收口）：此前唯一播种口在
       WM_SIZE/WM_MOVE 处理器，而建窗期到达的 WM_SIZE/WM_MOVE 因 entry
       尚未登记被丢弃（缺口B），建后 setGeometry 又被 m_client 去重短路
       ——弹出层族终生死 dpr 消息：present 腿读桥接窗缺省 dpr 1.0，与
       原生/输入腿的每屏真值口径分裂（逻辑表面 1:1 糊进 ×dpr 原生窗）。
       此刻 entry 已注册、xpwn_screensInit 已跑、HWND 存活：
       XWindow_setScreen 发 screenChanged 并把 dpr 快照直同步到监视器
       真值，弹层/工具窗/对话框出生即同步，不再依赖「事后必须来一条
       WM_MOVE/WM_SIZE」。mis-pick 经 heal 采纳实况（xpwn_maintain-
       ScreenAssignment），嵌套消息簿记自然收敛。 */
    xpwn_maintainScreenAssignment(entry);
#endif
    /* 缺口B 收口（创建期实况回写，账本归 XWindow）：CreateWindowExW
       期间的 WM_MOVE/WM_SIZE 因 entry 未登记全部丢弃，Windows 侧任何
       落位调整（工作区钳制等）不进 m_geometry——entry->m_client（刚按
       实况记账）与请求几何不等时把实况反灌框架账本。防递归三保障：
       此时 XWindow.c:909 已置 m_created、:926 已置 m_nativeWindowAttached，
       回推 XPlatformNativeWindow_setGeometry(实况) 与 entry->m_client
       逐字段相等被去重短路，零 SetWindowPos（heal 重落地走
       xpwn_setGeometryForced 豁免通道，不受此去重影响）。 */
    if (entry->m_client.x != geom.x || entry->m_client.y != geom.y ||
        entry->m_client.width != geom.width ||
        entry->m_client.height != geom.height) {
        XWindowSystemInterface_handleGeometryChange(window, &entry->m_client);
    }
    DragAcceptFiles(hwnd, TRUE);
    /* 初始标题同步（公共层 createHandle 后也会再同步，这里是兜底）。 */
    title = XWindow_title(window);
    xpwn_applyTitle(hwnd, title);
    if (title) XClassDelete((XClass*)title);
    return true;
}

void XPlatformNativeWindow_destroy(XWindow* window)
{
    XWNPendingEntry* entry;
    HWND hwnd;
    if (!window) return;
    entry = xpwn_findByXWindow(window);
    if (!entry || !entry->m_hwnd) return;
    hwnd = entry->m_hwnd;
    if (entry->m_oldProc && IsWindow(hwnd))
        SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)entry->m_oldProc);
    entry->m_hwnd = NULL;
    entry->m_window = NULL;
    entry->m_visible = false;
    entry->m_mouseInside = false;
    entry->m_client = (XRect){0, 0, 0, 0};
    entry->m_presentLogW = 0; /* present 基准随销毁清零（槽位复用防陈旧）。 */
    entry->m_presentLogH = 0;
    entry->m_presentRot = 0;
    entry->m_fullscreenApplied = false;
#if XSCREEN_ON
    /* R20-②：指派簿记随槽位回池一并清零（与 WM_NCDESTROY 分支同口径；
       陈旧非 NULL 使复用槽新窗 outboundDpr 误走「已指派」分支）。 */
    entry->m_screen = NULL;
#endif
    /* 槽位即回池：必须连同 m_oldProc 一并清零（与 WM_NCDESTROY 分支同
     * 口径）。否则旧值残留在可复用槽上，内部建窗路径不写 m_oldProc，
     * 新窗口继承旧链——若旧值为 xpwn_wndProc（对外挂接内部窗口的产物），
     * 未处理消息在 wndProc 尾端经 callPreviousProc 自链，栈溢出（实测
     * 崩溃：dock setFloating 新窗命中被 foreign 测试毒化的槽位）。 */
    entry->m_oldProc = NULL;
    /* 光标接管随窗口脱钩：共享句柄无资源可放，仅复位状态（attachForeign
       走 memset 已覆盖）。 */
    entry->m_hcursor = NULL;
    entry->m_cursorSet = false;
    /* 拖放注销：与 create/attachForeign 的 DragAcceptFiles(hwnd, TRUE)
       成对；外部窗口存活脱钩时不经 DestroyWindow，必须显式 FALSE。 */
    if (hwnd && IsWindow(hwnd))
        DragAcceptFiles(hwnd, FALSE);
    /* 外部窗口只恢复过程并解除登记，不销毁调用方拥有的 HWND。 */
    if (hwnd && IsWindow(hwnd) &&
        XWindow_type(window) != XWindowType_ForeignWindow)
        DestroyWindow(hwnd);
}

bool XPlatformNativeWindow_attachForeign(XWindow* window, XWindowId nativeId)
{
    XWNPendingEntry* entry;
    HWND hwnd = (HWND)(uintptr_t)nativeId;
    WNDPROC oldProc;
    XRect client;
    if (!window || !hwnd || !IsWindow(hwnd) || !xpwn_ensureInstance()) return false;
    if (xpwn_findByXWindow(window)) return true;
    entry = xpwn_findFreeSlot();
    if (!entry) return false;
    SetLastError(0);
    oldProc = (WNDPROC)(uintptr_t)SetWindowLongPtrW(
        hwnd, GWLP_WNDPROC, (LONG_PTR)xpwn_wndProc);
    if (!oldProc && GetLastError() != 0) return false;
    if (oldProc == xpwn_wndProc) {
        /* 目标窗口本就用本类过程（内部窗口被二次认领/重复挂接）：链回
         * 自己必然在未处理消息的尾端转发里无限递归（callPreviousProc→
         * CallWindowProcW→本过程→…栈溢出），按内部窗口口径不设回链。 */
        oldProc = NULL;
    }
    /* memset 全零覆盖含 R20-① 的 m_screen（attachForeign 语义=全新簿记）。 */
    XMemset(entry, 0, sizeof(*entry));
    entry->m_hwnd = hwnd;
    entry->m_window = window;
    entry->m_oldProc = oldProc;
    /* 客户区簿记为逻辑口径（物理 ÷ 窗口所在屏 dpr；未指派期直查）。 */
    if (xpwn_getClientGeometry(hwnd, &client))
        entry->m_client = xpwn_nativeRectToLogical(
            &client, xpwn_outboundDpr(entry, NULL));
    DragAcceptFiles(hwnd, TRUE);
    return true;
}

/* ==================== 属性同步（平台后端提供） ==================== */

bool XPlatformNativeWindow_setVisible(XWindow* window, bool visible)
{
    XWNPendingEntry* entry;
    if (!xpwn_ensureInstance()) return false;
    entry = xpwn_findByXWindow(window);
    if (!entry || !entry->m_hwnd) return false;
    ShowWindow(entry->m_hwnd, visible ? SW_SHOW : SW_HIDE);
    return true;
}

/** @brief  平台侧真全屏进/出（2026-10-24，对标 Qt QWindowsWindow::
 *          setWindowState_sys 的 FullScreen 腿）。
 *  @details SW_SHOWMAXIMIZED 只铺**工作区**——任务栏仍占一行，用户实测
 *           「不算全屏」（Linux 走 WM 的 _NET_WM_STATE_FULLSCREEN 恒正
 *           常，差异确属平台侧）。真全屏：进=保存 placement/样式 → 摘
 *           WS_OVERLAPPEDWINDOW 换 WS_POPUP（去原生框，shell 前景全屏
 *           检测的前提）→ SetWindowPos 贴满**整屏矩形**（rcMonitor，
 *           非工作区）→ WM_SIZE 链按当前角回写框架账本（旋转态天然旋
 *           转感知，与安卓平台侧 setWindowState 同责）。出=恢复样式 +
 *           SetWindowPlacement（showCmd 改写 SW_SHOWNORMAL，不隐性改可
 *           见性/最大化态，状态机归框架管）+ SWP_FRAMECHANGED 重算外框。
 *           框架对原生窗不做全屏几何（软件路径仅无 WM 环境），平台是
 *           唯一落地口；重复同步经 m_fullscreenApplied 幂等。 */
static void xpwn_applyFullscreen(XWNPendingEntry* entry, bool enter)
{
    HWND hwnd = entry->m_hwnd;
    if (!hwnd) return;
    if (enter) {
        WINDOWPLACEMENT placement;
        MONITORINFO mi;
        if (entry->m_fullscreenApplied) {
            /* 重复进入幂等：最小化中先恢复可见并重贴整屏。 */
            if (IsIconic(hwnd)) {
                ShowWindow(hwnd, SW_SHOW);
                mi.cbSize = sizeof(mi);
                if (GetMonitorInfoW(
                        MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST),
                        &mi))
                    SetWindowPos(hwnd, HWND_TOP, mi.rcMonitor.left,
                                 mi.rcMonitor.top,
                                 mi.rcMonitor.right - mi.rcMonitor.left,
                                 mi.rcMonitor.bottom - mi.rcMonitor.top,
                                 SWP_NOACTIVATE | SWP_NOOWNERZORDER |
                                     SWP_FRAMECHANGED);
            }
            return;
        }
        placement.length = sizeof(placement);
        mi.cbSize = sizeof(mi);
        if (!GetWindowPlacement(hwnd, &placement)) return;
        if (!GetMonitorInfoW(
                MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi))
            return;
        entry->m_savedFsPlacement = placement;
        entry->m_savedFsStyle =
            (DWORD)GetWindowLongPtrW(hwnd, GWL_STYLE);
        /* 生效标志先于样式换血/贴屏置位：SetWindowPos 同步派发 WM_SIZE，
           WM_SIZE 侧状态回填按 m_fullscreenApplied 分流报 FullScreen——
           后置会让首条 WM_SIZE 报 NoState，把框架刚请求的 FullScreen 位
           冲掉（窗口实际已全屏、框架状态漂回普通，状态栏/复选框失同步）。 */
        entry->m_fullscreenApplied = true;
        SetWindowLongPtrW(hwnd, GWL_STYLE,
                          (LONG_PTR)((entry->m_savedFsStyle &
                                      ~WS_OVERLAPPEDWINDOW) |
                                     WS_POPUP));
        SetWindowPos(hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top,
                     mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top,
                     SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        if (IsIconic(hwnd)) ShowWindow(hwnd, SW_SHOW);
        return;
    }
    if (!entry->m_fullscreenApplied) return;
    entry->m_fullscreenApplied = false;
    SetWindowLongPtrW(hwnd, GWL_STYLE, (LONG_PTR)entry->m_savedFsStyle);
    entry->m_savedFsPlacement.length = sizeof(WINDOWPLACEMENT);
    entry->m_savedFsPlacement.showCmd = SW_SHOWNORMAL;
    SetWindowPlacement(hwnd, &entry->m_savedFsPlacement);
    SetWindowPos(hwnd, NULL, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE |
                     SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
}

/**
 * @brief      同步窗口状态到 Win32 原生窗口（对标 QPlatformWindow::setWindowState）。
 * @details    Qt 的 windows 平台插件在 setWindowState 里按状态选择
 *             ShowWindow 命令（SW_MAXIMIZE/SW_MINIMIZE/SW_RESTORE）或
 *             对全屏单独处理。这里按 XWindowState_* 位掩码（与 XWindow.h
 *             取值一致：Minimized=0x1、Maximized=0x2、FullScreen=0x4）
 *             选择同一组命令。ShowWindow 同步派发 WM_SIZE，原生几何
 *             记录随之更新；框架侧的窗口几何经既有 WM_SIZE 通路回写。
 *             全屏走 xpwn_applyFullscreen 真全屏（SW_SHOWMAXIMIZED 只铺
 *             工作区、任务栏仍在——2026-10-24 根修）。
 *             仅对已创建的原生窗口生效，未创建时安全 no-op。
 * @param      window 目标窗口；可为 NULL。
 * @param      state  状态位掩码；0 恢复普通态。
 * @return     true 已同步；false 未创建/平台不可用。
 */
bool XPlatformNativeWindow_setWindowState(XWindow* window, uint32_t state)
{
    XWNPendingEntry* entry;
    if (!xpwn_ensureInstance()) return false;
    entry = xpwn_findByXWindow(window);
    if (!entry || !entry->m_hwnd) return false;
    /* 位值与 XWindowState_* 对齐：Minimized 0x1 / Maximized 0x2 /
       FullScreen 0x4。优先级沿用 XWindow_effectiveState：
       Minimized > FullScreen > Maximized > 普通。 */
    if (state & 0x1u)
        ShowWindow(entry->m_hwnd, SW_MINIMIZE);
    else if (state & 0x4u)
        xpwn_applyFullscreen(entry, true);
    else if (state & 0x2u) {
        xpwn_applyFullscreen(entry, false); /* 全屏中转最大化：先退出真全屏。 */
        ShowWindow(entry->m_hwnd, SW_MAXIMIZE);
    } else {
        if (entry->m_fullscreenApplied)
            xpwn_applyFullscreen(entry, false);
        else
            ShowWindow(entry->m_hwnd, SW_RESTORE);
    }
    return true;
}

bool XPlatformNativeWindow_setWindowFlags(XWindow* window, uint32_t flags)
{
    /* 装饰相关风格位落地：目标样式由窗口类型与 CSD 抑制位共同决定
     * （xpwn_windowStyle，与创建期同一来源），抑制位/类型已由调用方
     * 先于本函数刷新（XWidget_setWindowFlags 先置 CSD 抑制位，XWindow_
     * setFlags 先更新 m_flags 再进入本函数），动态切 FramelessWindow-
     * Hint/自定义条挂摘后原生样式即时生效（对标 posix 管线 setWindow-
     * Flags 折入 _MOTIF_WM_HINTS 重写；QWindowsWindow::setWindowFlags
     * 的 SetWindowLong 通路）。其余提示位（工具窗/置顶/穿透等）落地
     * 仍属 TODO（见下）。 */
    XWNPendingEntry* entry;
    DWORD wantStyle;
    DWORD haveStyle;
    DWORD exStyle;
    RECT rc;
    (void)flags;
    if (!window || !xpwn_ensureInstance()) return false;
    entry = xpwn_findByXWindow(window);
    if (!entry || !entry->m_hwnd) return false;
    wantStyle = xpwn_windowStyle(window);
    haveStyle = (DWORD)GetWindowLongPtrW(entry->m_hwnd, GWL_STYLE);
    /* 可见位不进 xpwn_windowStyle（那是「装饰形态」的单一来源，展示与否
       由 ShowWindow 管）：SetWindowLongPtr(GWL_STYLE, ...) 是**整体替换**，
       直接写 wantStyle 会把 WS_VISIBLE 清掉——窗口当场消失，而框架侧
       m_visible 仍为真，随后 setVisible(true) 因同值早退、ShowWindow 再不
       被调用，窗口永久不回来（用户观感即「卡死」；2026-10-23 实测
       style 0x94000000→0x84000000，vis 1→0）。故保留原可见位参与替换，
       且判等比较也带上它，免得可见态下每次都比不相等而白跑一遍
       SetWindowLongPtr+SetWindowPos。 */
    wantStyle |= (haveStyle & WS_VISIBLE);
    if (haveStyle == wantStyle)
        return true;
    exStyle = (DWORD)GetWindowLongPtrW(entry->m_hwnd, GWL_EXSTYLE);
    SetWindowLongPtrW(entry->m_hwnd, GWL_STYLE, (LONG_PTR)wantStyle);
    /* 风格位改变外框换算：以现客户端几何（逻辑口径）×dpr 还原物理客户
     * 矩形后按新样式重算外框（chrome 增量物理口径）并 SWP_FRAMECHANGED
     * 落地（如去 WS_CAPTION 后外框收缩而客户区变大），客户端几何保持
     * 不变，杜绝 WM_SIZE 回环造成布局跳动。 */
    {
        XRect native = xpwn_logicalRectToNative(
            &entry->m_client, xpwn_outboundDpr(entry, NULL));
        rc.left = native.x;
        rc.top = native.y;
        rc.right = native.x + native.width;
        rc.bottom = native.y + native.height;
    }
    AdjustWindowRectEx(&rc, wantStyle, FALSE, exStyle);
    SetWindowPos(entry->m_hwnd, NULL, rc.left, rc.top,
                 rc.right - rc.left, rc.bottom - rc.top,
                 SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOOWNERZORDER |
                 SWP_FRAMECHANGED);
    /* TODO：对标 QWindowsWindow::setWindowFlags，剩余提示位经
       SetWindowLong 落地 WS_EX_TOOLWINDOW/WS_EX_TOPMOST/WS_EX_TRANSPARENT/
       WS_EX_NOACTIVATE 等；落地后此函数返回值与公共层语义对齐。 */
    return true;
}

bool XPlatformNativeWindow_setTransientParent(XWindow* window,
                                              XWindow* parent)
{
    XWNPendingEntry* entry;
    XWNPendingEntry* ownerEntry;
    HWND hwnd;
    HWND ownerHwnd;
    if (!window || !xpwn_ensureInstance()) return false;
    entry = xpwn_findByXWindow(window);
    /* 任一方未建柄：返回 true，留给建窗期通路——create 以
       XWindow_transientParent 作 hWndParent 一次性建出 owned 窗。 */
    if (!entry || !entry->m_hwnd) return true;
    hwnd = entry->m_hwnd;
    ownerEntry = parent ? xpwn_findByXWindow(parent) : NULL;
    ownerHwnd = (ownerEntry && ownerEntry->m_hwnd &&
                 IsWindow(ownerEntry->m_hwnd)) ? ownerEntry->m_hwnd : NULL;
    if (!ownerHwnd || ownerHwnd == hwnd) return true;
    /* 迟到 setTransientParent 的原生落地（对标 QWindowsWindow::setWindow
       的 owner 重挂）：GWLP_HWNDPARENT 换主即建立 Win32 owned 语义——
       owner 激活/raise 不再改变 owned 窗相对次序（框架自有 SetWindowPos
       均带 SWP_NOOWNERZORDER，不破坏该保证）。 */
    if ((HWND)(void*)(uintptr_t)GetWindowLongPtrW(hwnd, GWLP_HWNDPARENT) !=
        ownerHwnd)
        SetWindowLongPtrW(hwnd, GWLP_HWNDPARENT, (LONG_PTR)ownerHwnd);
    /* 立即抬到 owner 之上（SWP_NOACTIVATE 保持 Z 序与激活解耦，与
       raise 同式；NOMOVE/NOSIZE 只动堆叠）。 */
    SetWindowPos(hwnd, HWND_TOP, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    return true;
}

bool XPlatformNativeWindow_setGeometry(XWindow* window, const XRect* geometry)
{
    XWNPendingEntry* entry;
    XRect native;
    RECT rc;
    float dpr;
    int rot;
    if (!geometry) return false;
    if (!xpwn_ensureInstance()) return false;
    entry = xpwn_findByXWindow(window);
    if (!entry || !entry->m_hwnd) return false;
    rot = XWindow_contentRotationDegrees(window);
    /* 去重：与最近一次记录/应用的客户端几何（逻辑口径）一致则跳过（防
       WM_SIZE/WM_MOVE 回环）。heal/屏移除迁移类同值重落地必须走
       xpwn_setGeometryForced 豁免通道（R18），禁经本入口。
       [旋转代际 2026-10-23] 去重加「已应用旋转角」：角变而逻辑几何相等
       （0↔180）时也要重落一次，让整帧重绘闩与新角同帧生效；win32 不
       对调原生宽高（见下方 footprint 说明），故本维度只做代际区分。 */
    if (geometry->x == entry->m_client.x &&
        geometry->y == entry->m_client.y &&
        geometry->width == entry->m_client.width &&
        geometry->height == entry->m_client.height &&
        rot == entry->m_appliedRotation)
    {
        /* 保险带：被去重吞掉的几何操作同样收敛屏幕指派/dpr 快照——
           create 期主修（xpwn_maintainScreenAssignment 直调）之外，
           此处兜住「建后从未收到过任何未去重几何操作」的窗口。changed
           才动作（首派/跨屏），稳态逐字段比对后立即返回，零副作用。 */
        xpwn_maintainScreenAssignment(entry);
        return true;
    }
    dpr = xpwn_outboundDpr(entry, geometry);
    native = xpwn_logicalRectToNative(geometry, dpr);
    /* [弹层落位域·win32 对齐 posix 2026-10-24] 瞬态弹层（组合框下拉等）
       的原生落位：控件层给的是**逻辑全局**坐标（XComboBox
       xcombo_popupReposition：父链逻辑偏移累加 + 顶层逻辑原点），而旋转窗
       的原生 footprint 是对调后的设备矩形——弹层要贴着 opener 出现，必须
       以「opener 逻辑原点 + 旋转正变换（弹层逻辑局部矩形，
       XWindowRotation.h MapRect 像素下标口径，与 present/输入同源）」为
       落位锚点。否则切方向后弹层落在旧角度对应的位置、甚至跑出窗口外，
       用户看到的是「选项点不到/像卡死」。
       与 posix（Drive/Posix/Graphics/XPlatformNativeWindow_posix.c
       「弹层落位域·X11」段，2026-10-22 收口）**同序同源**：①在去重之后
       （上方早退恒吃逻辑值，先换算会把设备锚点经 echo 回灌成逻辑账本，
       弹层绕 opener 原点 90° 步进游走）；②在 footprint 对调之前（MapRect
       入口宽高必须是逻辑值，对调后再换算会偏 (h-w)）。
       门=类型 Popup + 非零有效旋转角 + 有瞬态父。
       ⚠ 尺寸不在此改动：MapRect 出的是设备**位置**，设备**尺寸**由紧随其
       后的 footprint 对调（90/270 宽高互换）统一给出——与 posix 的
       applyRotationFootprint 同序同源，两侧必须成对。此前 win32 曾在此
       额外采用 dev 宽高并跳过 footprint 对调（双重对调风险面），本次
       统一收敛到 posix 形态：位置与尺寸各自单一来源，杜绝二次对调。 */
    if (XWindow_type(window) == XWindowType_Popup)
    {
        XWindow* opener = XWindow_transientParent(window);
        int rotPop = XWindow_contentRotationDegrees(window);
        if (rotPop != 0 && opener)
        {
            XRect local;
            XRect dev;
            local.x = native.x - XWindow_x(opener);
            local.y = native.y - XWindow_y(opener);
            local.width = native.width;
            local.height = native.height;
            XWindow_rotationMapRect(rotPop,
                                    XWindow_width(opener),
                                    XWindow_height(opener),
                                    &local.x, &local.y,
                                    &local.width, &local.height,
                                    &dev.x, &dev.y,
                                    &dev.width, &dev.height);
            native.x = XWindow_x(opener) + dev.x;
            native.y = XWindow_y(opener) + dev.y;
        }
    }
    /* 内容旋转 footprint（对标 posix setGeometry 的 applyRotationFootprint）：
       逻辑几何恒为框架侧尺寸（90/270 时 700x1000），而**原生窗的物理
       footprint 是对调后的设备尺寸**（1000x700）——旋转发生在 present 上屏
       （逻辑帧逐设备像素 R⁻¹ 转置后画满原生客户区），原生窗本身不变形。
       两侧口径必须成对：WM_SIZE 报告的是设备轴客户区，记账时按角对调回
       逻辑轴（见该分支），否则 m_client 与 setGeometry 去重基准错位、
       几何反复回灌。
       ⚠ 勿因「窗口形状没变」而删掉此处对调：删掉后逻辑 700x1000 直接
       成为原生物理尺寸，而旋转内容需要 1000x700 的设备空间 → 内容被裁
       掉（用户实测「东西好多都没了」）。
       ⚠ 弹层同样适用（与 posix 一致）：弹层的设备尺寸=其逻辑尺寸对调，
       与上面的设备锚点成对，二者缺一即落位/尺寸错配。 */
    if (XWindow_rotationSwapsAxes(rot)) {
        int t = native.width;
        native.width = native.height;
        native.height = t;
    }
    entry->m_appliedRotation = rot;
    xpwn_adjustWindowRect(window, &native, &rc);
    {
        XRect before = entry->m_client;
        SetWindowPos(entry->m_hwnd, NULL, rc.left, rc.top,
                     rc.right - rc.left, rc.bottom - rc.top,
                     SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOOWNERZORDER);
        /* SetWindowPos 同步派发 WM_SIZE/WM_MOVE，本后端记录已随之更新（
           WM_SIZE 侧按当前角对调回逻辑轴）；消息被裁剪（窗口未显示）
           或**根本不来**（0↔90/270 换向原生 footprint 不变，2026-10-24
           取证实测：换向后无 WM_SIZE，m_client 停在 0° 旧账——输入 R⁻¹
           反查镜像越界即「90° 点不动」根因）时，与 xpwn_setGeometryForced
           同款名义兜底把账本收口到逻辑几何。真实落地后本式恰为幂等
           （WM_SIZE 已按同口径记账，逐字段相等即跳过）。 */
        if (entry->m_client.width == 0 ||
            (entry->m_client.x == before.x && entry->m_client.y == before.y &&
             entry->m_client.width == before.width &&
             entry->m_client.height == before.height))
            entry->m_client = *geometry;
    }
    /* present 基准随几何落地同步（2026-10-24）：只由 present 落账有个
       盲区——回 0° 后备存储重接零拷贝、present 被旁路，基准停在上一个
       旋转角（实测 270→0 后点击仍按 270 反查，0° 版「点不动」）。几何
       落地即按现角+实际/名义逻辑客户尺寸落基准；旋转态随后续 present
       每帧覆盖（同值幂等），0° 恒早退零扰动。 */
    entry->m_presentRot = rot;
    entry->m_presentLogW = entry->m_client.width;
    entry->m_presentLogH = entry->m_client.height;
    return true;
}

bool XPlatformNativeWindow_deferGeometry(XWindow* window, bool deferred)
{
    /* Win32 增量改尺寸管线（SetWindowPos 同步派发 WM_SIZE）无「服务器先
       黑、客户端后补」窗口期，本任务不引入挂起批语义，恒 no-op。 */
    (void)window; (void)deferred;
    return false;
}

bool XPlatformNativeWindow_setTitle(XWindow* window, const XString* title)
{
    XWNPendingEntry* entry;
    if (!xpwn_ensureInstance()) return false;
    entry = xpwn_findByXWindow(window);
    if (!entry || !entry->m_hwnd) return false;
    xpwn_applyTitle(entry->m_hwnd, title);
    return true;
}

bool XPlatformNativeWindow_setWindowIconText(XWindow* window,
                                             const XString* iconText)
{
    /* 对标 Qt 6.8：QWidgetPrivate::setWindowIconText_sys 仅在
       QT_CONFIG(xcb) 下落到平台（qwidget.cpp:6080-6092），Win32 构建
       没有窗口图标文本通道（任务栏/Alt-Tab 用的是窗口标题）⇒ no-op。 */
    (void)window;
    (void)iconText;
    return false;
}

bool XPlatformNativeWindow_setIcon(XWindow* window, const XIcon* icon)
{
    /* Win32 窗口图标主通道=窗口类资源（exe `1 ICON`，ensureInstance 注册
       时已全类生效，新建窗口自动带图标）；这里对既有窗口按需 WM_SETICON
       刷新（对标 QWindowsWindow::setIcon 的 setWindowIcon 消息路径）。
       运行期 XIcon→HICON 位图转换链路不引入：exe 资源即同一图源（rc
       注入的 Test/XGuiDemo/res/xgui.ico），无资源时 LoadIconW 返回 NULL
       ——NULL 句柄发送会**清除**窗口图标，故仅在取到时才发送。 */
    HICON iconBig;
    HICON iconSmall;
    XWNPendingEntry* entry;
    (void)icon;
    if (!xpwn_ensureInstance()) return false;
    entry = xpwn_findByXWindow(window);
    if (!entry || !entry->m_hwnd) return false;
    iconBig = LoadIconW(g_xpwnInstance, (LPCWSTR)(uintptr_t)1);
    if (!iconBig) return false;
    iconSmall = (HICON)LoadImageW(g_xpwnInstance, (LPCWSTR)(uintptr_t)1,
                                  IMAGE_ICON,
                                  GetSystemMetrics(SM_CXSMICON),
                                  GetSystemMetrics(SM_CYSMICON),
                                  LR_DEFAULTCOLOR);
    SendMessageW(entry->m_hwnd, WM_SETICON, ICON_BIG, (LPARAM)iconBig);
    SendMessageW(entry->m_hwnd, WM_SETICON, ICON_SMALL, (LPARAM)iconSmall);
    return true;
}

bool XPlatformNativeWindow_setSizeHints(XWindow* window)
{
    /* Win32 尺寸约束走 WM_GETMINMAXINFO（min/max 尺寸消息路径），
     * 无 X11 式 WM_NORMAL_HINTS 属性可写，no-op。 */
    (void)window;
    return true;
}

bool XPlatformNativeWindow_setKeyboardGrabEnabled(XWindow* window, bool grab)
{
    XWNPendingEntry* entry;
    if (!xpwn_ensureInstance()) return false;
    entry = xpwn_findByXWindow(window);
    if (!entry || !entry->m_hwnd) return false;
    if (grab) {
        SetFocus(entry->m_hwnd);
        return GetFocus() == entry->m_hwnd;
    }
    if (GetFocus() == entry->m_hwnd) SetFocus(NULL);
    return true;
}

bool XPlatformNativeWindow_setMouseGrabEnabled(XWindow* window, bool grab)
{
    XWNPendingEntry* entry;
    if (!xpwn_ensureInstance()) return false;
    entry = xpwn_findByXWindow(window);
    if (!entry || !entry->m_hwnd) return false;
    if (grab) {
        SetCapture(entry->m_hwnd);
        return GetCapture() == entry->m_hwnd;
    }
    if (GetCapture() == entry->m_hwnd) ReleaseCapture();
    return true;
}

bool XPlatformNativeWindow_requestActivate(XWindow* window)
{
    XWNPendingEntry* entry;
    if (!xpwn_ensureInstance()) return false;
    entry = xpwn_findByXWindow(window);
    if (!entry || !entry->m_hwnd) return false;
    if (!SetForegroundWindow(entry->m_hwnd)) return false;
    SetFocus(entry->m_hwnd);
    return true;
}

bool XPlatformNativeWindow_raise(XWindow* window)
{
    XWNPendingEntry* entry;
    if (!xpwn_ensureInstance()) return false;
    entry = xpwn_findByXWindow(window);
    if (!entry || !entry->m_hwnd) return false;
    /* 对标 QWindowsWindow::raise（qwindowswindow.cpp
     * setWindowZorder→SetWindowPos(HWND_TOP)）：SWP_NOACTIVATE 保持 Z
     * 序与激活解耦（复扫 R-35 口径），NOMOVE/NOSIZE 只动堆叠。 */
    return SetWindowPos(entry->m_hwnd, HWND_TOP, 0, 0, 0, 0,
                        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE) != 0;
}

bool XPlatformNativeWindow_lower(XWindow* window)
{
    XWNPendingEntry* entry;
    if (!xpwn_ensureInstance()) return false;
    entry = xpwn_findByXWindow(window);
    if (!entry || !entry->m_hwnd) return false;
    return SetWindowPos(entry->m_hwnd, HWND_BOTTOM, 0, 0, 0, 0,
                        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE) != 0;
}

/* ==================== 平台原生快捷键（RegisterHotKey） ==================== */

/*
 * [台账 §B12 2026-11-15] Win32 端「全局快捷键」实现。
 *
 * 机制：`RegisterHotKey` 注册的是**系统级**热键——无论前台是谁，组合按下
 * 时系统向注册线程投 `WM_HOTKEY`（wParam = 热键 id）。这正是「应用失焦时
 * 全局快捷键仍触发」的 Win32 实现方式（对标 Qt 平台插件里没有公开路径、
 * 由插件自己调 RegisterHotKey 的做法）。
 *
 * 约束/口径：
 *  - 系统热键 id 在**线程范围**内唯一（0x0000..0xBFFF 由应用自定），
 *    这里按「抓键表槽位 + 1」分配；
 *  - `RegisterHotKey` 失败（组合已被别的进程注册）返回 0 ⇒ 本函数返回
 *    false，由上层降级到进程内匹配（台账 §B12 验收方式 2）；
 *  - 锁存修饰位（NumLock/CapsLock）在 Win32 下**不参与**热键匹配（系统
 *    只在组合的修饰位精确相等时投 WM_HOTKEY 而忽略切换键），故无需像
 *    X11 那样抓四路；
 *  - 派发：WndProc 收 `WM_HOTKEY` ⇒ 翻译回公共键码/修饰位 ⇒ 经
 *    XWindowSystemInterface_handleKeyEvent_ex 投给归属窗口，走与普通按键
 *    完全相同的派发链（快捷键语义只有一份）。
 */

/** @brief 公共 XKeyboardModifiers → Win32 MOD_* 位。 */
static UINT xpwn_win32ModifiersFromHotkey(XKeyboardModifiers modifiers)
{
    UINT mods = 0;
    if (modifiers & XKeyboardModifier_ShiftModifier) mods |= MOD_SHIFT;
    if (modifiers & XKeyboardModifier_ControlModifier) mods |= MOD_CONTROL;
    if (modifiers & XKeyboardModifier_AltModifier) mods |= MOD_ALT;
    if (modifiers & XKeyboardModifier_MetaModifier) mods |= MOD_WIN;
    /* Keypad 位不是可抓键的修饰维度（与 posix 端同口径忽略）。 */
    return mods;
}

/**
 * @brief 公共键码 → Win32 虚拟键码（VK_*）；不可映射返回 0。
 * @details 可打印 ASCII 走 `VkKeyScanW`（布局相关，取低字节）；功能键
 *          `VK_F1 + n`；其余按 Qt qwindowskeymapper 的常用映射表。
 */
static UINT xpwn_hotkeyVkFromPublicKey(int key)
{
    if (key >= (int)XKey_F1 && key <= (int)XKey_F35)
        return (UINT)(VK_F1 + (key - (int)XKey_F1));
    if (key >= 0x20 && key <= 0x7e) {
        /* 字母/数字直接用其 ASCII 值（VK_0..VK_9/VK_A..VK_Z 与 ASCII 同值）。 */
        if ((key >= '0' && key <= '9') || (key >= 'A' && key <= 'Z'))
            return (UINT)key;
        if (key >= 'a' && key <= 'z')
            return (UINT)(key - 'a' + 'A');
        {
            WCHAR ch = (WCHAR)key;
            SHORT vk = VkKeyScanW(ch);
            if (vk != -1)
                return (UINT)(vk & 0xFF);
        }
        return 0;
    }
    switch (key) {
    case XKey_Space:      return VK_SPACE;
    case XKey_Escape:     return VK_ESCAPE;
    case XKey_Tab:        return VK_TAB;
    case XKey_Backspace:  return VK_BACK;
    case XKey_Return:     return VK_RETURN;
    case XKey_Enter:      return VK_RETURN;
    case XKey_Insert:     return VK_INSERT;
    case XKey_Delete:     return VK_DELETE;
    case XKey_Pause:      return VK_PAUSE;
    case XKey_Print:      return VK_SNAPSHOT;
    case XKey_Home:       return VK_HOME;
    case XKey_End:        return VK_END;
    case XKey_Left:       return VK_LEFT;
    case XKey_Up:         return VK_UP;
    case XKey_Right:      return VK_RIGHT;
    case XKey_Down:       return VK_DOWN;
    case XKey_PageUp:     return VK_PRIOR;
    case XKey_PageDown:   return VK_NEXT;
    case XKey_CapsLock:   return VK_CAPITAL;
    case XKey_NumLock:    return VK_NUMLOCK;
    case XKey_ScrollLock: return VK_SCROLL;
    default:              return 0;
    }
}

/** @brief 热键 id 分配游标（1 起，0 保留为「空槽」）。 */
static int g_xpwnHotkeyNextId = 1;

/** @brief RegisterHotKey 的「按住不重复」标志（winuser.h 于 WINVER >=
 *         0x0601 块内定义；本文件基线 _WIN32_WINNT=0x0600 ⇒ SDK 不声明
 *         ⇒ 本地兜底，取 SDK 原值 0x4000，与 WM_DPICHANGED 的本地兜底
 *         口径同源）。Win7 上该标志被 RegisterHotKey 忽略（标志位由
 *         系统按版本判定），行为与 SDK 有定义时一致。 */
#ifndef MOD_NOREPEAT
#define MOD_NOREPEAT 0x4000
#endif

bool XPlatformNativeWindow_grabShortcut(XWindow* window, int key,
                                        XKeyboardModifiers modifiers)
{
    UINT vk;
    UINT mods;
    int slot;
    int id;
    HWND hwnd = NULL;
    XWNPendingEntry* entry;
    if (!xpwn_ensureInstance()) return false;
    if (key == 0) return false;
    slot = xpwn_findHotkeySlot(key, modifiers);
    if (slot >= 0) {
        ++g_xpwnHotkeys[slot].m_refCount;
        g_xpwnHotkeys[slot].m_enabled = true;
        if (window) g_xpwnHotkeys[slot].m_window = window;
        return true;
    }
    vk = xpwn_hotkeyVkFromPublicKey(key);
    if (vk == 0) return false;
    mods = xpwn_win32ModifiersFromHotkey(modifiers);
    /* 归属窗口：优先用传入窗口的 HWND，否则挂到注册表首个窗口（无窗口
     * 时 RegisterHotKey 的 hWnd 可为 NULL —— 消息进线程队列）。 */
    entry = window ? xpwn_findByXWindow(window) : NULL;
    if (entry) hwnd = entry->m_hwnd;
    if (!hwnd) {
        /* 取本进程任一已建窗口（WM_HOTKEY 需要一个接收窗口过程）。 */
        size_t w;
        for (w = 0; w < XPWN_MAX_WINDOWS; ++w) {
            if (g_xpwnEntries[w].m_hwnd) {
                hwnd = g_xpwnEntries[w].m_hwnd;
                break;
            }
        }
    }
    id = g_xpwnHotkeyNextId++;
    if (g_xpwnHotkeyNextId >= XPWN_HOTKEY_MAX * 4) g_xpwnHotkeyNextId = 1;
    if (!RegisterHotKey(hwnd, id, mods | MOD_NOREPEAT, vk))
        return false; /* 组合已被占用：交给上层降级。 */
    /* 找空槽：表满则撤销注册（不静默丢弃句柄）。 */
    {
        int free = -1;
        int i;
        for (i = 0; i < XPWN_HOTKEY_MAX; ++i) {
            if (g_xpwnHotkeys[i].m_id == 0) { free = i; break; }
        }
        if (free < 0) {
            UnregisterHotKey(hwnd, id);
            return false;
        }
        g_xpwnHotkeys[free].m_id = id;
        g_xpwnHotkeys[free].m_key = key;
        g_xpwnHotkeys[free].m_modifiers = modifiers;
        g_xpwnHotkeys[free].m_window = window;
        g_xpwnHotkeys[free].m_refCount = 1;
        g_xpwnHotkeys[free].m_enabled = true;
    }
    return true;
}

bool XPlatformNativeWindow_releaseShortcut(XWindow* window, int key,
                                           XKeyboardModifiers modifiers)
{
    int slot;
    (void)window;
    if (!xpwn_ensureInstance()) return false;
    slot = xpwn_findHotkeySlot(key, modifiers);
    if (slot < 0) return true; /* 幂等：本未注册。 */
    if (g_xpwnHotkeys[slot].m_refCount > 1) {
        --g_xpwnHotkeys[slot].m_refCount;
        return true;
    }
    {
        int id = g_xpwnHotkeys[slot].m_id;
        HWND hwnd = NULL;
        XWindow* ownerWindow = g_xpwnHotkeys[slot].m_window;
        if (ownerWindow) {
            XWNPendingEntry* slotEntry = xpwn_findByXWindow(ownerWindow);
            if (slotEntry) hwnd = slotEntry->m_hwnd;
        }
        UnregisterHotKey(hwnd, id);
    }
    XMemset(&g_xpwnHotkeys[slot], 0, sizeof(g_xpwnHotkeys[slot]));
    return true;
}

bool XPlatformNativeWindow_setShortcutEnabled(int key,
                                              XKeyboardModifiers modifiers,
                                              bool enabled)
{
    int slot;
    if (!xpwn_ensureInstance()) return false;
    slot = xpwn_findHotkeySlot(key, modifiers);
    if (slot < 0) return false;
    g_xpwnHotkeys[slot].m_enabled = enabled;
    return true;
}

bool XPlatformNativeWindow_startSystemResize(XWindow* window, uint32_t edges)
{
    XWNPendingEntry* entry;
    WPARAM scSize;
    if (!xpwn_ensureInstance()) return false;
    if (!window) return false;
    entry = xpwn_findByXWindow(window);
    if (!entry || !entry->m_hwnd) return false;
    /* 对标 QWindowsWindow::startSystemResize（qwindowswindow.cpp）：
     * 等效于用户从标题栏/边框发起改尺寸——向窗口过程发
     * WM_SYSCOMMAND + SC_SIZE，wParam 低 4 位指定抓取的边/角。
     * SC_SIZE 的边码（WinUser.h）：SC_SIZE=0xF000，加 1..8 表示
     * 左/右/上/左上/右上/下/左下/右下。 */
    if (edges == ((uint32_t)XWindowEdge_Left | (uint32_t)XWindowEdge_Top))
        scSize = SC_SIZE + 5;
    else if (edges == ((uint32_t)XWindowEdge_Right | (uint32_t)XWindowEdge_Top))
        scSize = SC_SIZE + 6;
    else if (edges == ((uint32_t)XWindowEdge_Left | (uint32_t)XWindowEdge_Bottom))
        scSize = SC_SIZE + 7;
    else if (edges == ((uint32_t)XWindowEdge_Right | (uint32_t)XWindowEdge_Bottom))
        scSize = SC_SIZE + 8;
    else if (edges == (uint32_t)XWindowEdge_Left)
        scSize = SC_SIZE + 1;
    else if (edges == (uint32_t)XWindowEdge_Right)
        scSize = SC_SIZE + 2;
    else if (edges == (uint32_t)XWindowEdge_Top)
        scSize = SC_SIZE + 3;
    else if (edges == (uint32_t)XWindowEdge_Bottom)
        scSize = SC_SIZE + 4;
    else
        return false; /* 非法组合（对边/无边）：与 Qt 的 qWarning 同义。 */
    PostMessageW(entry->m_hwnd, WM_SYSCOMMAND, scSize, 0);
    return true;
}

XPixmap* XPlatformNativeWindow_grabWindow(XWindowId window,
                                          int x, int y, int w, int h)
{
    HWND hwnd = NULL;
    HDC sourceDc;
    HDC memoryDc;
    HBITMAP bitmap;
    HGDIOBJ oldBitmap;
    BITMAPINFO info;
    uint8_t* pixels;
    XImage image;
    XPixmap captured;
    XPixmap* result;
    RECT client;
    RECT nativeRect;
    float dpr;
    int originX;
    int originY;
    int targetWidth;
    int targetHeight;
    int width;
    int height;
    int row;
    int col;
    if (!xpwn_ensureInstance()) return NULL;
    originX = 0;
    originY = 0;
    if (window != 0) {
        hwnd = (HWND)(void*)(uintptr_t)window;
        if (!IsWindow(hwnd)) return NULL;
        if (!GetClientRect(hwnd, &client)) return NULL;
        dpr = xpwn_dprForHwnd(hwnd);
        targetWidth = client.right - client.left;
        targetHeight = client.bottom - client.top;
    } else {
        /* GetSystemMetrics 口径审计（R8）：PMv2 下 SM_CXSCREEN 为系统 DPI
           折算口径而非物理像素——全屏抓取按主屏原生矩形取物理口径，
           注册表不可用（极端环境）回落 GetSystemMetrics 直通。 */
        dpr = xpwn_primaryScreenDpr();
        if (xpwn_primaryScreenNativeRect(&nativeRect)) {
            targetWidth = nativeRect.right - nativeRect.left;
            targetHeight = nativeRect.bottom - nativeRect.top;
            originX = nativeRect.left;
            originY = nativeRect.top;
        } else {
            targetWidth = GetSystemMetrics(SM_CXSCREEN);
            targetHeight = GetSystemMetrics(SM_CYSCREEN);
        }
    }
    /* x/y/w/h 为框架逻辑口径（对标 QScreen::grabWindow）：×dpr 取物理区
       （dpr==1 直通，算术与既往逐位一致）。 */
    x = xpwn_dprMul(x, dpr);
    y = xpwn_dprMul(y, dpr);
    width = w < 0 ? targetWidth - x : xpwn_dprMul(w, dpr);
    height = h < 0 ? targetHeight - y : xpwn_dprMul(h, dpr);
    if (x < 0) { width += x; x = 0; }
    if (y < 0) { height += y; y = 0; }
    if (x >= targetWidth || y >= targetHeight || width <= 0 || height <= 0)
        return NULL;
    if (x + width > targetWidth) width = targetWidth - x;
    if (y + height > targetHeight) height = targetHeight - y;
    if (width <= 0 || height <= 0) return NULL;
    sourceDc = GetDC(hwnd);
    if (!sourceDc) return NULL;
    memoryDc = CreateCompatibleDC(sourceDc);
    bitmap = memoryDc ? CreateCompatibleBitmap(sourceDc, width, height) : NULL;
    if (!memoryDc || !bitmap) {
        if (bitmap) DeleteObject(bitmap);
        if (memoryDc) DeleteDC(memoryDc);
        ReleaseDC(hwnd, sourceDc);
        return NULL;
    }
    oldBitmap = SelectObject(memoryDc, bitmap);
    /* 窗口抓取源坐标相对客户区原点；全屏抓取经 GetDC(NULL) 的屏幕 DC，
       源坐标补主屏原生原点偏移（虚拟桌面多屏场景）。 */
    if (!BitBlt(memoryDc, 0, 0, width, height, sourceDc, originX + x,
                originY + y, SRCCOPY | CAPTUREBLT)) {
        SelectObject(memoryDc, oldBitmap);
        DeleteObject(bitmap);
        DeleteDC(memoryDc);
        ReleaseDC(hwnd, sourceDc);
        return NULL;
    }
    XMemset(&info, 0, sizeof(info));
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    pixels = (uint8_t*)XMalloc_Hybrid((size_t)width * (size_t)height * 4u);
    if (!pixels || GetDIBits(memoryDc, bitmap, 0, (UINT)height, pixels,
                             &info, DIB_RGB_COLORS) != (UINT)height) {
        if (pixels) XFree_Hybrid(pixels);
        SelectObject(memoryDc, oldBitmap);
        DeleteObject(bitmap);
        DeleteDC(memoryDc);
        ReleaseDC(hwnd, sourceDc);
        return NULL;
    }
    XImage_init_ex(&image, width, height, XImageFormat_ARGB32_Premultiplied);
    if (XImage_isNull(&image)) {
        XClassDeinit(&image);
        XFree_Hybrid(pixels);
        SelectObject(memoryDc, oldBitmap);
        DeleteObject(bitmap);
        DeleteDC(memoryDc);
        ReleaseDC(hwnd, sourceDc);
        return NULL;
    }
    for (row = 0; row < height; ++row) {
        for (col = 0; col < width; ++col) {
            const uint8_t* pixel = pixels + ((size_t)row * (size_t)width +
                                            (size_t)col) * 4u;
            XImage_setPixel(&image, col, row,
                            0xff000000u | ((uint32_t)pixel[2] << 16) |
                            ((uint32_t)pixel[1] << 8) | pixel[0]);
        }
    }
    XFree_Hybrid(pixels);
    SelectObject(memoryDc, oldBitmap);
    DeleteObject(bitmap);
    DeleteDC(memoryDc);
    ReleaseDC(hwnd, sourceDc);
    /* 先在栈上构造像素图，再移动到堆对象；XPixmap_init_image() 的公开
     * 初始化约定允许未初始化栈对象，不能直接覆盖 create() 返回值，
     * 否则会清掉 delete_base 所需的堆标志。 */
    XPixmap_init_image(&captured, &image, 0);
    result = XPixmap_create();
    if (!result) {
        XClassDeinit(&captured);
        XClassDeinit(&image);
        return NULL;
    }
    XClassMove(result, &captured);
    XClassDeinit(&captured);
    XClassDeinit(&image);
    return result;
}

/* ==================== 原生句柄与反查（平台后端提供） ==================== */

XWindowId XPlatformNativeWindow_winId(const XWindow* window)
{
    XWNPendingEntry* entry;
    if (!window) return 0;
    entry = xpwn_findByXWindow(window);
    if (!entry || !entry->m_hwnd) return 0;
    return (uintptr_t)(void*)entry->m_hwnd;
}

XWindow* XPlatformNativeWindow_windowForWinId(XWindowId id)
{
    XWNPendingEntry* entry;
    HWND hwnd = (HWND)(void*)(uintptr_t)id;
    if (!hwnd) return NULL;
    entry = xpwn_findByNativeWindow(hwnd);
    return entry ? entry->m_window : NULL;
}

/* ==================== 上屏（平台后端提供） ==================== */

/** @brief 把 XImage 的一块矩形按行重排为等宽 packed DIB 并提交。
 *  @details dstX/dstY 为窗口客户区【逻辑】坐标；scale=dpr（窗口已指派时
 *           单源 XWindow_devicePixelRatio）——dpr==1.0f 参数与既往逐位
 *           一致（SetDIBitsToDevice 1:1）；dpr>1 时目标原点/尺寸 ×scale
 *           放大（present 唯一放大点）——SetDIBitsToDevice 仅做同尺寸
 *           块拷贝，放大必须走 StretchDIBits（COLORONCOLOR）。 */
static bool xpwn_presentRect(XWNPendingEntry* entry, const XImage* image,
                             const XRect* srect, int dstX, int dstY,
                             float scale)
{
    const uint8_t* sbuf;
    int srcBpl;
    int w, h, row;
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
    HDC hdc;
    uint8_t* buf;
    if (!entry || !entry->m_hwnd || !image || !srect) return false;
    w = srect->width;
    h = srect->height;
    if (w <= 0 || h <= 0) return false;
    sbuf = XImage_constBits(image);
    srcBpl = XImage_bytesPerLine(image);
    if (!sbuf || srcBpl <= 0) return false;
    buf = (uint8_t*)XMalloc_Hybrid(XPWN_DIB_ROW_STRIDE(w) * (size_t)h);
    if (!buf) return false;
    /* 按行拷贝：目标行距按 DIB DWORD 对齐（packed 32bpp 时即 w*4），
       源行宽可任意（含对齐垫）；像素编码与 DIB 一致，仅重排行距。 */
    for (row = 0; row < h; ++row) {
        XMemcpy(buf + (size_t)row * XPWN_DIB_ROW_STRIDE(w),
               sbuf + (size_t)(srect->y + row) * (size_t)srcBpl +
                      (size_t)srect->x * XPWN_PIXEL_BYTES,
               (size_t)w * XPWN_PIXEL_BYTES);
    }
    XMemset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    /* 负高度 = 自顶向下 DIB：与 XImage 每行自顶向下的内存布局一致。 */
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
#if XGUI_BACKINGSTORE_IMAGE_FORMAT_RGB16
    /* 像素已是 565 布局，GDI 端以 BI_BITFIELDS 声明 565 掩码直传。 */
    bmi.bmiHeader.biBitCount = 16;
    bmi.bmiHeader.biCompression = BI_BITFIELDS;
    bmi.bmiMasks[0] = 0xF800u; /* R：高 5 位。 */
    bmi.bmiMasks[1] = 0x07E0u; /* G：中 6 位。 */
    bmi.bmiMasks[2] = 0x001Fu; /* B：低 5 位。 */
    bmi.bmiHeader.biSizeImage = (DWORD)XPWN_DIB_ROW_STRIDE(w) * (DWORD)h;
#else
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
#endif
    hdc = GetDC(entry->m_hwnd);
    if (!hdc) {
        XFree_Hybrid(buf);
        return false;
    }
    if (scale == 1.0f)
        SetDIBitsToDevice(hdc, xpwn_dprMul(dstX, scale), xpwn_dprMul(dstY, scale),
                          (DWORD)xpwn_dprMul(w, scale),
                          (DWORD)xpwn_dprMul(h, scale),
                          0, 0, 0, (UINT)h, buf, (BITMAPINFO*)&bmi,
                          DIB_RGB_COLORS);
    else
    {
        SetStretchBltMode(hdc, COLORONCOLOR);
        StretchDIBits(hdc, xpwn_dprMul(dstX, scale), xpwn_dprMul(dstY, scale),
                      xpwn_dprMul(w, scale), xpwn_dprMul(h, scale),
                      0, 0, w, h, buf, (BITMAPINFO*)&bmi,
                      DIB_RGB_COLORS, SRCCOPY);
    }
    ReleaseDC(entry->m_hwnd, hdc);
    XFree_Hybrid(buf);
    return true;
}

/** @brief 旋转上屏：把逻辑缓冲的源脏区按角转置写进设备轴 DIB 后提交
 *  （2026-10-21 win32 旋转接入，对标 posix xpwn_copyRectRotated +
 *  四步裁剪；仅 32bpp 布局调用，RGB16 能力闸已降级 0°）。
 *  @param srect 源（逻辑缓冲）脏区，含 offset 前偏移。
 *  @param drect 设备（旋转后 footprint）目的矩形。 */
static bool xpwn_presentRectRotated(XWNPendingEntry* entry,
                                    const XImage* image,
                                    const XRect* srect, const XRect* drect,
                                    int rot, int logW, int logH)
{
    const uint8_t* sbuf;
    int srcBpl;
    uint8_t* buf;
    BITMAPINFO bmi;
    HDC hdc;
    int w, h, row, col;
    if (!entry || !entry->m_hwnd || !image || !srect || !drect) return false;
    w = drect->width;
    h = drect->height;
    if (w <= 0 || h <= 0) return false;
    sbuf = XImage_constBits(image);
    srcBpl = XImage_bytesPerLine(image);
    if (!sbuf || srcBpl <= 0) return false;
    buf = (uint8_t*)XMalloc_Hybrid(XPWN_DIB_ROW_STRIDE(w) * (size_t)h);
    if (!buf) return false;
    /* 逐设备像素 R⁻¹ 反查逻辑源（与 posix 90/270 转置同式；源越界
       （攒批子图不满整窗）跳过留黑，posix 同语义）。 */
    for (row = 0; row < h; ++row) {
        uint8_t* drow = buf + (size_t)row * XPWN_DIB_ROW_STRIDE(w);
        int dy = drect->y + row;
        for (col = 0; col < w; ++col) {
            int dx = drect->x + col;
            int lx = 0, ly = 0;
            XWindow_rotationUnmapPoint(rot, logW, logH, dx, dy, &lx, &ly);
            if (lx < srect->x || lx >= srect->x + srect->width ||
                ly < srect->y || ly >= srect->y + srect->height)
                continue;
            XMemcpy(drow + (size_t)col * XPWN_PIXEL_BYTES,
                    sbuf + (size_t)ly * (size_t)srcBpl +
                           (size_t)lx * XPWN_PIXEL_BYTES,
                    XPWN_PIXEL_BYTES);
        }
    }
    XMemset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h; /* top-down：设备像素下标 y 向下。 */
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    hdc = GetDC(entry->m_hwnd);
    if (!hdc) {
        XFree_Hybrid(buf);
        return false;
    }
    SetDIBitsToDevice(hdc, drect->x, drect->y, (DWORD)w, (DWORD)h,
                      0, 0, 0, (UINT)h, buf, (BITMAPINFO*)&bmi,
                      DIB_RGB_COLORS);
    ReleaseDC(entry->m_hwnd, hdc);
    XFree_Hybrid(buf);
    return true;
}

/* 内容旋转能力（2026-10-21 win32 旋转接入，对标 posix 直拷口径）：
   ARGB32(32bpp) DIB 上屏路径提供 180° 快路径 + 90/270° 逐像素转置；
   RGB16(565) 构建无旋转实现，与 posix RGB16 同口径恒不支持。
   dpr>1 降级（本层自持，2026-10-24 从框架层下沉）：present 走
   SetDIBitsToDevice 直拷、不带缩放，物理放大与逐像素转置叠加会算错
   （present 侧另有防御性归零 rot=0）；dpr 单源=XWindow_devicePixelRatio
   （窗口未就位时恒 1.0f，即不降级）。 */
bool XPlatformNativeWindow_rotationSupported(const XWindow* window)
{
#if XGUI_BACKINGSTORE_IMAGE_FORMAT_RGB16
    (void)window;
    return false;
#else
    if (XWindow_devicePixelRatio(window) > 1.0f) return false;
    return true;
#endif
}


bool XPlatformNativeWindow_present(XWindow* window, const XImage* image,
                                   const XRegion* region,
                                   const XPoint* offset)
{

    XWNPendingEntry* entry;
    XPoint zero;
    const XPoint* off;
    XRect full;
    const XRect* rects;
    int rectCount;
    int imgW, imgH;
    int i;
    bool any = false;
    float scale;
    int rot;
    int logW, logH, devW, devH;
    if (!window || !image) return false;
    if (!xpwn_ensureInstance()) {
        return false;
    }
    entry = xpwn_findByXWindow(window);
    if (!entry || !entry->m_hwnd) {
        return false;
    }
    imgW = XImage_width(image);
    imgH = XImage_height(image);
    if (imgW <= 0 || imgH <= 0) {
        return false;
    }
    /* R1：present 放大 scale 平台内部读取（共享契约签名零改动）；dpr
       单源=XWindow_devicePixelRatio。DPR 渲染层启用且 dpr>1 时后备图
       已是物理像素（XBackingStore resize 逻辑×dpr，Qt qbackingstore.cpp
       同款），present 必须 1:1——与 XPlatformBackingStoreDriver_present
       的 1:1 闸同一单源判定（XGuiApplication_highDpiRenderingEnabled），
       本函数的调用方（Driver_presentTile 攒批腿/旋转回落路径）收到
       物理 image 时不再二次放大。 */
    scale = XWindow_devicePixelRatio(window);
#if XGUIAPPLICATION_ON
    /* [B-3 收口 2026-11-14] 1:1 闸与公共层 xbs_backingStoreDpr 同式消费
       取整策略（XGuiApplication_roundScaleFactor 全库单源）：策略把 >1
       因子收整到 1（Floor/RoundPreferFloor × 分数 dpr）时公共层缓冲是
       逻辑尺寸，本闸保持 scale=原始值走放大分支，不再按原始 dpr 误判
       物理归 1（画面只占客户区左上角的域劈叉根修）；缺省（Unset→透传）
       逐位零变化。
       等价性：闸值=「enabled 且 有限 且 policyApplied(raw)>1」≡ 公共层
       链（XBackingStore.c xbs_backingStoreDpr）对**全部输入**同判：
       非有限（NaN/±Inf）经 isfinite 前置与公共层短路同判 false——Inf
       不前置会被 roundScaleFactor 透传放成 >1 判物理而公共层判逻辑
       （2026-11-14 复核修订）；有限且 raw≤1 时策略钳下限后 ≤1.0 不 >1，
       与公共层 raw≤1 短路同 false。 */
    if (XGuiApplication_highDpiRenderingEnabled() &&
        isfinite((double)scale) &&
        XGuiApplication_roundScaleFactor(scale) > 1.0f)
        scale = 1.0f;
#else /* !XGUIAPPLICATION_ON */
    /* 应用层开关面被裁剪（XGuiApplication.h 声明整体位于
       #if XGUIAPPLICATION_ON 内，无 =0 stub——裸调用在裁剪构建下即
       隐式声明+链接失败）：与公共层/win32 backingstore（本文件同族
       Driver 侧 :487-495 已有守卫）同口径按缺省启用处理（开关面缺失
       不等于回退旧链），dpr>1 时缓冲已物理，present 同样 1:1
       （2026-11-12 远端 a4d9af05 合规扫描条目 22）。 */
    if (scale > 1.0f)
        scale = 1.0f;
#endif /* XGUIAPPLICATION_ON */
    /* 内容旋转（2026-10-21 win32 旋转接入，对标 posix）：有效角每帧
       现查；逻辑宽高恒取后备缓冲 imgW/imgH（缓冲恒逻辑尺寸，换角+
       改几何过渡期不依赖几何回环时序）。dpr>1 与旋转互斥（能力闸
       上游已拒），防御归零保持单变量路径。 */
    rot = XWindow_contentRotationDegrees(window);
    if (rot != 0 && scale != 1.0f) rot = 0;
    logW = imgW;
    logH = imgH;
    XWindow_rotationDeviceSize(rot, logW, logH, &devW, &devH);
    /* present 基准落账（2026-10-24 旋转点击根修）：输入 R⁻¹ 与 present
       严格同源——0↔90/270 换向原生 footprint 不变、WM_SIZE 不来，
       m_client 停在旧角口径；上屏帧的逻辑宽高+角才是「所见」的唯一
       真值。每帧落账（三整型写，无分支开销 concerns）。 */
    entry->m_presentRot = rot;
    entry->m_presentLogW = logW;
    entry->m_presentLogH = logH;

    /* 裁剪脏区：region 为 NULL/空按整幅；offset 为缓冲相对窗口偏移。 */
    if (!offset) {
        XPoint_init(&zero, 0, 0);
        off = &zero;
    } else {
        off = offset;
    }
    if (region && region->rects && region->count > 0) {
        rects = region->rects;
        rectCount = region->count;
    } else {
        full.x = 0; full.y = 0;
        full.width = imgW; full.height = imgH;
        rects = &full;
        rectCount = 1;
    }
    for (i = 0; i < rectCount; ++i) {
        XRect srect;
        XRect drect;
        if (rot != 0) {
            /* 四步裁剪 + 转置上屏（对标 posix 同名段）：①逻辑整窗裁剪
               ②源覆盖求交 ③正变换映射设备 ④设备 footprint 裁剪。 */
            XRect wrect;
            XRect devRect;
            XRect cut;
            wrect.x = rects[i].x;
            wrect.y = rects[i].y;
            wrect.width = rects[i].width;
            wrect.height = rects[i].height;
            cut = wrect;
            if (!xpwn_clipRectToImage(&cut, logW, logH, &cut)) continue;
            cut.x += off->x;
            cut.y += off->y;
            if (!xpwn_clipRectToImage(&cut, imgW, imgH, &cut)) continue;
            cut.x -= off->x;
            cut.y -= off->y;
            wrect = cut;
            srect.x = wrect.x - off->x;
            srect.y = wrect.y - off->y;
            srect.width = wrect.width;
            srect.height = wrect.height;
            XWindow_rotationMapRect(rot, logW, logH, &wrect.x, &wrect.y,
                                    &wrect.width, &wrect.height,
                                    &devRect.x, &devRect.y,
                                    &devRect.width, &devRect.height);
            if (!xpwn_clipRectToImage(&devRect, devW, devH, &devRect))
                continue;
            if (xpwn_presentRectRotated(entry, image, &srect, &devRect,
                                        rot, logW, logH))
                any = true;
            continue;
        }
        srect.x = rects[i].x - off->x;
        srect.y = rects[i].y - off->y;
        srect.width = rects[i].width;
        srect.height = rects[i].height;
        if (!xpwn_clipRectToImage(&srect, imgW, imgH, &srect)) continue;
        drect.x = srect.x + off->x;
        drect.y = srect.y + off->y;
        if (xpwn_presentRect(entry, image, &srect, drect.x, drect.y,
                             scale))
            any = true;
    }
    return any;
}

/* ==================== 原生连接（平台后端提供） ==================== */

void* XPlatformNativeWindow_nativeConnection(
        XPlatformNativeWindowConnectionType* outType)
{
    if (outType) *outType = XPlatformNativeWindowConnection_None;
    if (!xpwn_ensureInstance()) return NULL;
    if (outType) *outType = XPlatformNativeWindowConnection_Win32;
    return (void*)g_xpwnInstance;
}

#endif /* defined(_WIN32) */
#endif /* XPLATFORMNATIVEWINDOW_ON && XPLATFORMNATIVEWINDOW_WIN32_ON */
