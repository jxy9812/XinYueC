# -*- coding: utf-8 -*-
"""标题栏电源菜单：关机 / 重启（2026-12-04 用户口径）。

[交互]
======
* 标题栏新增**电源徽章**（PowerBadge，红色 hover 提示），点击弹出本卡；
* 卡片里两张**图标 + 名字**的大按钮：关机（红）、重启（蓝）；
* 点卡片外部自动关闭（Qt.Popup）；再点电源徽章也关闭（主窗 toggle）；
* 点击动作只发信号，**真正执行在 MainWindow**（本地设置/权限/状态栏
  提示都在那一层收口）。

[为什么不直接在这里调 C] 卡片是纯界面；执行要处理 native 库缺失、
失败原因、状态栏文案与"先关卡片再执行"的时序。放 MainWindow 一层，
测试也能用替身桥验证调用而**不会真的关机**。

[位图]
======
不引外部图片资源：用 QPainter 画抗锯齿图标（2× 超采样 + 圆形渐变底），
与标题栏二维码/相机徽章同口径。关机 = 电源符号（缺口圆 + 竖线）；
重启 = 圆弧箭头。颜色与尺寸都按逻辑像素算，换缩放/主题不糊。
"""

import time

from PyQt5.QtCore import QPoint, QRectF, Qt, pyqtSignal
from PyQt5.QtGui import (QBrush, QColor, QLinearGradient, QPainter,
                         QPainterPath, QPen, QPixmap, QPolygonF)
from PyQt5.QtWidgets import (QHBoxLayout, QLabel, QPushButton, QVBoxLayout,
                             QWidget)

from . import theme

__all__ = ["PowerBadge", "PowerMenuCard", "render_action_icon"]


def _logical_pixmap(size):
    """建一张 2× 超采样的透明画布（返回 pixmap + 已 scale 的 painter）。"""
    ratio = 2
    pm = QPixmap(int(size * ratio), int(size * ratio))
    pm.fill(Qt.transparent)
    p = QPainter(pm)
    p.setRenderHint(QPainter.Antialiasing, True)
    p.scale(ratio, ratio)
    return pm, p


def draw_power_symbol(painter, size, color, width=5.0):
    """画标准电源符号（顶部缺口的圆 + 中间竖线）。"""
    pen = QPen(QColor(color))
    pen.setWidthF(width)
    pen.setCapStyle(Qt.RoundCap)
    painter.setPen(pen)
    painter.setBrush(Qt.NoBrush)
    rect = QRectF(size * 0.22, size * 0.24, size * 0.56, size * 0.56)
    # 从 125° 逆时针画 290° 到 55°，**缺口正中朝上**（标准电源符号）。
    painter.drawArc(rect, 125 * 16, 290 * 16)
    painter.drawLine(QPoint(int(round(size * 0.5)), int(round(size * 0.14))),
                     QPoint(int(round(size * 0.5)), int(round(size * 0.46))))


def draw_restart_symbol(painter, size, color, width=5.0):
    """画圆弧箭头（重启）。"""
    pen = QPen(QColor(color))
    pen.setWidthF(width)
    pen.setCapStyle(Qt.RoundCap)
    painter.setPen(pen)
    painter.setBrush(Qt.NoBrush)
    rect = QRectF(size * 0.22, size * 0.22, size * 0.56, size * 0.56)
    # 从 30° 逆时针 285°，右上留口给箭头。
    painter.drawArc(rect, 30 * 16, 285 * 16)
    # 箭头：落在 30° 端点，沿切线方向。
    cx = cy = size * 0.5
    radius = size * 0.28
    import math
    angle = math.radians(30.0)
    px = cx + radius * math.cos(angle)
    py = cy - radius * math.sin(angle)
    # 逆时针切线方向 (-sin, -cos)
    tx, ty = -math.sin(angle), -math.cos(angle)
    nx, ny = -ty, tx
    tip = QPoint(int(round(px + tx * size * 0.10)),
                 int(round(py + ty * size * 0.10)))
    b1 = QPoint(int(round(px + nx * size * 0.075)),
                int(round(py + ny * size * 0.075)))
    b2 = QPoint(int(round(px - nx * size * 0.075)),
                int(round(py - ny * size * 0.075)))
    painter.setBrush(QBrush(QColor(color)))
    painter.setPen(Qt.NoPen)
    painter.drawPolygon(QPolygonF([tip, b1, b2]))


