/******************************************************************************
 * @file       XPlatformNativeWindow.h
 * @brief      XPlatformNativeWindow 平台原生窗口后端契约（对标 Qt 6.8
 *             QPlatformWindow / QGuiApplication 平台窗口插件链）。
 * @details    XPlatformNativeWindow 是 XWindow 公共类与 Drive 平台原生
 *             窗口后端之间的平台边界，采用「XWindow* 驱动 + 纯函数」形式：
 *             - XWindow 首次显示（XWindow_createHandle）时调用
 *               XPlatformNativeWindow_create 创建并登记真实系统窗口；
 *               XWindow_destroy 对应 XPlatformNativeWindow_destroy；
 *             - 映射/隐藏、几何、标题通过 setVisible / setGeometry /
 *               setTitle 逐项同步；setGeometry 内部按原生窗口当前几何
 *               去重，避免 X11 ConfigureNotify 回环触发无限重入；
 *             - winId() 返回真实系统窗口 id（X11 Window / Win32 HWND），
 *               XWindow_winId 在原生模式下优先透传该值；windowForWinId
 *               提供反查，供 XWindow_fromWinId 与焦点/顶层命中查询；
 *             - 事件侧提供两级泵：processPendingEvents 非阻塞处理当前
 *               全部待决原生事件，waitForEvents(msec) 先阻塞等待再处理
 *               一批；事件翻译为 XEvent 派生事件后统一经
 *               XWindowSystemInterface.handle* 注入（X11 Expose /
 *               ConfigureNotify / FocusIn / FocusOut / WM_DELETE，
 *               Win32 WM_PAINT / WM_SIZE / WM_SETFOCUS / WM_KILLFOCUS /
 *               WM_CLOSE / WM_SHOWWINDOW）；
 *             - 上屏侧 present() 把软件后备缓冲（ARGB32 预乘 Alpha）的
 *               脏区提交到真实窗口：Linux 使用 XPutImage（优先 32 位
 *               视觉直拷，必要时 24 位重排），Windows 使用 GDI BitBlt；
 *               XPlatformBackingStore 的平台后端在 native WinId 存在时
 *               自动调用本契约完成提交，调用方无需感知平台差异；
 *             - nativeConnection() 返回平台连接句柄（X11 Display* /
 *               Win32 HINSTANCE），供 XPlatformNativeInterface 的资源
 *               查询使用。
 *             公共契约头不包含任何平台 API 头；平台实现全部位于
 *             Drive/Posix/Graphics 与 Drive/windows/Graphics，另提供
 *             Drive/Unsupported/Graphics/XPlatformNativeWindow_unsupported.c 作为其余平台的
 *             空实现兜底，保证嵌入式零平台依赖可裁剪、可链接。
 * @note       模块总开关 XPLATFORMNATIVEWINDOW_ON 定义于 XGuiConfig.h；
 *             置 0 时本契约整体裁剪，XWindow 回退自增虚拟 WId 行为。
 * @author     XinYueC 团队
 ******************************************************************************/
#ifndef XPLATFORMNATIVEWINDOW_H
#define XPLATFORMNATIVEWINDOW_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include "XGuiConfig.h"
#include "XTypes.h"
#include "XGeometry.h"
#include "XEvent.h"
#if XPLATFORMNATIVEWINDOW_ON

/** @brief 平台原生窗口连接类型（供 nativeConnection 区分平台）。 */
typedef enum XPlatformNativeWindowConnectionType
{
    XPlatformNativeWindowConnection_None = 0, /**< 未连接任何窗口系统。 */
    XPlatformNativeWindowConnection_X11,      /**< Linux X11（Display* 句柄）。 */
    XPlatformNativeWindowConnection_Win32     /**< Windows Win32（HINSTANCE 句柄）。 */
} XPlatformNativeWindowConnectionType;

/* XWindowId（WId）类型已归一定义于 XTypes.h（本头文件已包含）；
 * 【2026-10-31】原"本契约头不能包含 XWindow.h 故独立守卫定义"的块随
 * 重复宏合并收口，见 XTypes.h 的 XWindowId 归一注。 */

/** @brief XWindow 前向声明（公共层只持有借用指针，不引用其内部）。 */
typedef struct XWindow XWindow;
typedef struct XPixmap XPixmap;
typedef struct XIcon XIcon;
/** @brief XString 前向声明（标题 UTF-8 字符串）。 */
typedef struct XString XString;
/** @brief XImage 前向声明（present 提交的软件帧缓冲）。 */
typedef struct XImage XImage;

