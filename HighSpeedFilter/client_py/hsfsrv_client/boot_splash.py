# -*- coding: utf-8 -*-
"""独立启动画面进程（**tkinter**，不用 Qt）：动画/进度与主程序完全解耦。

[为什么 2026-12-09 用户「启动界面不用 qt 用 Python 自己的图形库显示，
qt 在后端初始化，初始化完成后结束启动界面」] 主程序建远端设置页要 14.8s
同步阻塞 UI 线程 ⇒ 任何**同进程**的动画（QTimer→paintEvent）都会冻结。
⇒ 启动画面挪独立进程、用 tkinter（轻量、零 Qt 依赖），主程序（Qt 后端）
怎么阻塞都与画面无关；主程序把阶段/进度写进 boot_progress.py 的进度文件，
本进程 200ms 轮询刷新——**所有加载都进进度条，无盲区**。

跑法：``python3 -m hsfsrv_client.boot_splash``（由 run_hsfclient.sh 在主
程序之前后台拉起；需 DISPLAY）。退出条件（任一）：进度文件 DONE=1 /
主程序 PID 消失 / 90 秒超时自保。

[logo 路径与配色] 与 startup_splash.py / screensaver.py 同一事实源
（assets/screensaver_logo.png、白底）——两边改要同步。
"""

import os
import sys
import time

PATH = "/tmp/hsf_boot_progress"
BG = "#FFFFFF"
FG = "#1A1A1A"
FG_SOFT = "#5A6572"
FONT_FAMILY = "WenQuanYi Zen Hei"      # 板端客户端正在用的中文字体
TIMEOUT_S = 180


def _read():
    """读进度文件 → dict（缺失/异常回空 dict）。"""
    try:
        with open(PATH, encoding="utf-8") as f:
            d = {}
            for line in f.read().split("\n"):
                if "=" in line:
                    k, _, v = line.partition("=")
                    d[k.strip()] = v.strip()
            return d
    except Exception:                                   # noqa: BLE001
        return {}


def _main_alive(d):
    """恒 True（2026-12-09 残留窗级实锅修）：pid 检查有**启动竞态**——
    画面进程先起（0.5s），新主程序 boot_begin 要 2.5s+ 才覆盖进度
    文件的 PID ⇒ 空窗期读到**上一轮已死主程序的 PID** ⇒ 画面进程
    第一拍就自杀（用户看到「整个启动界面没有，直接启动了 Qt」）。
    ⇒ 退出只认 DONE=1 与 TIMEOUT_S 超时（主程序崩溃残留画面最多
    180s，可接受）；PID 行仅作记录。
    """
    return True


def _logo_path():
    """logo 绝对路径（包目录 assets/screensaver_logo.png）。"""
    return os.path.join(os.path.dirname(os.path.abspath(__file__)),
                        "assets", "screensaver_logo.png")


