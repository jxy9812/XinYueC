# -*- coding: utf-8 -*-
"""启动进度文件（写侧）：独立启动画面进程与主程序之间**文件管道**。

[为什么 2026-12-09 用户「加载都进进度条吧，要解决动画卡顿，看怎么异步化」]
主程序建远端设置页要 14.8s 同步阻塞 UI 线程 ⇒ 任何**同进程**的动画/进度条
（QTimer 驱动）都会冻结——Qt 单线程绘制是硬约束。⇒ 启动画面挪到**独立
进程**（自带事件循环，主程序阻塞与它无关），两边用一个小进度文件通信：

    主程序（任何阶段，含阻塞段之前写好）──写──▶ boot_progress 文件
    独立画面进程（200ms 轮询读）◀──读── 动画/进度条恒流畅

文件格式（文本行，原子写：tmp + os.replace）::

    PID=12345          # 主程序 pid（画面进程据此判主程序存活）
    stage=正在构建：页内卡片目录
    value=3
    total=19
    DONE=0             # 1 = 主程序让画面退出（预热/启动全部完成）

写侧三个函数：`boot_begin()` 初始化（记 pid、清 DONE）、`boot_stage(text)`
只刷阶段文案、`boot_progress(value, total, stage=None)` 值+文案、
`boot_done()` 通知退出。全部**尽力而为**：写失败静默（独立画面是观感
增强，绝不能反过来影响启动）。
"""

import os

#: 进度文件路径（/tmp 重启即清；独立画面进程与主程序同机）。
PATH = "/tmp/hsf_boot_progress"


def _write(lines):
    """原子写进度文件（tmp + replace；尽力而为，失败静默）。

    [开关] 仅 HSF_BOOT_SPLASH_PROC=1（run_hsfclient.sh 拉起独立画面进程时
    设置）才真写——离屏测试/桌面直跑零副作用（不产生 /tmp 文件）。
    """
    if os.environ.get("HSF_BOOT_SPLASH_PROC") != "1":
        return
    try:
        tmp = PATH + ".tmp"
        with open(tmp, "w", encoding="utf-8") as f:
            f.write("\n".join(lines) + "\n")
        os.replace(tmp, PATH)
    except Exception:                                   # noqa: BLE001
        pass


def boot_begin():
    """主程序启动早期调用：记录 pid、清 DONE。"""
    _write(["PID=%d" % os.getpid(), 'stage=正在启动…',
            "value=0", "total=19", "DONE=0"])


def boot_stage(text):
    """只刷阶段文案（进度条值不变——用于页内分段等细粒度说明）。"""
    _write(["PID=%d" % os.getpid(), "stage=%s" % text,
            "DONE=0"])


def boot_progress(value, total, stage=None):
    """推进度条值 + 阶段文案（prewarm 每页调用）。"""
    lines = ["PID=%d" % os.getpid(),
             "value=%d" % int(value), "total=%d" % int(total), "DONE=0"]
    if stage:
        lines.insert(1, "stage=%s" % stage)
    _write(lines)


def boot_done():
    """通知独立画面进程退出（预热/启动全部完成）。"""
    try:
        with open(PATH, "r", encoding="utf-8") as f:
            old = [l for l in f.read().split("\n")
                   if l and not l.startswith(("stage=", "PID=", "DONE="))]
    except Exception:                                   # noqa: BLE001
        old = ["value=19", "total=19"]
    _write(old + ["DONE=1"])