/* ==================== 可用性与生命周期（平台后端提供） ==================== */

/**
 * @brief      查询当前进程是否已连接可用窗口系统。
 * @details    X11 后端在 XOpenDisplay 成功后返回 true（每进程单连接），
 *             Win32 后端只要有 GUI 消息队列即返回 true；嵌入式/无显示
 *             环境返回 false（XWindow 保持纯软件虚拟 WId 行为）。
 * @return     true 已连接；false 未连接。
 */
bool XPlatformNativeWindow_isAvailable(void);

/**
 * @brief      为窗口创建并登记真实原生窗口（首次显示前由 XWindow 调用）。
 * @details    创建原生窗口资源（X11: XCreateWindow；Win32:
 *             CreateWindowExW）并登记到进程平台注册表，但**不映射**；
 *             映射由 setVisible(true) 完成。重复创建（已登记）幂等返回
 *             true；显示连接不可用或创建失败返回 false，XWindow 保持
 *             嵌入式回退。创建成功后 XWindow_winId() 将返回真实 WId。
 * @param      window 目标窗口借用指针；可为 NULL。
 * @return     true 创建成功或已存在；false 失败或入参非法。
 */
bool XPlatformNativeWindow_create(XWindow* window);

/**
 * @brief 将现有外部原生窗口挂接到 XWindow，不取得其销毁所有权。
 * @details Linux 接受 X11 Window，Windows 接受 HWND；外部句柄由调用方负责
 *          创建和销毁，本层只登记、转发事件并在解除挂接时恢复宿主状态。
 */
bool XPlatformNativeWindow_attachForeign(XWindow* window, XWindowId nativeId);

/**
 * @brief      销毁窗口对应的真实原生窗口并注销登记。
 * @details    与 XWindow_destroy 成对：普通窗口销毁原生资源，ForeignWindow
 *             只解除登记并保留宿主资源；之后 winId() 归零并按公共状态回退。
 *             未创建或已销毁时安全 no-op。
 * @param      window 目标窗口借用指针；可为 NULL。
 */
void XPlatformNativeWindow_destroy(XWindow* window);

/* ==================== 窗口属性同步（平台后端提供） ==================== */

/**
 * @brief      映射/取消映射真实原生窗口。
 * @details    X11 用 XMapWindow / XUnmapWindow（映射后 X 服务器经事件泵
 *             回送 Expose/MapNotify）；Win32 用 ShowWindow(SW_SHOW/SW_HIDE)
 *             并配合 WM_SHOWWINDOW 注入。未创建窗口时安全 no-op。
 * @param      window  目标窗口借用指针；可为 NULL。
 * @param      visible true 映射显示、false 取消映射隐藏。
 * @return     true 已请求平台显示/隐藏；false 入参非法或平台不可用。
 */
bool XPlatformNativeWindow_setVisible(XWindow* window, bool visible);

/**
 * @brief      同步窗口几何到真实原生窗口。
 * @details    X11 用 XClassMoveResizeWindow；Win32 用 SetWindowPos。实现内部
 *             按原生窗口当前几何去重（相同则跳过），从源头上避免
 *             ConfigureNotify/WM_SIZE 回注造成的递归震荡。
 * @param      window   目标窗口借用指针；可为 NULL。
 * @param      geometry 新几何（设备无关像素）；可为 NULL 时忽略。
 * @return     true 已同步；false 入参非法或平台不可用。
 */
bool XPlatformNativeWindow_setGeometry(XWindow* window, const XRect* geometry);

/**
 * @brief      挂起/恢复窗口几何的立即落窗（拖拽改尺寸手势专用）。
 * @details    桌面 X11 每步改尺寸若立即 XClassMoveResizeWindow，服务器当场按
 *             background_pixel（ForgetGravity 口径为整窗）把扩区填黑，
 *             盖掉黑底的整窗重绘要等下一轮事件循环的 PAINT→present——
 *             「服务器先黑、客户端后补」构成单帧黑闪。挂起后 setGeometry
 *             只记账不落窗，几何改由 present 在提交内容的同一 X 请求批内
 *             先落地（ConfigureWindow + PutImage + 一次冲刷），黑底中间态
 *             不再有机会上屏。仅装饰层拖拽改尺寸手势期间挂起，松手恢复；
 *             非手势期的 setGeometry 语义不变。
 * @param      window 目标窗口借用指针；可为 NULL。
 * @param      deferred true 挂起立即落窗、false 恢复立即落窗。
 * @return     true 已切换；false 入参非法或平台不可用。
 */
