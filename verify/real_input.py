# -*- coding: utf-8 -*-
"""真实鼠标操作工具：Win32 SendInput 注入 + 窗口截图。

[为什么不用 PostMessage]
PostMessage 是"往窗口消息队列塞一条消息"，绕过了系统输入栈：
· 不经过坐标变换（DPI / 多屏 / 窗口缩放全不生效）
· 不触发鼠标捕获、hover、拖拽状态机
· 真机（板端触摸）根本不走这条路径
⇒ 用它测"点击能不能生效"是假绿。SendInput 把事件注入**系统输入队列**，
对目标程序来说与真人鼠标完全等价（Windows 官方文档口径），也是触摸屏
驱动最终走的同一条路径。

用法（被其它脚本 import）：
    move_to(x, y); click(); drag(x1,y1,x2,y2); shot(hwnd, path)
"""
import ctypes
import ctypes.wintypes as wt
import time

user32 = ctypes.windll.user32

# [SendInput 声明必须严格按 Win32 ABI] 踩过的坑：
# · `SendInput` 未声明 argtypes/restype ⇒ Windows x64 下返回值按 32 位
#   截断、且结构体按默认对齐传可能整体错位 ⇒ 调用无效果、返回 0/None。
# · `INPUT` 在 x64 上是 **40 字节**（type 4 + 对齐填充 4 + union 32）；
#   union 里 `MOUSEINPUT` 是 32 字节（3×LONG + DWORD×3 + ULONG_PTR）。
#   若把 dwExtraInfo 声明成 POINTER 则 32 位版本会错，x64 恰好对上，
#   但**必须**显式给 argtypes 才不会在 x64 上被截断。
INPUT_MOUSE = 0
MOUSEEVENTF_MOVE = 0x0001
MOUSEEVENTF_LEFTDOWN = 0x0002
MOUSEEVENTF_LEFTUP = 0x0004
MOUSEEVENTF_WHEEL = 0x0800
MOUSEEVENTF_ABSOLUTE = 0x8000
MOUSEEVENTF_VIRTUALDESK = 0x4000
SM_CXSCREEN = 0
SM_CYSCREEN = 1

ULONG_PTR = ctypes.c_ulonglong if ctypes.sizeof(
    ctypes.c_void_p) == 8 else ctypes.c_ulong


class MOUSEINPUT(ctypes.Structure):
    _fields_ = [("dx", wt.LONG), ("dy", wt.LONG),
                ("mouseData", wt.DWORD), ("dwFlags", wt.DWORD),
                ("time", wt.DWORD), ("dwExtraInfo", ULONG_PTR)]


class KEYBDINPUT(ctypes.Structure):
    _fields_ = [("wVk", wt.WORD), ("wScan", wt.WORD),
                ("dwFlags", wt.DWORD), ("time", wt.DWORD),
                ("dwExtraInfo", ULONG_PTR)]


class HARDWAREINPUT(ctypes.Structure):
    _fields_ = [("uMsg", wt.DWORD), ("wParamL", wt.WORD),
                ("wParamH", wt.WORD)]


class _INPUT_UNION(ctypes.Union):
    _fields_ = [("mi", MOUSEINPUT), ("ki", KEYBDINPUT),
                ("hi", HARDWAREINPUT)]


class INPUT(ctypes.Structure):
    _anonymous_ = ("u",)
    _fields_ = [("type", wt.DWORD), ("u", _INPUT_UNION)]


user32.SendInput.argtypes = (wt.UINT, ctypes.POINTER(INPUT), ctypes.c_int)
user32.SendInput.restype = wt.UINT


def _send(*events):
    n = len(events)
    arr = (INPUT * n)()
    for i, (flags, dx, dy) in enumerate(events):
        arr[i].type = INPUT_MOUSE
        # [dwExtraInfo 必须是整数 0] 声明成 ULONG_PTR 后传 None 会
        # TypeError（'NoneType' cannot be interpreted as an integer）。
        arr[i].u.mi = MOUSEINPUT(int(dx), int(dy), 0, int(flags), 0, 0)
    sent = user32.SendInput(n, arr, ctypes.sizeof(INPUT))
    if sent != n:
        print("[real_input] SendInput 只发出 %d/%d" % (sent, n), flush=True)
    return sent == n


def _to_abs(x, y):
    """屏幕坐标 → 绝对坐标（0..65535，虚拟桌面口径）。"""
    vx = user32.GetSystemMetrics(76)        # SM_XVIRTUALSCREEN
    vy = user32.GetSystemMetrics(77)        # SM_YVIRTUALSCREEN
    vw = user32.GetSystemMetrics(78)        # SM_CXVIRTUALSCREEN
    vh = user32.GetSystemMetrics(79)        # SM_CYVIRTUALSCREEN
    if vw <= 0:
        vw = user32.GetSystemMetrics(SM_CXSCREEN)
    if vh <= 0:
        vh = user32.GetSystemMetrics(SM_CYSCREEN)
    ax = int(round((x - vx) * 65535.0 / max(1, vw - 1)))
    ay = int(round((y - vy) * 65535.0 / max(1, vh - 1)))
    return max(0, min(65535, ax)), max(0, min(65535, ay))