def render_action_icon(kind, size=64):
    """生成电源菜单大图标（关机红 / 重启蓝，圆底 + 白色符号）。"""
    pm, p = _logical_pixmap(size)
    if kind == "restart":
        top, bottom = QColor("#4FC3F7"), QColor("#1565C0")
    else:
        top, bottom = QColor("#FF8A80"), QColor("#C62828")
    grad = QLinearGradient(0, 0, 0, size)
    grad.setColorAt(0.0, top)
    grad.setColorAt(1.0, bottom)
    p.setPen(Qt.NoPen)
    p.setBrush(QBrush(grad))
    p.drawEllipse(QRectF(2.0, 2.0, size - 4.0, size - 4.0))
    # 顶部高光（很淡，避免图标显平）。
    p.setBrush(QColor(255, 255, 255, 38))
    p.drawEllipse(QRectF(size * 0.16, size * 0.10,
                         size * 0.68, size * 0.36))
    if kind == "restart":
        draw_restart_symbol(p, size, "#FFFFFF", max(3.0, size * 0.075))
    else:
        draw_power_symbol(p, size, "#FFFFFF", max(3.0, size * 0.075))
    p.end()
    pm.setDevicePixelRatio(2)
    return pm


class PowerBadge(QPushButton):
    """标题栏电源徽章：白色电源符号（与二维码/相机徽章同尺寸同 hover）。"""

    def __init__(self, parent=None):
        QPushButton.__init__(self, parent)
        self.setFixedSize(32, 32)
        self.setCursor(Qt.PointingHandCursor)
        self.setAttribute(Qt.WA_AcceptTouchEvents, True)
        self.setToolTip("电源：关机 / 重启")
        self.setAccessibleName("电源菜单")
        self.setStyleSheet(
            "QPushButton { background: transparent; border: none; }"
            "QPushButton:hover { background-color: rgba(255,255,255,0.12);"
            " border-radius: 6px; }")

    def paintEvent(self, _event):
        p = QPainter(self)
        p.setRenderHint(QPainter.Antialiasing, True)
        ox = (self.width() - 22.0) / 2.0
        oy = (self.height() - 22.0) / 2.0
        p.translate(ox, oy)
        draw_power_symbol(p, 22.0, "#FFFFFF", 2.0)
        p.end()


class PowerActionTile(QPushButton):
    """一张大按钮：图标 + 名字 + 一句说明（整块可点，触屏友好）。"""

    def __init__(self, kind, title, subtitle, parent=None):
        QPushButton.__init__(self, parent)
        self.kind = str(kind)
        self.setCursor(Qt.PointingHandCursor)
        self.setFixedSize(168, 158)
        self.setStyleSheet(
            "QPushButton { background: #F8FBFE; border: 1px solid #DDE8F2;"
            " border-radius: 14px; }"
            "QPushButton:hover { background: #EEF6FD;"
            " border-color: #90CAF9; }"
            "QPushButton:pressed { background: #E3F2FD;"
            " border-color: #64B5F6; }")
        lay = QVBoxLayout(self)
        lay.setContentsMargins(12, 12, 12, 10)
        lay.setSpacing(3)
        icon = QLabel()
        icon.setPixmap(render_action_icon(self.kind, 64))
        icon.setAlignment(Qt.AlignCenter)
        icon.setAttribute(Qt.WA_TransparentForMouseEvents, True)
        lay.addWidget(icon, 0, Qt.AlignHCenter)
        lay.addSpacing(2)
        name = QLabel(title)
        name.setAlignment(Qt.AlignCenter)
        name.setAttribute(Qt.WA_TransparentForMouseEvents, True)
        name.setStyleSheet(
            "QLabel { color: #1F3B57; font-size: 20px; font-weight: bold;"
            " background: transparent; }")
        lay.addWidget(name)
        desc = QLabel(subtitle)
        desc.setAlignment(Qt.AlignCenter)
        desc.setWordWrap(True)
        desc.setAttribute(Qt.WA_TransparentForMouseEvents, True)
        desc.setStyleSheet(theme.caption_label_qss())
        lay.addWidget(desc)
        #: 测试/外部读文案用（QLabel.text 已足够，这里留名字与说明原文）。
        self.title_text = str(title)
        self.subtitle_text = str(subtitle)