bool XPlatformNativeWindow_deferGeometry(XWindow* window, bool deferred);

/**
 * @brief      同步窗口状态（最大化/最小化/全屏）到真实原生窗口。
 * @details    对标 QPlatformWindow::setWindowState：Qt 在
 *             QWindow::setWindowStates 里把状态转成 QWindowStateChangeEvent
 *             并调用平台窗口的 setWindowState，由平台后端决定用
 *             ShowWindow(SW_MAXIMIZE/SW_MINIMIZE) 还是
 *             SetWindowPos/窗口管理器协议实现。本框架此前只改内部状态位，
 *             原生窗口尺寸不随之变化，导致「最大化后仍是原尺寸」。
 *             Win32 用 ShowWindow；X11 走 WM 状态消息（EWMH）；
 *             未创建窗口时安全 no-op。
 * @param      window 目标窗口借用指针；可为 NULL。
 * @param      state  生效状态位（XWindowState_* 的数值，可组合）；
 *             0 表示恢复普通窗口态（ShowWindow(SW_RESTORE)）。平台层
 *             不依赖 XWindow.h，故按位掩码传递，取值与
 *             XWindowState_Minimized/FullScreen/Maximized 一致。
 * @return     true 已同步；false 入参非法或平台不可用。
 */
bool XPlatformNativeWindow_setWindowState(XWindow* window,
                                          uint32_t state);

/**
 * @brief      同步窗口标志（window flags/hints）到真实原生窗口。
 * @details    对标 QPlatformWindow::setWindowFlags：Qt 在
 *             QWindow::setFlags 里改写内部标志后，若句柄已存在则调用
 *             平台窗口的 setWindowFlags 由后端落地（QXcbWindow 更新
 *             _NET_WM_STATE/_MOTIF_WM_HINTS/_NET_WM_HINTS，QWindowsWindow
 *             重设 WS_STYLE）。本契约按位掩码传值，取值与
 *             Src/XGui/Window/XWindow.h 的 XWindowType_* 完全一致
 *             （平台层不依赖 XWindow.h，与 setWindowState 同款约定）。
 *             X11 后端落地 EWMH 子集：
 *             - WindowStaysOnTopHint    -> _NET_WM_STATE_ABOVE；
 *             - WindowStaysOnBottomHint -> _NET_WM_STATE_BELOW；
 *             - BypassWindowManagerHint -> _NET_WM_STATE_SKIP_TASKBAR +
 *                 _NET_WM_STATE_SKIP_PAGER（近似：Qt xcb 实际通过
 *                 re-create 窗口改 override_redirect 绕过 WM，本实现
 *                 用 EWMH「不进任务栏/分页器」近似，差异见后端实现注释）；
 *             - WindowDoesNotAcceptFocus -> _NET_WM_HINTS 的 input=False。
 *             其余标志位（装饰按钮提示等）暂无平台效果；能力不足的
 *             后端默认 no-op。未创建原生窗口时安全 no-op；该调用不
 *             改变创建期 override_redirect 逻辑。
 * @param      window 目标窗口借用指针；可为 NULL。
 * @param      flags  生效标志位（XWindowType_* 数值，可组合）。
 * @return     true 已请求平台同步；false 入参非法或平台不可用。
 */
bool XPlatformNativeWindow_setWindowFlags(XWindow* window, uint32_t flags);

/**
 * @brief      同步窗口标题到真实原生窗口。
 * @details    X11 用 XStoreName（UTF-8）；Win32 将 UTF-8 转 UTF-16 后
 *             SetWindowTextW。未创建窗口时安全 no-op。
 * @param      window 目标窗口借用指针；可为 NULL。
 * @param      title  新标题（UTF-8）；可为 NULL 视为空标题。
 * @return     true 已同步；false 入参非法或平台不可用。
 */
bool XPlatformNativeWindow_setTitle(XWindow* window, const XString* title);