def move_to(x, y, settle=0.06):
    ax, ay = _to_abs(x, y)
    _send((MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE
           | MOUSEEVENTF_VIRTUALDESK, ax, ay))
    time.sleep(settle)


def click(x=None, y=None, settle=0.08):
    """真实左键单击（可选先移动到 x,y）。"""
    if x is not None:
        move_to(x, y)
    _send((MOUSEEVENTF_LEFTDOWN, 0, 0))
    time.sleep(0.04)
    _send((MOUSEEVENTF_LEFTUP, 0, 0))
    time.sleep(settle)


def double_click(x=None, y=None, gap=0.06):
    if x is not None:
        move_to(x, y)
    for _ in range(2):
        _send((MOUSEEVENTF_LEFTDOWN, 0, 0))
        time.sleep(0.02)
        _send((MOUSEEVENTF_LEFTUP, 0, 0))
        time.sleep(gap)


def drag(x1, y1, x2, y2, steps=18, hold=0.02):
    """真实按住拖动（用于滑块、分割条、长按拖拽豁免的验证）。"""
    move_to(x1, y1)
    _send((MOUSEEVENTF_LEFTDOWN, 0, 0))
    time.sleep(0.06)
    for i in range(1, steps + 1):
        t = i / float(steps)
        move_to(int(x1 + (x2 - x1) * t), int(y1 + (y2 - y1) * t),
                settle=hold)
    time.sleep(0.05)
    _send((MOUSEEVENTF_LEFTUP, 0, 0))
    time.sleep(0.12)


def scroll(x, y, notches, settle=0.12):
    """滚轮（正=上滚 / 负=下滚）。"""
    move_to(x, y)
    delta = wt.WORD(notches * 120 if notches >= 0
                    else (0x10000 + notches * 120) & 0xFFFF).value
    arr = (INPUT * 1)()
    arr[0].type = INPUT_MOUSE
    arr[0].u.mi = MOUSEINPUT(0, 0, delta,
                             MOUSEEVENTF_WHEEL, 0, 0)
    user32.SendInput(1, arr, ctypes.sizeof(INPUT))
    time.sleep(settle)


# ---- 窗口与截图 ----
def find_window(pid):
    """按 pid 找第一个有标题的可见顶层窗。"""
    out = []
    PROC = ctypes.WINFUNCTYPE(ctypes.c_bool, wt.HWND, wt.LPARAM)

    def cb(h, _l):
        if user32.IsWindowVisible(h):
            p = wt.DWORD()
            user32.GetWindowThreadProcessId(h, ctypes.byref(p))
            if p.value == pid:
                buf = ctypes.create_unicode_buffer(256)
                user32.GetWindowTextW(h, buf, 256)
                if buf.value.strip():
                    out.append((h, buf.value))
        return True

    user32.EnumWindows(PROC(cb), 0)
    return out[0] if out else (None, None)


def window_rect(hwnd):
    r = wt.RECT()
    user32.GetWindowRect(hwnd, ctypes.byref(r))
    return r.left, r.top, r.right, r.bottom


def focus(hwnd):
    """把窗口提到前台（模拟真实用户点任务栏切过来）。"""
    user32.ShowWindow(hwnd, 9)          # SW_RESTORE
    user32.SetForegroundWindow(hwnd)
    time.sleep(0.35)


def shot(hwnd, path):
    """PrintWindow 抓窗口（含客户区与边框）。返回 (w,h)。"""
    g = ctypes.windll.gdi32
    l, t, r, b = window_rect(hwnd)
    w, h = r - l, b - t
    if w <= 0 or h <= 0:
        return 0, 0
    hdc = user32.GetWindowDC(hwnd)
    mdc = g.CreateCompatibleDC(hdc)
    bmp = g.CreateCompatibleBitmap(hdc, w, h)
    g.SelectObject(mdc, bmp)
    # PW_RENDERFULLCONTENT = 2（抓 GPU/合成内容；3 = 兼容全内容）
    user32.PrintWindow(hwnd, mdc, 3)

    class BMI(ctypes.Structure):
        _fields_ = [("biSize", wt.DWORD), ("biWidth", ctypes.c_long),
                    ("biHeight", ctypes.c_long), ("biPlanes", wt.WORD),
                    ("biBitCount", wt.WORD), ("biCompression", wt.DWORD),
                    ("biSizeImage", wt.DWORD),
                    ("biXPelsPerMeter", ctypes.c_long),
                    ("biYPelsPerMeter", ctypes.c_long),
                    ("biClrUsed", wt.DWORD),
                    ("biClrImportant", wt.DWORD)]

    bi = BMI()
    bi.biSize = ctypes.sizeof(BMI)
    bi.biWidth = w
    bi.biHeight = -h          # 负数 = 自顶向下
    bi.biPlanes = 1
    bi.biBitCount = 32
    buf = ctypes.create_string_buffer(w * h * 4)
    g.GetDIBits(mdc, bmp, 0, h, buf, ctypes.byref(bi), 0)
    from PIL import Image
    Image.frombuffer("RGBA", (w, h), buf.raw, "raw", "BGRA", 0, 1) \
         .convert("RGB").save(path)
    g.DeleteObject(bmp)
    g.DeleteDC(mdc)
    user32.ReleaseDC(hwnd, hdc)
    return w, h