class PowerMenuCard(QWidget):
    """标题栏电源徽章弹出的**关机 / 重启**卡（Qt.Popup，点外部关闭）。"""

    actionChosen = pyqtSignal(str)

    def __init__(self, parent=None):
        QWidget.__init__(self, parent)
        self.setWindowTitle("电源")
        self.setWindowFlags(Qt.Popup | Qt.FramelessWindowHint
                            | Qt.WindowStaysOnTopHint)
        self.setObjectName("HsfPowerCard")
        #: Qt.Popup 点外部会自动 hide；记录 hide 时刻给主窗判"这次点击是
        #: 关掉刚被外部关掉的卡，不是重新打开"（否则 badge 二次点击会重开）。
        self._hidden_at = 0.0
        self._hsf_extra_qss = (
            "#HsfPowerCard { background: %s; border: 1px solid %s;"
            " border-radius: 12px; }"
            % (theme._tok("white"), theme._tok("border_soft")))
        theme.apply_window(self)

        root = QVBoxLayout(self)
        root.setContentsMargins(16, 12, 16, 14)
        root.setSpacing(8)

        head = QHBoxLayout()
        title = QLabel("电源管理")
        title.setStyleSheet(
            "QLabel { color: %s; font-size: 21px; font-weight: bold;"
            " background: transparent; }" % theme._tok("title_text"))
        head.addWidget(title)
        head.addStretch(1)
        close_btn = QPushButton("×")
        close_btn.setFixedSize(28, 28)
        close_btn.setCursor(Qt.PointingHandCursor)
        close_btn.setStyleSheet(
            "QPushButton { background: transparent; border: none;"
            " padding: 0px; color: %s; font-size: 22px; }"
            "QPushButton:hover { background-color: %s; border-radius: 14px; }"
            % (theme._tok("text_dim"), theme._tok("hover_bg")))
        close_btn.clicked.connect(self.close)
        head.addWidget(close_btn)
        root.addLayout(head)

        sub = QLabel("关机或重启都会再次确认；只影响本机，执行后当前会话会立即中断。")
        sub.setWordWrap(True)
        sub.setStyleSheet(theme.caption_label_qss())
        root.addWidget(sub)

        row = QHBoxLayout()
        row.setSpacing(14)
        self.shutdown_tile = PowerActionTile(
            "shutdown", "关机", "关闭设备电源")
        self.restart_tile = PowerActionTile(
            "restart", "重启", "重新启动设备")
        for tile in (self.shutdown_tile, self.restart_tile):
            tile.clicked.connect(
                lambda _checked=False, k=tile.kind: self._choose(k))
            row.addWidget(tile)
        root.addLayout(row)

        hint = QLabel("提示：请先停止自动运行与现场设备，避免带载断电。")
        hint.setWordWrap(True)
        hint.setStyleSheet(
            "QLabel { color: #B26A00; font-size: 14px;"
            " background: transparent; }")
        root.addWidget(hint)

        self.setFixedWidth(400)

    def hideEvent(self, event):
        self._hidden_at = time.monotonic()
        QWidget.hideEvent(self, event)

    def recently_hidden(self, window_ms=350):
        """刚被外部点击关掉？（主窗据此把紧随的徽章点击当成"关闭"）。"""
        return (time.monotonic() - self._hidden_at) * 1000.0 < float(window_ms)

    def _choose(self, kind):
        """点选项 ⇒ 先关卡片再发信号（执行层不会看到还开着的弹层）。"""
        self.close()
        self.actionChosen.emit(str(kind))

    def popup(self, anchor):
        """贴着电源徽章弹出（右对齐；夹在屏幕可用区内）。"""
        self.adjustSize()
        if anchor is not None:
            g = anchor.mapToGlobal(QPoint(0, anchor.height()))
            x = g.x() + anchor.width() - self.width()
            y = g.y() + 8
            scr = anchor.screen()
            if scr is not None:
                av = scr.availableGeometry()
                x = max(av.left() + 8,
                        min(x, av.right() + 1 - self.width() - 8))
                y = max(av.top() + 8,
                        min(y, av.bottom() + 1 - self.height() - 8))
            self.move(x, y)
        self.show()
        self.raise_()
        self.activateWindow()