/**
 * @brief      同步窗口图标文本到真实原生窗口（对标
 *             QXcbWindow::setWindowIconText，qxcbwindow.cpp:1339-1349）。
 * @details    图标文本是 EWMH 的 `_NET_WM_ICON_NAME`（WM/任务栏在
 *             图标模式下显示的短名，与 _NET_WM_NAME 独立）：
 *             X11 以 UTF8_STRING 类型写该属性（原子缓存，连接期 Intern）；
 *             **非 xcb 构建一律 no-op 返回 false**——Qt 6.8 的
 *             QWidgetPrivate::setWindowIconText_sys 只在 QT_CONFIG(xcb)
 *             下落到平台（qwidget.cpp:6080-6092），Win32/Android 没有
 *             对应通道。未创建窗口/无后端时安全 no-op。
 * @param      window   目标窗口借用指针；可为 NULL。
 * @param      iconText 新图标文本（UTF-8）；可为 NULL 视为空文本。
 * @return     true 已请求平台同步；false 入参非法、未创建窗口或平台不支持。
 */
bool XPlatformNativeWindow_setWindowIconText(XWindow* window,
                                             const XString* iconText);

/**
 * @brief      同步窗口图标到真实原生窗口。
 * @details    对标 QPlatformWindow::setIcon（QWindow::setIcon 句柄存在
 *             即转发平台落地）：X11 写 EWMH _NET_WM_ICON（CARD32 数组，
 *             多尺寸 [w,h,ARGB...] 串联，任务栏/WM/Alt-Tab 取用）；
 *             Win32 用 exe 资源首个图标（.rc `1 ICON`，与资源管理器同
 *             图源）经 WM_SETICON 落地；安卓无运行期窗口图标通道（启
 *             动器图标走 APK mipmap），no-op。未创建窗口/无后端时安全
 *             no-op。icon 为 NULL 时清除平台侧图标（X11 删属性）。
 * @param      window 目标窗口借用指针；可为 NULL。
 * @param      icon   窗口图标借用指针；NULL 表示清除。
 * @return     true 已请求平台同步；false 入参非法或平台不可用。
 */
bool XPlatformNativeWindow_setIcon(XWindow* window, const XIcon* icon);

/**
 * @brief      把窗口最小/最大尺寸同步为原生 WM 尺寸约束。
 * @details    X11 写 WM_NORMAL_HINTS 的 PMinSize|PMaxSize（连同
 *             USPosition|USSize 一起重写，对标 QXcbWindow::applySizeHints）
 *             ——缺此 hint 时 WM 视 min/max 为无约束，setFixedSize 固定
 *             的对话框（XMessageBox 族）仍可被用户拖拽改尺寸（kwin/DDE
 *             实测）。Win32 走 WM_GETMINMAXINFO 另有路径，此接口 no-op。
 *             建窗期由 create 内部同源逻辑首写；运行时 min/max 变化
 *             （XWindow_setMinMaxSize 记账后）调用本接口生效。未创建
 *             窗口时安全 no-op。
 * @param      window 目标窗口借用指针；可为 NULL。
 * @return     true 已同步；false 入参非法或平台不可用。
 */
bool XPlatformNativeWindow_setSizeHints(XWindow* window);

/** @brief 启用/禁用真实窗口的键盘抓取（对标 QPlatformWindow）。 */
bool XPlatformNativeWindow_setKeyboardGrabEnabled(XWindow* window, bool grab);

/** @brief 启用/禁用真实窗口的鼠标抓取（对标 QPlatformWindow）。 */
bool XPlatformNativeWindow_setMouseGrabEnabled(XWindow* window, bool grab);

/** @brief 请求真实窗口激活并获得输入焦点（对标 QPlatformWindow）。 */
bool XPlatformNativeWindow_requestActivate(XWindow* window);

/**
 * @brief      将真实窗口提升到 Z 序顶部（对标 QPlatformWindow::raise，
 *             QWindow::raise 的平台落地）。
 * @details    只提升堆叠顺序，不请求激活（Win32 用
 *             SetWindowPos(HWND_TOP, ..., SWP_NOMOVE|SWP_NOSIZE|
 *             SWP_NOACTIVATE)，Z 序与激活保持解耦）；未创建窗口时
 *             安全 no-op。
 * @param      window 目标窗口借用指针；可为 NULL。
 * @return     true 已请求平台提升；false 入参非法或平台不可用。
 */
bool XPlatformNativeWindow_raise(XWindow* window);