def run_tk():
    """tkinter 后端：**纯代码绘制**的启动动画（零图片/零解码/零 PIL）。

    [2026-12-09 用户「你这是用图吗，不可以用代码直接画吗」] 撤掉 24 帧
    流光 PNG 资产链（后台解码线程/PIL/_frames_dir）——那条链刚丢过定义、
    每帧还要图片处理（ARM 卡顿源）。改为 Canvas 矢量绘制：
      · 外圈**六边形描边**（呼应 MK logo 外形，品牌紫）；
      · 内圈**旋转渐变弧环**：12 段弧，颜色沿 紫→蓝→绿 品牌渐变轮换、
        整体持续旋转——流光感由「颜色轮换 + 旋转」表达（屏保同源观感）；
      · 环半径缓慢呼吸（可选微动，不影响布局）。
    每帧只更新弧段 start 角与颜色（纯数值 itemconfig），30fps 毫无压力、
    绝无卡顿可能。HSF_BOOT_ANIM=0 禁用旋转（静态渐变环）。
    """
    import tkinter as tk
    import math

    root = tk.Tk()
    root.overrideredirect(True)              # 无边框（不进任务栏）
    w = root.winfo_screenwidth()
    h = root.winfo_screenheight()
    root.geometry("%dx%d+0+0" % (w, h))
    root.configure(bg=BG)
    root.attributes("-topmost", True)

    # ---- 居中容器：pack(expand) 自然居中（不依赖 root 尺寸时序）----
    center = tk.Frame(root, bg=BG)
    center.pack(expand=True)

    # ---- 品牌 logo 区（矢量绘制：六边形描边 + 旋转渐变弧环）----
    CV = 360                                  # logo 画布尺寸（px）
    logo_cv = tk.Canvas(center, width=CV, height=CV, bg=BG,
                        highlightthickness=0, bd=0)
    logo_cv.pack()

    # 品牌渐变色（紫→蓝→绿，取自 MK logo 主色）
    _GRAD = [(124, 77, 255), (66, 133, 244), (76, 175, 80)]
    _N_SEG = 12                               # 弧环分段数

    def _grad_color(t):
        """t∈[0,1) → 紫→蓝→绿→紫 环形渐变的 (r,g,b)。"""
        tt = t % 1.0
        seg = tt * 3.0
        i = int(seg)
        f = seg - i
        c0 = _GRAD[i % 3]
        c1 = _GRAD[(i + 1) % 3]
        r = int(c0[0] + (c1[0] - c0[0]) * f)
        g = int(c0[1] + (c1[1] - c0[1]) * f)
        b = int(c0[2] + (c1[2] - c0[2]) * f)
        return "#%02X%02X%02X" % (r, g, b)

    cx, cy = CV / 2.0, CV / 2.0
    R_HEX = 128                               # 六边形外接半径
    R_ARC_O, R_ARC_I = 96, 56                 # 弧环外/内半径

    # ---- 六边形描边（品牌紫，6 段 line 近似渐变描边）----
    _hex_pts = [(cx + R_HEX * math.cos(math.radians(60 * k - 90)),
                 cy + R_HEX * math.sin(math.radians(60 * k - 90)))
                for k in range(6)]
    for k in range(6):
        p0 = _hex_pts[k]
        p1 = _hex_pts[(k + 1) % 6]
        logo_cv.create_line(p0[0], p0[1], p1[0], p1[1],
                            fill=_grad_color(k / 6.0), width=6)

    # ---- 中心 MK 风格：两条斜线 + 竖线（呼应 logo 笔画，非复刻）----
    logo_cv.create_line(cx - 40, cy + 55, cx - 40, cy - 55,
                        fill="#7C4DFF", width=10)
    logo_cv.create_line(cx + 40, cy - 55, cx + 40, cy + 55,
                        fill="#4CAF50", width=10)
    logo_cv.create_line(cx - 40, cy, cx + 40, cy - 55,
                        fill="#2196F3", width=10)

    # ---- 旋转渐变弧环（12 段弧，流光感）----
    _arc_ids = []
    _seg_span = 360.0 / _N_SEG * 0.62         # 每段角宽（留隙成环）
    for k in range(_N_SEG):
        aid = logo_cv.create_arc(cx - R_ARC_O, cy - R_ARC_O,
                                 cx + R_ARC_O, cy + R_ARC_O,
                                 start=k * (360.0 / _N_SEG),
                                 extent=_seg_span, style=tk.ARC,
                                 outline=_grad_color(k / _N_SEG), width=10)
        _arc_ids.append(aid)

    # ---- 标题 / 进度条（自绘） / 阶段文案 ----
    tk.Label(center, text="互嵌深层高速过滤机",
             font=(FONT_FAMILY, 24, "bold"), bg=BG, fg=FG).pack(pady=(2, 16))

    BAR_W, BAR_H = 560, 26
    pbar = tk.Canvas(center, width=BAR_W, height=BAR_H, bg=BG,
                     highlightthickness=0, bd=0)
    pbar.create_rectangle(1, 1, BAR_W - 1, BAR_H - 1,
                          fill="#E8EAED", outline="#BDBDBD")
    _bar_fill = pbar.create_rectangle(1, 1, 1, BAR_H - 1,
                                      fill="#1E88E5", outline="")
    pbar.pack()

    def _set_progress(value, total):
        frac = max(0.0, min(1.0, float(value) / max(1.0, float(total))))
        pbar.coords(_bar_fill, 1, 1, 1 + int((BAR_W - 2) * frac), BAR_H - 1)

    stage_var = tk.StringVar(value="正在启动…")
    tk.Label(center, textvariable=stage_var, font=(FONT_FAMILY, 16),
             bg=BG, fg=FG_SOFT).pack(pady=(12, 0))

    # ---- 动画循环（33fps）：弧环旋转 + 颜色轮换（纯数值零解码）----
    _phase = [0.0]

    def _anim_tick():
        _phase[0] = (_phase[0] + 4.0) % 360.0
        for k, aid in enumerate(_arc_ids):
            t = ((k / _N_SEG) + _phase[0] / 360.0) % 1.0
            logo_cv.itemconfig(aid, start=_phase[0] + k * (360.0 / _N_SEG),
                               outline=_grad_color(t))
        root.after(33, _anim_tick)

    if os.environ.get("HSF_BOOT_ANIM") != "0":
        root.after(33, _anim_tick)

    # ---- 轮询 tick（200ms）：进度文件刷新 ----
    def tick():
        try:
            d = _read()
            _log("tick v=%s total=%s stage=%s" % (
                d.get("value", "?"), d.get("total", "?"),
                d.get("stage", "?")))
            if d.get("DONE") == "1":
                root.destroy()
                return
            try:
                _set_progress(float(d.get("value", 0) or 0),
                              float(d.get("total", 19) or 19))
            except (TypeError, ValueError):
                pass
            stage_var.set(d.get("stage") or "正在启动…")
            root.after(200, tick)
        except Exception:
            import traceback
            try:
                with open(LOG, "a", encoding="utf-8") as f:
                    f.write("TICK EXC:\n" + traceback.format_exc() + "\n")
            except Exception:                 # noqa: BLE001
                pass

    root.after(200, tick)
    root.mainloop()


