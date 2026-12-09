# -*- coding: utf-8 -*-
"""X11 窗口类型修正（板端 xfwm4 任务栏闪根治，2026-12-09）。

[根因] 板端 xfwm4 把 xfce4-panel（_NET_WM_WINDOW_TYPE_DOCK + STICKY）排在一
个更高层；HSF 全屏主窗被 Qt 设成 UTILITY/KDE_OVERRIDE/NORMAL 混合类型时，
切页/滚动的密集 X11 事件激惹 panel 自抬，DOCK 层瞬间越过主窗 ⇒ 任务栏闪。

[实证] xprop 把主窗 _NET_WM_WINDOW_TYPE 改成纯 _NET_WM_WINDOW_TYPE_DOCK
（与 panel 同层）后，受控复现（切远端设置页 + 密集滚动，150 拍高频监视）
闪现从 1 次降到 0 次，且界面显示/全屏完全正常。

[手段] 纯 ctypes 调 libX11 XInternAtom/XChangeProperty，零第三方依赖；
非 X11 平台/取库失败静默跳过（Windows/离屏回归零影响）。全屏时设 DOCK、
退全屏时恢复原类型。
"""

import ctypes
import ctypes.util

_atoms = {}


def _x11():
    """返回 (libX11, display)；任何失败返回 (None, None)（静默跳过）。"""
    try:
        name = ctypes.util.find_library("X11")
        if not name:
            return None, None
        lib = ctypes.CDLL(name)
        lib.XOpenDisplay.argtypes = [ctypes.c_char_p]
        lib.XOpenDisplay.restype = ctypes.c_void_p
        lib.XInternAtom.argtypes = [ctypes.c_void_p, ctypes.c_char_p,
                                    ctypes.c_int]
        lib.XInternAtom.restype = ctypes.c_ulong
        lib.XChangeProperty.argtypes = [
            ctypes.c_void_p, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_ulong,
            ctypes.c_int, ctypes.c_int, ctypes.c_void_p, ctypes.c_int]
        lib.XFlush.argtypes = [ctypes.c_void_p]
        d = lib.XOpenDisplay(None)
        return (lib, d) if d else (None, None)
    except Exception:                                 # noqa: BLE001
        return None, None


def _atom(lib, d, name):
    key = name
    if key not in _atoms:
        _atoms[key] = lib.XInternAtom(d, name.encode("ascii"), False)
    return _atoms[key]


def set_dock(win_id):
    """把窗口类型设为纯 _NET_WM_WINDOW_TYPE_DOCK（与 panel 同层，防闪）。

    :param win_id: Qt winId()（X11 Window id）。
    :returns: True 成功；False 非 X11/失败（静默）。
    """
    lib, d = _x11()
    if lib is None:
        return False
    try:
        prop = _atom(lib, d, "_NET_WM_WINDOW_TYPE")
        dock = _atom(lib, d, "_NET_WM_WINDOW_TYPE_DOCK")
        arr = (ctypes.c_ulong * 1)(dock)
        lib.XChangeProperty(d, int(win_id), prop,
                            _atom(lib, d, "ATOM"), 32, 0,
                            ctypes.cast(arr, ctypes.c_void_p), 1)
        lib.XFlush(d)
        return True
    except Exception:                                 # noqa: BLE001
        return False


def set_normal(win_id):
    """恢复窗口类型为 _NET_WM_WINDOW_TYPE_NORMAL（退全屏时用）。"""
    lib, d = _x11()
    if lib is None:
        return False
    try:
        prop = _atom(lib, d, "_NET_WM_WINDOW_TYPE")
        normal = _atom(lib, d, "_NET_WM_WINDOW_TYPE_NORMAL")
        arr = (ctypes.c_ulong * 1)(normal)
        lib.XChangeProperty(d, int(win_id), prop,
                            _atom(lib, d, "ATOM"), 32, 0,
                            ctypes.cast(arr, ctypes.c_void_p), 1)
        lib.XFlush(d)
        return True
    except Exception:                                 # noqa: BLE001
        return False