/**
 * @brief      将真实窗口降到 Z 序底部（对标 QPlatformWindow::lower，
 *             QWindow::lower 的平台落地）。
 * @details    只降低堆叠顺序，不改变激活态；未创建窗口时安全 no-op。
 * @param      window 目标窗口借用指针；可为 NULL。
 * @return     true 已请求平台降低；false 入参非法或平台不可用。
 */
bool XPlatformNativeWindow_lower(XWindow* window);

/**
 * @brief      在平台层抓取一个「全局快捷键」组合（X11 XGrabKey /
 *             Win32 RegisterHotKey）。
 * @details    对标 Qt 平台插件里 `QWidget::grabShortcut`
 *             （qwidget.cpp:11894-11903）最终落到平台后端的那一步：把
 *             「修饰位 + 键码」交给窗口系统真抓键，使**应用失焦时**
 *             该组合仍然到达本进程（被动抓键不需要输入焦点）。
 *
 *             X11 后端：在根窗口上 XGrabKey；锁存修饰位（Lock/Mod2）
 *             按四路（无 / Lock / Mod2 / Lock|Mod2）各抓一次，否则开着
 *             NumLock 时热键全部失效。冲突由 X 服务器回 BadAccess：
 *             后端用**作用域错误处理器**在 XSync 期间捕获，捕获到即
 *             回滚四路并返回 false（不抢已注册组合、不崩）。
 *
 *             Win32 后端：RegisterHotKey + WM_HOTKEY；失败（组合已被
 *             占用）返回 false。无窗口系统/能力不足的后端（嵌入式、
 *             未检出 X11 头）恒返回 false，上层据此退回进程内匹配。
 * @param      window 归属窗口借用指针；可为 NULL（表示平台缺省：X11 用
 *             根窗口、Win32 挂到本进程主窗口）。
 * @param      key 公共键码（XKey 枚举；0 无效）。
 * @param      modifiers 修饰位掩码（XKeyboardModifiers 域；
 *             Keypad 位被忽略——它不是可抓键的修饰维度）。
 * @return     true 抓键成功；false 冲突或平台不支持。
 * @note       同一组合重复抓键幂等（引用计数），与
 *             XPlatformNativeWindow_releaseShortcut 配对。
 */
bool XPlatformNativeWindow_grabShortcut(XWindow* window, int key,
                                       XKeyboardModifiers modifiers);

/**
 * @brief      释放一个平台层全局快捷键抓取（与 grabShortcut 成对）。
 * @details    引用计数减到 0 才真正撤销平台抓取；本无抓键时幂等返回 true。
 * @param      window 归属窗口借用指针；可为 NULL。
 * @param      key 公共键码。
 * @param      modifiers 修饰位掩码。
 * @return     true 已释放（含幂等情形）；false 入参非法或平台不可用。
 */
bool XPlatformNativeWindow_releaseShortcut(XWindow* window, int key,
                                          XKeyboardModifiers modifiers);

/**
 * @brief      设置平台层全局快捷键的启用位（对标
 *             QShortcutMap::setShortcutEnabled 的平台侧）。
 * @details    只改派发闸，不撤销抓取：禁用期间组合仍被平台抓到但不投递
 *             按键（避免「撤抓-重抓」抖动与抓到空窗期被别的客户端抢走）。
 * @param      key 公共键码。
 * @param      modifiers 修饰位掩码。
 * @param      enabled true 启用派发，false 静默。
 * @return     true 已更新；false 该组合未抓取或平台不可用。
 */
bool XPlatformNativeWindow_setShortcutEnabled(int key,
                                              XKeyboardModifiers modifiers,
                                              bool enabled);

/**
 * @brief      启动系统级改尺寸会话（对标 `QWindow::startSystemResize`，
 *             qwindow.cpp:1170-1189 的平台后端部分）。
 * @details    X11：向根窗口发 `_NET_WM_MOVERESIZE` ClientMessage（方向码
 *             逐条对齐 Qt `qtEdgesToXcbMoveResizeDirection`，
 *             qxcbwindow.cpp:2451-2472）并 XUngrabPointer 把拖动交给
 *             WM；Win32：`WM_SYSCOMMAND` + `SC_SIZE`（按边缘换算 wParam
 *             的 SC_SIZE 边码）。无 WM 的裸 X 会话不会回响应答——此时
 *             返回 true（消息已发出）但几何不变，调用方不应据此判定失败。
 * @param      window 目标窗口借用指针；不可为 NULL。
 * @param      edges 边缘组合（XWindowEdges 位；须为单边或两条直角邻边，
 *             非法组合返回 false）。
 * @return     true 已发起平台会话；false 入参非法/窗口未建/平台不可用。
 */