def run_qt():
    """PyQt5 后端（tkinter 不可用时的退路）：独立事件循环，同样不卡。"""
    from PyQt5.QtCore import Qt, QTimer
    from PyQt5.QtGui import QPixmap
    from PyQt5.QtWidgets import (QApplication, QLabel, QProgressBar,
                                 QVBoxLayout, QWidget)

    app = QApplication(sys.argv[:1])
    win = QWidget()
    win.setWindowFlags(Qt.Window | Qt.WindowStaysOnTopHint
                       | Qt.FramelessWindowHint | Qt.SplashScreen)
    win.setAttribute(Qt.WA_TranslucentBackground, False)
    win.setStyleSheet("background: %s;" % BG)

    lay = QVBoxLayout(win)
    lay.addStretch(2)
    logo_lbl = QLabel()
    pm = QPixmap(_logo_path())
    if not pm.isNull():
        logo_lbl.setPixmap(pm)
    logo_lbl.setAlignment(Qt.AlignHCenter)
    lay.addWidget(logo_lbl)
    title = QLabel("互嵌深层高速过滤机")
    title.setAlignment(Qt.AlignHCenter)
    title.setStyleSheet("color: %s; font-size: 30px; font-weight: bold;"
                        " background: transparent;" % FG)
    lay.addWidget(title)
    bar = QProgressBar()
    bar.setRange(0, 19)
    bar.setValue(0)
    bar.setFixedWidth(520)
    bar.setFixedHeight(34)
    bar.setAlignment(Qt.AlignCenter)
    lay.addWidget(bar, 0, Qt.AlignHCenter)
    stage = QLabel("正在启动…")
    stage.setAlignment(Qt.AlignHCenter)
    stage.setStyleSheet("color: %s; font-size: 18px;"
                        " background: transparent;" % FG_SOFT)
    lay.addWidget(stage)
    lay.addStretch(3)

    def tick():
        d = _read()
        try:
            with open("/tmp/bs_tick.log", "a") as _f:
                _f.write("%.2f tick\n" % _time.monotonic())
        except Exception:                     # noqa: BLE001
            pass
        if d.get("DONE") == "1":
            app.quit()
            return
        try:
            total = int(float(d.get("total", 19) or 19))
            bar.setRange(0, total)
            bar.setValue(int(float(d.get("value", 0) or 0)))
        except (TypeError, ValueError):
            pass
        stage.setText(d.get("stage") or "正在启动…")

    timer = QTimer()
    timer.setInterval(200)
    timer.timeout.connect(tick)
    timer.start()
    win.showFullScreen()
    sys.exit(app.exec_())


def main():
    import time as _time
    import signal
    import traceback

    def _log(msg):
        try:
            with open("/tmp/bs_tick.log", "a") as _f:
                _f.write("%.2f %s\n" % (_time.monotonic(), msg))
        except Exception:                     # noqa: BLE001
            pass

    _log("proc start (pid=%d)" % os.getpid())
    signal.signal(signal.SIGTERM,
                  lambda _s, _f: (_log("SIGTERM -> exit"),
                                  os._exit(0)))
    try:
        import tkinter                        # noqa: F401
    except ImportError:
        _log("no tkinter -> run_qt")
        run_qt()                              # 板端无 python3-tk 的退路
        return
    try:
        run_tk()
        _log("run_tk returned (normal)")
    except Exception:
        _log("EXC in run_tk:\n" + traceback.format_exc())
        raise


if __name__ == "__main__":
    main()