bool XPlatformNativeWindow_startSystemResize(XWindow* window, uint32_t edges);

/**
 * @brief      抓取真实屏幕或窗口区域（对标 QScreen::grabWindow）。
 * @param      window 原生窗口 id；0 表示整个虚拟屏幕。
 * @param      x/y    抓取起点；窗口抓取时为窗口客户区坐标。
 * @param      w/h    尺寸；负值表示延伸到目标右下边界。
 * @return     新建像素图；平台不可用或抓取失败返回 NULL。
 */
XPixmap* XPlatformNativeWindow_grabWindow(XWindowId window,
                                           int x, int y, int w, int h);

/* ==================== 原生句柄与反查（平台后端提供） ==================== */

/**
 * @brief      返回窗口的真实原生 WId。
 * @details    X11 为 X Window id（无符号长整数），Win32 为 HWND；
 *             platform 未创建或未连接到窗口系统时返回 0。
 * @param      window 目标窗口借用指针；可为 NULL。
 * @return     真实原生 WId；不可用时返回 0。
 */
XWindowId XPlatformNativeWindow_winId(const XWindow* window);

/**
 * @brief      按真实原生 WId 反查登记的 XWindow。
 * @details    平台注册表线性/表驱查找；命中返回借用指针，未命中返回
 *             NULL。供 XWindow_fromWinId 与平台层的窗口命中测试使用。
 * @param      id 真实原生 WId（X11 Window / Win32 HWND）。
 * @return     对应 XWindow 借用指针；未登记或入参非法返回 NULL。
 */
XWindow* XPlatformNativeWindow_windowForWinId(XWindowId id);

/* ==================== 原生事件泵（平台后端提供） ==================== */

/**
 * @brief      非阻塞处理当前全部待决原生事件。
 * @details    X11 用 XPending 循环 XNextEvent；Win32 用 PeekMessage 循环
 *             PM_REMOVE。每个事件翻译后经 XWindowSystemInterface.handle*
 *             注入（同步自发投递），形成「平台事件 -> 窗口事件槽 -> 重绘
 *             -> XBackingStore flush」闭环。嵌入式/无连接时恒返回 false。
 * @return     true 本次处理并注入了至少一个事件；false 无事件或不可用。
 */
bool XPlatformNativeWindow_processPendingEvents(void);

/**
 * @brief      逻辑 DPI 运行期刷新入口（重读平台 DPI 资源并差分发信号）。
 * @details    X11 后端重读 RESOURCE_MANAGER 中的 Xft.dpi（xrdb 重载后
 *             由应用择机调用；RRScreenChangeNotify 处理路径也会顺带重
 *             读——xcb 无 Xft.dpi 变更推送，Qt 亦靠轮询/手工触发）。
 *             值变化的屏幕经 WSI 入口回填并发射 logicalDotsPerInch-
 *             Changed，重复值不发信号。不支持的平台恒返回 true（无操作）。
 * @return     true 刷新流程执行完毕（无论值是否变化）；false 连接失败。
 */
bool XPlatformNativeWindow_refreshScreenLogicalDpi(void);

/** @brief 安装平台剪贴板后端（X11 Selection 协议/Win32 Clipboard）。
 *  @details 对标 QPlatformClipboard：平台层在连接建立后调用此函数，
 *           使 XClipboard 的复制粘贴经 X11 Selection 或 Win32
 *           Clipboard API 与其他应用互通。仅需调用一次（幂等）。 */
void XPlatformNativeWindow_installClipboardBackend(void);

/**
 * @brief      阻塞等待原生事件，就绪后处理一批并返回。
 * @details    X11 用 poll(XConnectionNumber, POLLIN, msec)；Win32 用
 *             MsgWaitForMultipleObjects(QS_ALLINPUT, msec)。超时/被打断
 *             返回 false；就绪则调用 processPendingEvents 的语义后返回
 *             true。用于「无系统 QAbstractEventDispatcher 事件源」的自绘
 *             主循环（XGuiApplication_waitForEvents 转发入口）。
 * @param      maxMilliseconds 最大阻塞毫秒；0 表示只做一次立即探测。
 * @return     true 就绪并注入了事件；false 超时、被打断或不可用。
 */
bool XPlatformNativeWindow_waitForEvents(int maxMilliseconds);

/**
 * @brief      查询原生输入设备当前按下的修饰键。
 * @details    此接口是 XPlatformIntegration 键盘查询的后端契约：Linux X11
 *             从 Display 的键盘映射读取，Windows 从 GetKeyState 读取；不具备
 *             原生输入后端的嵌入式实现返回 false，调用方据此回退事件缓存。
 *             公共 GUI 层不得直接调用平台 API。
 * @param      outModifiers 成功时写入 XKeyboardModifiers；不可为 NULL。
 * @return     true 已获得即时设备状态；false 后端不可用或参数无效。
 */
bool XPlatformNativeWindow_queryKeyboardModifiers(
        XKeyboardModifiers* outModifiers);

/* ==================== 上屏（平台后端提供） ==================== */

/**
 * @brief      把软件帧缓冲的脏区提交到窗口真实屏幕。
 * @details    X11：优先选择 32 位深 visual 时缓冲可直拷；否则按服务器
 *             字节序把 ARGB32 重排为 24 位后 XPutImage。Win32：把
 *             XImage 行同步进等宽 32 位自顶向下 DIB 后 BitBlt 到窗口 DC。
 *             region 为窗口本地坐标脏区；offset 为缓冲相对窗口的偏移。
 *             由 XPlatformBackingStore 平台后端在 flush 检测到真实 WId
 *             时自动调用；也可供平台层直接驱动离屏合成。
 * @param      window 目标窗口借用指针；可为 NULL。
 * @param      image  软件帧缓冲（ARGB32 预乘 Alpha）；可为 NULL。
 * @param      region 脏区集合；为 NULL/空按整张缓冲处理。
 * @param      offset 缓冲相对窗口的偏移；可为 NULL 按零点处理。
 * @return     true 至少提交了一个区域；false 入参非法或平台不可用。
 */
bool XPlatformNativeWindow_present(XWindow* window, const XImage* image,
                                   const XRegion* region,
                                   const XPoint* offset);

/**
 * @brief      查询平台是否支持对本窗口做软件内容旋转（0/90/180/270）。
 * @details    纯读、无副作用。**按窗口回答**，并自带该窗口的 dpr 口径
 *             （dpr 单源=XWindow_devicePixelRatio）——dpr>1 是否降级由
 *             各后端自持，因为判据取决于本平台 present 路径的物理放大腿
 *             与逐像素转置是否互斥，属平台策略，框架层不内联：
 *              - X11：上屏描述符为 32 位直拷布局（ARGB32 小端 [B,G,R,A]，
 *                契约见本文件顶注）时支持；RGB16(565) 构建与真 24 位视觉
 *                不支持（前者本层不做 565 旋转，后者直拷布局不成立）；
 *                XPutImage 直拷不带缩放 → dpr>1 降级 0°；
 *              - Win32：ARGB32 DIB 路径支持（180° 快路径 + 90/270° 逐
 *                像素转置），RGB16(565) 构建不支持；SetDIBitsToDevice
 *                直拷不带缩放 → dpr>1 降级 0°；
 *              - Android：软件渲染直写 surface，旋转在逻辑空间完成后按
 *                实测 presentScale 放大到物理，两者正交 → dpr>1 仍恒
 *                支持；
 *              - 无后端平台：恒 false——XWindow_setContentRotation 据此
 *                返回 false，调用方置灰 UI。
 * @param      window 目标窗口借用指针；可为 NULL（NULL 视为 dpr=1.0f）。
 * @return     支持返回 true；否则 false。
 */
bool XPlatformNativeWindow_rotationSupported(const XWindow* window);


/* ==================== 原生连接（平台后端提供） ==================== */

/**
 * @brief      返回平台原生连接句柄与类型。
 * @details    X11 返回 Display*（类型 X11）；Win32 返回应用实例
 *             HINSTANCE（类型 Win32）。供 XPlatformNativeInterface 的
 *             "display"/"hinstance" 资源查询；未连接时返回 NULL。
 * @param      outType 输出连接类型；可为 NULL。
 * @return     原生连接句柄；未连接或入参非法返回 NULL。
 */
void* XPlatformNativeWindow_nativeConnection(
        XPlatformNativeWindowConnectionType* outType);

#endif /* XPLATFORMNATIVEWINDOW_ON */

#ifdef __cplusplus
}
#endif

#endif /* XGUI_ON */

#endif /* XPLATFORMNATIVEWINDOW_H */
