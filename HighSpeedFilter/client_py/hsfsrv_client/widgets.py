# -*- coding: utf-8 -*-
"""通用 UI 组件：卡片 / 标题栏 / 状态栏 / 数值块 / 导航面板 / 分割主窗。

[C 端对应] 逐一对齐：
    HsfTitleBar   → TitleBar   （深蓝底 40px，☰ + 居中标题 + 模式/健康/时钟/温湿度）
    HsfStatusBar  → StatusBar  （黑底 28px，左状态右连接信息）
    HsfNavPanel   → NavPanel   （左侧停靠树，可拖宽）
    HsfDataBar    → 本文件的 StatBlock（数值块）
"""

import os

from PyQt5.QtCore import (QDateTime, QEvent, QPoint, QPointF, QRect, QRectF,
                          QSize, Qt, QTimer, pyqtSignal)
from PyQt5.QtGui import (QBrush, QColor, QFont, QFontMetrics, QLinearGradient,
                         QPainter, QPalette, QPen, QPixmap, QPolygonF,
                         QRadialGradient, QPainterPath)
from PyQt5.QtWidgets import (QFrame, QHBoxLayout, QLabel, QMenu, QPushButton,
                             QScrollArea, QSizePolicy, QSlider, QSplitter,
                             QStyle, QStyleOptionSlider, QVBoxLayout, QWidget)

from . import theme
from .power_menu import PowerBadge


def _escape(text):
    """HTML 转义（富文本里 & < > 会破坏排版）。"""
    return (str(text).replace("&", "&amp;").replace("<", "&lt;")
            .replace(">", "&gt;"))


class RichLabel(QLabel):
    """富文本标签，但 `text()` 返回**纯文本**。

    [为什么要这么绕] StatBlock 把「数值 + 单位」合成**一段富文本**（同一行、
    同一基线、同一字号）⇒ QLabel.text() 会返回 HTML ⇒ 断言（"读数 == 0.350"）
    与「取值/复制」全都变了 ⇒ 这里覆写 text() 返回纯文本那份 ⇒ **既有调用点
    零改动**。
    """

    def __init__(self, parent=None):
        QLabel.__init__(self, parent)
        self.setTextFormat(Qt.RichText)
        self._plain = ""

    def set_plain(self, html, plain):
        """设富文本内容，并记住纯文本那份。"""
        self._plain = "" if plain is None else str(plain)
        QLabel.setText(self, html)

    def text(self):
        """**纯文本**内容（不是 HTML）。"""
        return self._plain

    def html(self):
        """内部那段**富文本**（回归锁用来核字号/同排版）。"""
        return QLabel.text(self)


# ============================================================================
#                              卡片容器
# ============================================================================

#: 卡片标题样式（`Card` 用它；页面要把标题放进自己的网格时也用它 ——
#: 例如自动模式卡让**表盘跨占标题行**，标题不能再由 Card 在外层布局占一行）。
CARD_TITLE_QSS = ("QLabel { color: palette(link); font-weight: bold; font-size: 19px;"
                 " background: transparent; }")


class Card(QFrame):
    """白底软描边卡片（C 端 HsfCard 同款）。

    用法：`card = Card("变频器状态")`，内容塞进 `card.body` 布局。
    """

    def __init__(self, title="", parent=None):
        QFrame.__init__(self, parent)
        self.setObjectName("HsfCard")
        self.setStyleSheet(theme.card_qss())
        self._lay = QVBoxLayout(self)
        # [密度 2026-11-12 收紧] 1366x768@1.5x 下首页 5 块内容放不下
        # （实测内容 823px vs 视口 480px），卡内边距/行距是每卡都交的
        # "税"，收 8px×10 卡就是一行的高度。宽度方向留 12（触屏不挤）。
        self._lay.setContentsMargins(12, 5, 12, 7)
        self._lay.setSpacing(1)
        self.title_label = None
        if title:
            self.title_label = QLabel(title)
            # [19px 2026-11-12] 21→19：1366x768@1.5x 一屏放下首页的密度
            # 收口之一（卡标题与卡内正文层级仍可辨）。
            self.title_label.setStyleSheet(CARD_TITLE_QSS)
            self._lay.addWidget(self.title_label)
        #: 内容区（调用方自行往里加控件）。
        self.body = QVBoxLayout()
        self.body.setSpacing(6)
        self._lay.addLayout(self.body)

    def add(self, widget):
        self.body.addWidget(widget)
        return widget

    def set_corner_widget(self, w):
        """右上角**悬浮**小件（不占布局高度；resizeEvent 贴右上角）。

        [2026-12-09 搅拌泵卡叶轮] 叶轮要放标题行右侧的空白区（用户红框
        位）。放进布局会把卡撑高 ~20px——首页一屏余量只有几 px，顶出去
        就是布局事故 ⇒ 悬浮定位：parent=卡片、resize 时贴右上角
        （避开圆角/边框 10px）。**调用方负责置零/置值**（叶轮的 set_rpm
        等与卡片无关）。
        """
        self._corner = w
        w.setParent(self)
        w.raise_()
        self._place_corner()

    def _place_corner(self):
        w = getattr(self, "_corner", None)
        if w is None:
            return
        w.move(max(10, self.width() - w.width() - 10), 4)

    def resizeEvent(self, event):
        QFrame.resizeEvent(self, event)
        self._place_corner()

    def add_bottom_stretch(self):
        """把卡内多余高度沉到底部（短卡与高卡同排时标题/内容顶对齐）。

        [2026-11-22 实锅] 首页同一排的卡被布局拉成等高；矮卡（流量计/
        电动球阀）的 QVBoxLayout 会把多出来的高度**均摊到标题与正文之间**
        ⇒ 标题比同排高卡低一截、正文上方多出一整行空白（用户截图
        「文字位置不对，上面空了一行」）。在卡的根布局末尾加 stretch，
        多余高度全部沉底 ⇒ 标题/正文一律贴顶。
        """
        self._lay.addStretch(1)


class TouchSlider(QSlider):
    """触摸友好的横向滑块：**按哪里就跳到哪里**。

    [为什么需要这个子类] Qt 的 QSlider 默认只有在**手柄**（或轨道）上按下
    才开始拖动；按在控件上下方的空白区（控件 56px 高、轨道只有 10px）时
    事件被忽略，用户看到的是"按上去没反应"。现场反馈原话：「触摸范围感觉
    有点小，滑块可以大点，有时候按上去没反应」。

    处理方式：按下时若落点不在手柄上，直接按落点换算成值并跳过去（等价
    Android/iOS 滑块的"点轨道即跳"），然后照常进入拖动。这样整个控件的
    **矩形内任意位置**都能起拖，命中率与触摸面积一致。

    [为什么不重写 hitButton] `hitButton()` 只决定"这次按下算不算"，返回
    True 后 Qt 仍按原生逻辑（点到哪就跳到哪）处理 —— 但原生 `mousePressEvent`
    会自行再判一次位置来决定是否 setSliderDown，行为在不同 Qt 版本上不一致。
    直接重写 `mousePressEvent` 最可控：自己算值 + 自己置 down。

    [共用出处 2026-12-02] 原是 pages_monitor.VfdPage 的私有类 `_TouchSlider`
    （拖动调速条）；智能执行器页（pages_valve）也要同款"按哪跳哪"的
    0..100 开度滑块 ⇒ 上移到 widgets 共用，pages_monitor 以
    ``TouchSlider as _TouchSlider`` 沿用旧名，行为逐字节不变。
    """

    def mousePressEvent(self, event):
        if event.button() != Qt.LeftButton:
            QSlider.mousePressEvent(self, event)
            return
        # 先让 Qt 走它自己的判定：命中手柄时行为完全不变（拖动体验一致）。
        if self._hit_handle(event.pos()):
            QSlider.mousePressEvent(self, event)
            return
        # 未命中手柄 ⇒ 按落点跳值，再进入拖动（对齐"点轨道即跳"）。
        self._jump_to(event.x())
        self.setSliderDown(True)
        event.accept()

    def mouseMoveEvent(self, event):
        # 已经在拖动中：交给基类按位置更新值（与原生拖动手感一致）。
        QSlider.mouseMoveEvent(self, event)

    def _handle_half_width(self):
        """手柄半宽（像素）。QSS 里手柄 34px 宽，取一半做命中判定。"""
        return 17

    def _hit_handle(self, pos):
        """落点是否在手柄的**触摸友好**范围内（左右各放宽半个手柄）。"""
        span = self.maximum() - self.minimum()
        if span <= 0:
            return False
        opt = QStyleOptionSlider()
        self.initStyleOption(opt)
        groove = self.style().subControlRect(
            QStyle.CC_Slider, opt, QStyle.SC_SliderGroove, self)
        handle = self.style().subControlRect(
            QStyle.CC_Slider, opt, QStyle.SC_SliderHandle, self)
        # 手柄矩形已被 QSS 撑到 34x34；再放宽到整个控件高度以便好按。
        left = handle.center().x() - self._handle_half_width()
        right = handle.center().x() + self._handle_half_width()
        # 纵向放宽：整个控件高度都算命中（触摸屏上手指不会精确落在手柄里）
        return left <= pos.x() <= right and 0 <= pos.y() <= self.height()

    def _jump_to(self, x):
        """把值设到 x 对应的刻度（按槽位线性换算）。"""
        opt = QStyleOptionSlider()
        self.initStyleOption(opt)
        groove = self.style().subControlRect(
            QStyle.CC_Slider, opt, QStyle.SC_SliderGroove, self)
        span = self.maximum() - self.minimum()
        if groove.width() <= 0 or span <= 0:
            return
        # groove 两端各缩进半个手柄，Qt 原生也是这个口径（否则两端取不到极值）
        half = self._handle_half_width()
        usable = max(1, groove.width() - 2 * half)
        ratio = (x - (groove.x() + half)) / float(usable)
        ratio = max(0.0, min(1.0, ratio))
        self.setValue(int(round(self.minimum() + ratio * span)))


class StatBlock(QWidget):
    """数值块：上方灰色标题 + 下方大字号读数 + 可选单位。

    C 端 HsfDataBar 的口径：监视页成排的「标签 + 值」格子。

    [2026-11-14 用户定案「数字有点小，而且跟单位不在同一行同一大小」]
    数值与单位**合成一个富文本标签**（不再是一个标签 + 一个标签）：
        · 同一行、同一基线由**排版本身**保证（两个独立 QLabel 即使都
          AlignBottom，字号不同 ⇒ 文字基线仍错位：截图里 25.00 与 Hz 一个
          下沉一个上浮）；
        · 单位字号**缺省与数值同大**（原来单位写死 22px ⇒ 比多数数值
          16~18px 还大 ⇒ 数值显得更小）；需要"数值大、单位收小"的卡片
          （浊度仪两列并排）可显式给 `unit_size`。
    """

    def __init__(self, caption, unit="", value="--", color=None,
                 value_size=20, unit_size=None, parent=None):
        QWidget.__init__(self, parent)
        lay = QVBoxLayout(self)
        # [竖向边距 2→0 2026-11-12] 首页一屏塞下全部卡片的密度收口之一
        # （StatBlock 之间的呼吸由卡片 body spacing 提供，不再逐块加边距）。
        lay.setContentsMargins(0, 0, 0, 0)
        lay.setSpacing(2)
        self._value_size = value_size  # [2026-11-13 记档] 变色重写时保留原字号。
        # [单位独立字号 2026-11-24 用户「浊度仪卡片数字还可以再大点，有很多
        # 空白」] 缺省 None = 与数值同字号（既有所有卡片逐位不变）；给了值
        # 就**固定**该字号（数值自动缩放时单位不跟着涨 —— 浊度卡两列并排，
        # "3.52" 放大后不能再让 " NTU" 一起占宽）。set_value/set_suffix/
        # set_value_colored 重拼富文本都从这两个字段取值 ⇒ 不会丢。
        self._unit_size = (None if unit_size is None else int(unit_size))
        self._unit_text = unit
        self._color = color
        self._plain = str(value)     # 纯文本副本（富文本里读不出原值）
        self._caption = QLabel(caption)
        self._caption.setStyleSheet(theme.caption_label_qss())
        lay.addWidget(self._caption)
        row = QHBoxLayout()
        row.setSpacing(3)
        self._value = RichLabel()
        # [富文本] 数值 + 单位合成一个标签 ⇒ 同行同基线（见类注释）。
        # RichLabel.text() 仍返回**纯文本** ⇒ 既有断言/取值零改动。
        self._value.setAlignment(Qt.AlignLeft | Qt.AlignBottom)
        # [QSS 也留一份颜色/字号] 富文本负责渲染；QSS 保留一份 ⇒ 外部
        # （回归锁读 styleSheet() 看颜色）仍拿得到"当前是红还是黑"。
        self._value.setStyleSheet(theme.value_label_qss(color, value_size))
        self._value.set_plain(self._rich(value, color), value)
        row.addWidget(self._value)
        row.addStretch(1)
        lay.addLayout(row)

    # ---- 数值 + 单位的富文本 ----
    def _rich(self, value, color=None):
        """数值 + 单位拼成一段富文本（单位缺省与数值**同字号**）。

        同时把**纯文本**记到 `_plain`（富文本里读不出原值 ⇒ 回归锁/诊断
        要用纯文本那份）。

        [单位字号 2026-11-24] 单位用 `unit_size or value_size`：构造时没给
        `unit_size` ⇒ 与数值同字号（既有口径）；给了 ⇒ 单位固定该字号，
        数值自动缩放/变色改字号时单位**不跟着变**（RichLabel 每次整段重写，
        故两处 span 都必须从这里取字号，不能只在构造时拼一次）。
        """
        self._plain = str(value)
        val = _escape(self._plain)
        unit = _escape(str(self._unit_text or ""))
        size = int(self._value_size)
        usize = int(self._unit_size or size)
        if not unit:
            return val
        # [单位同字号 2026-11-14] 用户口径「跟单位…同一大小」⇒ 单位与数值
        # 同字号、同基线；单位用次要色（不抢数值的视觉重心）。
        # [font-weight:normal 显式钉] 数值标签的 QSS 写着 font-weight:bold
        # ⇒ 富文本的**默认字体**是粗体 ⇒ 不显式钉住的话单位会继承粗体
        # （数值更粗 ⇒ 单位看着更小）⇒ 这里显式写 normal。
        return ("<span style=\"font-size:%dpx;font-weight:bold;color:%s;\">%s</span>"
                "<span style=\"font-size:%dpx;font-weight:normal;color:%s;\">&nbsp;%s</span>"
                % (size, color or theme.text_color(), val,
                   usize, theme.text_dim_color(), unit))

    def set_value(self, text, color=None):
        self._color = color
        if color is not None:
            self._value.setStyleSheet(
                theme.value_label_qss(color, self._value_size))
        self._value.set_plain(self._rich(text, color), text)

    def set_value_colored(self, text, color, size):
        """带颜色地写值，**保留传入的字号**。

        [为什么要单独一个口] set_value(text, color) 不带字号 ⇒ 数值要随状态
        变色（如浊度超阈值标红）时若走 set_value，字号会停在构造时的
        value_size、与同卡其它读数不一致。这里按传入 size 重写。
        """
        self._value_size = int(size)
        self._color = color
        self._value.setStyleSheet(theme.value_label_qss(color, size))
        self._value.set_plain(self._rich(text, color), text)

    def set_caption(self, text):
        """改标题文字（服务端下发的仪器名/通道名等）。"""
        self._caption.setText(str(text))

    def set_suffix(self, unit):
        """改单位（与服务值在同一个标签里 ⇒ 重新拼富文本）。"""
        self._unit_text = unit
        self._value.set_plain(self._rich(self._plain, self._color),
                              self._plain)

    def unit_text(self):
        """当前单位文本（单位已并入数值标签 ⇒ 没有独立的单位标签了）。"""
        return self._unit_text

    def plain_text(self):
        """**纯文本**的当前数值（给回归锁/诊断用；富文本里读不到）。"""
        return self._plain


class InlineStat(QWidget):
    """**一行式**数值块：标签 + 读数 + 单位同行（2026-11-23 用户口径
    「压差 数值 单位写在一行，另外两个压力一样的布局分别两行，总共三行」）。

    [与 StatBlock 的关系] StatBlock 是"标签在上、读数在下"的两行块（看板
    卡既有多数用它）；本类只换排布，视觉口径（数值粗体、单位同字号次要色、
    富文本同基线）逐项沿用 ⇒ 三行压力读数看起来是同一套排版。
    """

    def __init__(self, caption, unit="", value="--", color=None,
                 value_size=20, parent=None):
        QWidget.__init__(self, parent)
        lay = QHBoxLayout(self)
        lay.setContentsMargins(0, 0, 0, 0)
        lay.setSpacing(10)
        self._value_size = int(value_size)
        self._unit_text = str(unit or "")
        self._color = color
        self._plain = str(value)
        self._caption = QLabel(caption)
        self._apply_caption_size()
        self._caption.setAlignment(Qt.AlignLeft | Qt.AlignBottom)
        self._value = RichLabel()
        self._value.setAlignment(Qt.AlignLeft | Qt.AlignBottom)
        self._value.setStyleSheet(theme.value_label_qss(color,
                                                       self._value_size))
        self._value.set_plain(self._rich(value, color), value)
        lay.addWidget(self._caption, 0, Qt.AlignBottom)
        lay.addWidget(self._value, 0, Qt.AlignBottom)
        lay.addStretch(1)

    def _apply_caption_size(self):
        """标签字号 = 数值字号 × 0.72（用户「压差/压力1/压力2 这几个字也
        能同步大点」）：数值放大（含自动缩放）时标签跟着放大，三行节奏一致。"""
        self._caption_px = max(theme.font_px(12),
                               int(round(self._value_size * 0.72)))
        self._caption.setStyleSheet(
            "QLabel { color: palette(mid); font-size: %dpx; "
            "background: transparent; }" % self._caption_px)

    def _rich(self, value, color=None):
        """数值 + 单位拼成一段富文本（单位与数值同字号，StatBlock 同款）。"""
        self._plain = str(value)
        val = _escape(self._plain)
        unit = _escape(self._unit_text)
        size = int(self._value_size)
        if not unit:
            return ('<span style="font-size:%dpx;font-weight:bold;color:%s;">'
                    '%s</span>' % (size, color or theme.text_color(), val))
        return ('<span style="font-size:%dpx;font-weight:bold;color:%s;">%s</span>'
                '<span style="font-size:%dpx;font-weight:normal;color:%s;">'
                '&nbsp;%s</span>'
                % (size, color or theme.text_color(), val,
                   size, theme.text_dim_color(), unit))

    def set_value(self, text, unit=None, color=None):
        if unit is not None:
            self._unit_text = str(unit)
        self._color = color
        if color is not None:
            self._value.setStyleSheet(
                theme.value_label_qss(color, self._value_size))
        self._value.set_plain(self._rich(text, color), text)

    def set_value_colored(self, text, color, size):
        """带颜色/字号写值（自动缩放与状态变色共用）。"""
        self._value_size = int(size)
        self._color = color
        self._apply_caption_size()
        self._value.setStyleSheet(theme.value_label_qss(color, size))
        self._value.set_plain(self._rich(text, color), text)

    def set_caption(self, text):
        self._caption.setText(str(text))

    def set_caption_min_width(self, px):
        """标签列定宽（多行 InlineStat 的数值对齐用）。"""
        self._caption.setMinimumWidth(int(px))

    def set_suffix(self, unit):
        self._unit_text = str(unit or "")
        self._value.set_plain(self._rich(self._plain, self._color),
                              self._plain)

    def unit_text(self):
        return self._unit_text

    def plain_text(self):
        return self._plain


class MarqueeLabel(QLabel):
    """**单行滚动文字**（超宽时横向循环滚动，不撑宽父布局）。

    [2026-11-24 用户口径「可以把黄色提示做成滚动文字」] 压差卡的黄色
    说明行可能很长（三路同时越限时「压差：…；压力1：…；压力2：…」），
    QLabel 的 minimumSizeHint = 整段文字宽 ⇒ 会把「压力及压差」卡的最小
    宽度顶到 500~700px，整排超宽 → 主界面出现横向滚动条。
    本类把 sizeHint/minimumSizeHint 的宽度压到 0（高度保留一行），文字
    超宽时用定时器滚动显示；不超宽时静止显示（与普通标签同观感）。
    """

    def __init__(self, parent=None):
        QLabel.__init__(self, parent)
        self._full = ""
        self._offset = 0.0
        self._gap = 60.0
        self.setWordWrap(False)
        self.setSizePolicy(QSizePolicy.Ignored, QSizePolicy.Fixed)
        self._timer = QTimer(self)
        self._timer.setInterval(50)
        self._timer.timeout.connect(self._tick)

    # ---- 宽度不参与布局最小宽 ----
    def sizeHint(self):
        base = QLabel.sizeHint(self)
        return QSize(0, base.height())

    def minimumSizeHint(self):
        base = QLabel.minimumSizeHint(self)
        return QSize(0, base.height())

    # ---- 文本 ----
    def setText(self, text):
        self._full = "" if text is None else str(text)
        self._offset = 0.0
        self._sync()
        self.update()

    def text(self):
        return self._full

    def _text_w(self):
        return self.fontMetrics().horizontalAdvance(self._full)

    def _sync(self):
        need = self.isVisible() and self._text_w() > self.width() + 2
        if need and not self._timer.isActive():
            self._timer.start()
        elif not need and self._timer.isActive():
            self._timer.stop()
            self._offset = 0.0

    def _tick(self):
        if not self.isVisible() or self._text_w() <= self.width() + 2:
            self._timer.stop()
            self._offset = 0.0
            self.update()
            return
        self._offset += 2.0
        if self._offset >= self._text_w() + self._gap:
            self._offset = 0.0
        self.update()

    # ---- 事件 ----
    def resizeEvent(self, ev):
        QLabel.resizeEvent(self, ev)
        self._sync()

    def showEvent(self, ev):
        QLabel.showEvent(self, ev)
        self._sync()

    def hideEvent(self, ev):
        QLabel.hideEvent(self, ev)
        self._timer.stop()
        self._offset = 0.0

    def paintEvent(self, _ev):
        if not self._full:
            return
        p = QPainter(self)
        p.setClipRect(self.rect())
        p.setPen(QPen(self.palette().color(QPalette.WindowText)))
        fm = self.fontMetrics()
        y = (self.height() + fm.ascent() - fm.descent()) // 2
        p.drawText(int(round(-self._offset)), y, self._full)
        if self._timer.isActive():
            p.drawText(int(round(self._text_w() + self._gap - self._offset)),
                       y, self._full)
        p.end()


class RemainDial(QWidget):
    """剩余时间**表盘**（自动模式卡；2026-11-12 用户定案「要有表盘，
    文字也要」）。

    画法：270° 缺口圆环（缺口朝下，像仪表）+ 中央读数（上方小字
    「剩余/已运行」，下方倒计时——**中间已有数字，旁边不再重复时间**）。
      · total > 0（反洗/顺洗/产水定时兜底）：环 = **剩余/总时长**（满环 =
        刚起步，随时间递减，像"燃油表"）；中央显示**剩余** mm:ss；最后
        一分钟转橙、归零转红。
        [为什么不是"已过/总"填满] 填满式在阶段初期几乎是一圈空环 + 一小
        段圆弧，看上去像加载转圈/没画完（模拟运行截图实见）；剩余式"满
        环 → 逐步消耗"才是仪表该有的读法。
      · total = 0（产水按压差切换 / 单模式启动）：没有总时长可画进度
        ⇒ 只画灰环，中央显示**已运行** mm:ss（不编造倒计时）。
      · elapsed < 0（没在自动运行）：灰环 + 「--」。

    [为什么不在这里画文字说明] 「剩余 8分42秒 / 反洗 10 分钟」由页面放在
    表盘旁边（用户口径「文字也要」）；表盘只负责"一眼的量感"，
    两个元素各自能独立隐藏/置灰。

    [尺寸为什么要 setFixedSize] 表盘是圆形，交给布局拉伸会变成椭圆；
    直径走 theme.font_px ⇒ 跟着界面缩放走（板端 1.5 不显小）。
    """

    #: 表盘直径基准（font_px 输入；1.5 缩放下 ≈ 132px）。
    #: [2026-11-12 用户定案「表盘大点」·三调] 44→58→72→**88**：72（≈108px）
    #: 时用户仍指出「表盘上面还有空间，不能跨到『自动模式』那行吗」——
    #: 表盘改成跨占标题行后这 132px 用的是原本空着的竖向空白，卡片反而
    #: 比 108px 版本略矮。
    DIAL_PX = 88

    #: 圆环缺口（度）：从 225° 起顺时针画 270°，缺口在正下方。
    ARC_START_DEG = 225
    ARC_SPAN_DEG = 270

    def __init__(self, parent=None):
        QWidget.__init__(self, parent)
        self._elapsed_ms = -1
        self._total_ms = 0
        #: 环颜色（hex；测试/调用方可读到当前状态色）。
        self._color = theme.CLR_OFFLINE
        #: 中央小字（「剩余」/「已运行」/空）。
        self._caption = ""
        side = theme.font_px(self.DIAL_PX, minimum=24)
        self.setFixedSize(side, side)
        self.setSizePolicy(QSizePolicy.Fixed, QSizePolicy.Fixed)
        self.setToolTip("当前自动模式阶段的剩余时间（服务端计时）")

    # ---- 数据 ----
    def set_state(self, elapsed_ms, total_ms):
        """落一次状态；同值早退（每秒刷新不白重绘）。"""
        elapsed_ms = -1 if elapsed_ms is None else int(elapsed_ms)
        total_ms = max(0, int(total_ms or 0))
        if (elapsed_ms == self._elapsed_ms
                and total_ms == self._total_ms):
            return
        self._elapsed_ms = elapsed_ms
        self._total_ms = total_ms
        # [tooltip 只在数据变时写] 放进 paintEvent 会在每次重绘时改属性
        # （无意义的属性变更 + 触发工具提示系统）。
        remain = self.remain_ms()
        if elapsed_ms < 0:
            tip = "不在自动运行"
            self._caption = ""
            self._color = theme.CLR_OFFLINE
        elif remain is None:
            tip = "已运行 %s（本阶段无定时）" % self.fmt_ms(elapsed_ms)
            self._caption = "已运行"
            self._color = self._info_color()
        else:
            tip = "剩余 %s（本阶段共 %s）" % (self.fmt_ms(remain),
                                          self.fmt_ms(total_ms))
            self._caption = "剩余"
            if remain > 60000:
                self._color = self._info_color()
            elif remain > 0:
                self._color = theme.CLR_WARN
            else:
                self._color = theme.CLR_FAULT
        if self.toolTip() != tip:
            self.setToolTip(tip)
        self.update()

    # ---- 状态读口（回归锁用，不靠截图像素）----
    @staticmethod
    def _info_color():
        """剩余 >60s 的信息蓝（亮=CLR_INFO；深套跟随 C 端 HOME_CLR_INFO）。"""
        if theme.is_dark_skin():
            return theme.DIAL_INFO_DARK
        return theme.CLR_INFO

    def caption(self):
        """中央小字（「剩余」/「已运行」/空）。"""
        return self._caption

    def color_hex(self):
        """当前环色（theme.CLR_*）。"""
        return self._color

    def elapsed_ms(self):
        """已运行毫秒（-1 = 不在运行/没有阶段）。"""
        return self._elapsed_ms

    def remain_ms(self):
        """剩余毫秒（None = 不可知）。"""
        if self._elapsed_ms < 0 or self._total_ms <= 0:
            return None
        return max(0, self._total_ms - self._elapsed_ms)

    def is_running(self):
        return self._elapsed_ms >= 0

    @staticmethod
    def fmt_ms(ms):
        """时长 → 「mm:ss」/「H:mm」（表盘中央，短、定宽好读；≥1h 只显示时:分，避免压边框）。"""
        secs = max(0, int(ms or 0) // 1000)
        hours, rem = divmod(secs, 3600)
        minutes, seconds = divmod(rem, 60)
        if hours:
            return "%d:%02d" % (hours, minutes)
        return "%02d:%02d" % (minutes, seconds)

    # ---- 绘制 ----
    def paintEvent(self, _event):
        side = min(self.width(), self.height())
        if side <= 0:
            return
        pad = max(3.0, side * 0.09)
        ring_w = max(3.0, side * 0.09)
        rect = QRectF(pad, pad, side - 2 * pad, side - 2 * pad)
        p = QPainter(self)
        p.setRenderHint(QPainter.Antialiasing, True)
        colors = theme.dial_colors()

        # ---- 底盘整圆（2026-11-13·对齐 C 端）---- C 端 HsfHomePage 先画
        # 主题白/深盘整圆再叠 270° 环 ⇒ 缺口与环内透**盘面色**；Python 原先
        # 无底盘（透卡片底色），两端分叉。半径=环外接圆（rect 半径 + 半带宽），
        # 与 C hsfHomeDialRenderStatic 的 disc=bandOuter 同口径。
        p.setPen(Qt.NoPen)
        p.setBrush(QColor(colors["disc"]))
        p.drawEllipse(rect.adjusted(-ring_w / 2.0, -ring_w / 2.0,
                                    ring_w / 2.0, ring_w / 2.0))

        track = QPen(QColor(colors["track"]), ring_w)
        track.setCapStyle(Qt.RoundCap)
        p.setPen(track)
        p.drawArc(rect, self.ARC_START_DEG * 16, -self.ARC_SPAN_DEG * 16)

        total = self._total_ms
        elapsed = self._elapsed_ms
        remain = self.remain_ms()
        color = QColor(self._color)
        big_text = "--"
        if elapsed >= 0 and total > 0:
            frac = min(1.0, max(0.0, float(remain) / float(total)))
            arc = QPen(color, ring_w)
            arc.setCapStyle(Qt.RoundCap)
            p.setPen(arc)
            p.drawArc(rect, self.ARC_START_DEG * 16,
                      int(-self.ARC_SPAN_DEG * 16 * frac))
            big_text = self.fmt_ms(remain)
        elif elapsed >= 0:
            # 无定时（产水按压差切换）：只有"已运行"是事实。
            big_text = self.fmt_ms(elapsed)

        # ---- 中央两行：小字 + 读数（色走 theme 令牌，亮/深一套源）----
        if self._caption:
            cap = QFont(self.font())
            cap.setPixelSize(max(9, int(side * 0.125)))
            p.setFont(cap)
            p.setPen(QPen(QColor(colors["caption"])))
            p.drawText(QRectF(0, side * 0.235, side, side * 0.20),
                       Qt.AlignCenter, self._caption)
        font = QFont(self.font())
        # [0.24] 数字落在内圈里（圆环内径 ≈ side*0.66，"H:mm:ss" 最长）。
        font.setPixelSize(max(10, int(side * 0.24)))
        font.setBold(True)
        p.setFont(font)
        p.setPen(QPen(QColor(colors["text"]) if elapsed >= 0
                      else QColor(theme.CLR_OFFLINE)))
        p.drawText(QRectF(0, side * 0.40, side, side * 0.34),
                   Qt.AlignCenter, big_text)
        p.end()


class PumpImpeller(QWidget):
    """进水泵叶轮位图动画（2026-12-09 用户「删掉『输出点（无反馈）』这几个
    字，换成位图动画，形象显示水泵在转与不转」）。

    · run  = 输出点通 ⇒ 绿色叶轮旋转（QTimer 100ms 一拍 30°，1.2s 一圈）；
    · stop = 输出点断 ⇒ 灰色叶轮静止；
    · na   = 无数据   ⇒ 浅灰叶轮静止。

    [位图] 底图用 QPainter 预画一次（泵壳圆环 + 3 片三角桨叶 + 白轴心，2x
    分辨率抗旋转模糊），paintEvent 按 _angle 旋转贴图——状态/主题代数
    不变就不重画底图，稳态零分配。定时器只在 run 且可见时跑
    （hideEvent 停表）⇒ 隐藏页零开销。
    """

    SIZE = 20

    def __init__(self, parent=None, size=None, style="paddle"):
        QWidget.__init__(self, parent)
        # [尺寸可配 2026-12-09] 加药搅拌泵行字号大一档（22）⇒ 叶轮 24px
        # 与行高节奏一致；缺省仍是 20（浊度仪卡泵行）。
        self.SIZE = int(size or self.SIZE)
        # [样式 2026-12-09 用户「就改那两个，进水泵还是原来的吧，画的不
        #  够像」] paddle = 3 片后掠三角桨叶（搅拌泵卡角标/加药卡大叶轮，
        # 像真搅拌桨）；fan = 原 6 片扇形（进水泵保留不动）。
        self._style = style if style in ("paddle", "fan") else "paddle"
        self._state = "na"
        self._angle = 0
        self._deg = 30                     # 每拍转角（set_rpm 按转速写）
        self._base = None
        self._base_key = None
        self.setFixedSize(self.SIZE, self.SIZE)
        self._timer = QTimer(self)
        self._timer.setInterval(100)
        self._timer.timeout.connect(self._tick)

    # ---- 对外 ----
    def set_rpm(self, rpm, rated=1440, reverse=False):
        """按**实际转速**驱动旋转（2026-12-09 用户「转速越快转的越快」）。

        rpm<=0 ⇒ 静止（灰，stop 态）；rpm>0 ⇒ 绿转，每拍转角 =
        clamp(rpm/rated × 45°, 1°, 45°)——额定 1440rpm ≈ 750°/s（约 2
        圈/s，肉眼可辨的"高速"），低速时慢爬不闪烁。定时器节拍不变
        （100ms），只变每拍角度 ⇒ 改转速不重启定时器。
        [方向跟随 2026-12-09 用户「旋转方向没跟随」] reverse=True（变频器
        反转运行/反转点动）⇒ 每拍角度取负 = **逆时针**，与正转可辨。
        """
        rpm = max(0.0, float(rpm or 0))
        sign = -1 if reverse else 1
        if rpm <= 0:
            self._deg = 30
            self.set_state("stop")
            return
        mag = max(1, min(45,
                         int(round(rpm / float(rated or 1440) * 45))))
        self._deg = sign * mag
        self.set_state("run")

    def set_state(self, state):
        state = state if state in ("run", "stop", "na") else "na"
        if state == self._state:
            return
        self._state = state
        if state == "run" and self.isVisible():
            self._timer.start()
        else:
            self._timer.stop()
        self.update()

    def state(self):
        return self._state

    def showEvent(self, event):
        QWidget.showEvent(self, event)
        if self._state == "run":
            self._timer.start()

    def hideEvent(self, event):
        QWidget.hideEvent(self, event)
        self._timer.stop()

    def _tick(self):
        self._angle = (self._angle + self._deg) % 360
        self.update()

    # ---- 绘制 ----
    def _base_pixmap(self):
        gen = theme.generation()
        key = (self._state, self._style, gen)
        if self._base_key == key and self._base is not None:
            return self._base
        color = {"run": theme.CLR_OK, "stop": theme.CLR_OFFLINE,
                 "na": "#C3CAD2"}.get(self._state, theme.CLR_OFFLINE)
        s = self.SIZE * 2                       # 2x 抗旋转模糊
        px = QPixmap(s, s)
        px.fill(Qt.transparent)
        p = QPainter(px)
        p.setRenderHint(QPainter.Antialiasing)
        c = QColor(color)
        ring = QColor(c)
        ring.setAlpha(110)
        # 泵壳：外圈细环（半透明，让"壳"退到叶轮后面）
        p.setPen(QPen(ring, 2))
        p.setBrush(Qt.NoBrush)
        p.drawEllipse(3, 3, s - 6, s - 6)
        from math import cos, sin, radians
        cx = s / 2.0
        cy = s / 2.0
        r_out = s / 2.0 - 5.0

        def _pt(r, deg):
            rad = radians(deg - 90)
            return QPointF(cx + r * cos(rad), cy + r * sin(rad))

        p.setPen(Qt.NoPen)
        p.setBrush(c)
        if self._style == "fan":
            # [fan 2026-12-09] 进水泵保留原样：6 片带缺口扇形。
            rect = QRectF(cx - r_out, cy - r_out, r_out * 2, r_out * 2)
            for i in range(6):
                p.drawPie(rect, (i * 60 + 8) * 16, 44 * 16)
        else:
            # [paddle 2026-12-09] 3 片**后掠三角桨叶**：叶根在毂、前缘
            # 曲线后掠到外缘圆头（arcTo 圆头桨叶尖），后缘曲线回根——
            # 像真搅拌桨，不像辐射标。120° 一片，白轴心盖叶根。
            r_hub = s * 0.09
            for i in range(3):
                base = i * 120
                # 后掠泪滴叶形：叶根 → 前缘曲线 → 外缘圆头 → 后缘回根
                path = QPainterPath()
                path.moveTo(_pt(r_hub, base - 4))
                path.quadTo(_pt(r_out * 0.66, base - 24),
                            _pt(r_out * 0.97, base - 8))
                # [外缘圆头] 用 quad 贴外缘半径近似圆弧（arcTo 的角度系与
                # _pt 极坐标不一致，会自交成实心盘）。
                path.quadTo(_pt(r_out * 1.0, base),
                            _pt(r_out * 0.97, base + 8))
                path.quadTo(_pt(r_out * 0.60, base + 26),
                            _pt(r_hub, base + 14))
                path.closeSubpath()
                p.drawPath(path)
        p.setBrush(QColor("#FFFFFF"))
        p.setBrush(QColor("#FFFFFF"))
        p.drawEllipse(s // 2 - 3, s // 2 - 3, 6, 6)
        p.end()
        self._base = px
        self._base_key = key
        return px

    def paintEvent(self, event):
        p = QPainter(self)
        p.setRenderHint(QPainter.SmoothPixmapTransform)
        base = self._base_pixmap()
        p.translate(self.width() / 2.0, self.height() / 2.0)
        p.rotate(self._angle)
        # [PyQt5 无 QRectF 重载] QRect 目标 + 整图：40px 底图缩进 20px 目标
        # （QRect 重载自带缩放；SmoothPixmapTransform 保证旋转不糊）。
        half = self.SIZE // 2
        p.drawPixmap(QRect(-half, -half, self.SIZE, self.SIZE), base)
        p.end()


class PanelButtonBmp(QWidget):
    """按钮组**带灯按钮设备**位图（2026-12-09 用户「启动和启动灯是一个设备，把那个设备画出来。启动绿色，停止红色，复位蓝色」）。

    · 面色 = 设备色（启动绿 / 停止红 / 复位蓝 / 急停红蘑菇）；
    · lit=True  ⇒ 灯亮：全亮面 + 同色光晕外环 + 左上高光点；
    · lit=False ⇒ 面色暗一档（未点亮的按钮面仍是设备色，不变灰）；
    · pressed=True ⇒ 面收小 + 加深 + 顶部内阴影（按下凹陷）；
    · color=None ⇒ 无数据（浅灰面）。
    急停 = **黄色底座 + 红色蘑菇帽**（mushroom=True）：帽恒红（不暗
    不灭），pressed=帽按下（变深变小 + 底座投影）——工业急停的标志形象。
    位图按 (color, pressed, lit, vivid, mushroom, 主题代数) 预画缓存。
    """

    SIZE = 44

    def __init__(self, parent=None, size=None):
        QWidget.__init__(self, parent)
        self.SIZE = int(size or self.SIZE)
        self._color = None
        self._pressed = False
        self._lit = False
        self._vivid = False
        self._mushroom = False
        self._base = None
        self._base_key = None
        self.setFixedSize(self.SIZE, self.SIZE)

    # ---- 对外 ----
    def set_device(self, color, pressed=False, lit=False, vivid=False,
                   mushroom=False):
        color = str(color) if color else None
        pressed = bool(pressed)
        lit = bool(lit) and not vivid
        vivid = bool(vivid)
        mushroom = bool(mushroom)
        key = (color, pressed, lit, vivid, mushroom)
        if key == (self._color, self._pressed, self._lit, self._vivid,
                   self._mushroom):
            return
        self._color = color
        self._pressed = pressed
        self._lit = lit
        self._vivid = vivid
        self._mushroom = mushroom
        self.update()

    def device_state(self):
        """(color, pressed, lit)——回归断言用。"""
        return self._color, self._pressed, self._lit

    # ---- 绘制 ----
    def _face_color(self):
        if self._color is None:
            return QColor("#D5DAE0")       # 无数据：浅灰面
        if self._mushroom:
            return QColor("#8E1B1B") if self._pressed else QColor("#C62828")
        c = QColor(self._color)
        if self._lit:
            return c                      # 灯亮：全亮面色
        # [亮灭对比 2026-12-11] 未亮 55%→45%（与网页统一）：配合按钮专用
        # 亮色（Material 500 档），亮/灭一眼可辨；早先全局深绿两档都暗。
        return QColor(int(c.red() * 45 / 100), int(c.green() * 45 / 100),
                      int(c.blue() * 45 / 100))  # 未亮：暗一档（设备色）

    def _base_pixmap(self):
        gen = theme.generation()
        key = (self._color, self._pressed, self._lit, self._vivid,
               self._mushroom, gen)
        if self._base_key == key and self._base is not None:
            return self._base
        s = self.SIZE * 2                  # 2x 抗缩放模糊
        px = QPixmap(s, s)
        px.fill(Qt.transparent)
        p = QPainter(px)
        p.setRenderHint(QPainter.Antialiasing)
        face = self._face_color()
        lit = self._lit and self._color is not None
        pressed = self._pressed
        if self._mushroom:
            # 黄色底座盘（安全黄）+ 红色蘑菇帽——工业急停的标志形象。
            p.setPen(QPen(QColor("#C89A04"), 2))
            p.setBrush(QColor("#F2B705"))
            p.drawEllipse(4, 4, s - 8, s - 8)
            cap_r = (s / 2.0 - 14.0) - (2 if pressed else 0)
            cx = s / 2.0
            p.setPen(Qt.NoPen)
            p.setBrush(QColor(0, 0, 0, 90 if pressed else 50))
            p.drawEllipse(QRectF(cx - cap_r, cx - cap_r + 3,
                                 cap_r * 2, cap_r * 2))
            cap_rect = QRectF(cx - cap_r, cx - cap_r - 2,
                              cap_r * 2, cap_r * 2)
            p.setBrush(face)
            p.drawEllipse(cap_rect)
            if pressed:
                p.setPen(QPen(QColor(0, 0, 0, 100), 3))
                p.setBrush(Qt.NoBrush)
                p.drawArc(cap_rect.adjusted(5, 5, -5, -5), 30 * 16, 120 * 16)
            else:
                p.setPen(QPen(QColor(255, 255, 255, 140), 3))
                p.setBrush(Qt.NoBrush)
                p.drawArc(cap_rect.adjusted(5, 5, -5, -5), 30 * 16, 120 * 16)
            p.end()
            self._base = px
            self._base_key = key
            return px
        if lit:
            # 光晕（灯亮才有）：面色 40% → 透明的径向渐变
            glow = QRadialGradient(s / 2.0, s / 2.0, s / 2.0 - 2)
            gc = QColor(face)
            gc.setAlpha(130)
            glow.setColorAt(0.0, gc)
            glow.setColorAt(1.0, QColor(gc.red(), gc.green(), gc.blue(), 0))
            p.setPen(Qt.NoPen)
            p.setBrush(QBrush(glow))
            p.drawEllipse(2, 2, s - 4, s - 4)
        # 金属外环（深灰细环 + 浅灰粗环双色描边）
        p.setPen(QPen(QColor("#9AA2AC"), 2))
        p.setBrush(Qt.NoBrush)
        p.drawEllipse(3, 3, s - 6, s - 6)
        p.setPen(QPen(QColor("#D3D8DE"), 2))
        p.drawEllipse(5, 5, s - 10, s - 10)
        shrink = 3 if pressed else 0
        fr = s / 2.0 - 9.0 - shrink
        rect = QRectF(s / 2.0 - fr, s / 2.0 - fr, fr * 2, fr * 2)
        p.setBrush(face)
        p.drawEllipse(rect)
        if pressed:
            p.setPen(QPen(QColor(0, 0, 0, 80), 3))
            p.setBrush(Qt.NoBrush)
            p.drawArc(rect.adjusted(3, 3, -3, -3), 30 * 16, 120 * 16)
        elif lit:
            p.setBrush(QColor(255, 255, 255, 200))
            p.setPen(Qt.NoPen)
            p.drawEllipse(QRectF(s * 0.30, s * 0.28, s * 0.13, s * 0.13))
        else:
            p.setPen(QPen(QColor(255, 255, 255, 150), 3))
            p.setBrush(Qt.NoBrush)
            p.drawArc(rect.adjusted(3, 3, -3, -3), 30 * 16, 120 * 16)
        p.end()
        self._base = px
        self._base_key = key
        return px

    def paintEvent(self, event):
        p = QPainter(self)
        p.setRenderHint(QPainter.SmoothPixmapTransform)
        p.drawPixmap(QRect(0, 0, self.SIZE, self.SIZE),
                     self._base_pixmap())
        p.end()


class ValveBmp(QWidget):
    """电动球阀**阀体俯视位图**（2026-12-09 用户「这几个电动阀可以换成
    位图动画吗」）：金属阀体外环 + 球芯面色 + 白色孔槽——孔槽指向 = 阀位：
    已关 = 槽横置（截断流向）/ 已开 = 旋转 90°（槽对齐流向）/ 动作中 =
    孔槽持续旋转（橙）/ 故障 = 红（保持原位）/ 未配置·未知 = 浅灰。
    定时器只在动作中跑（100ms 一拍 30°）⇒ 其余状态零开销。
    颜色沿用 VALVE_STATE_TEXT 五色（与 ●文本口径同源）。
    """

    SIZE = 32

    def __init__(self, parent=None, size=None):
        QWidget.__init__(self, parent)
        self.SIZE = int(size or self.SIZE)
        self._color = None
        self._angle = 0.0
        self._spin = False
        self._spin_dir = 1          # 动作中旋转方向：1=开向 / -1=关向
        self._base = None
        self._base_key = None
        self.setFixedSize(self.SIZE, self.SIZE)
        self._timer = QTimer(self)
        self._timer.setInterval(100)
        self._timer.timeout.connect(self._tick)

    # ---- 对外 ----
    def set_valve(self, color, angle=None, spin=False, spin_dir=None,
                  progress=None):
        """color=状态色（None=无数据浅灰）；angle=None=保持当前角度；
        spin=True = 动作中；spin_dir=1 开向 / -1 关向 / None 保持旧值；
        progress=0..100 行程进度（2026-12-10）：给值时**按进度定位**孔槽
        （开向 0→90° / 关向 90→0°），不再匀速空转；None=老口径匀速旋转
        （兼容没有 progress 键的老服务端）。
        """
        color = str(color) if color else None
        spin = bool(spin)
        if spin_dir is not None:
            self._spin_dir = 1 if spin_dir >= 0 else -1
        changed = (color != self._color) or (spin != self._spin)
        if progress is not None and spin:
            # [2026-12-10 修正] 孔槽角度**直接等于阀位**：0°=关（横槽）、
            # 90°=开（竖槽）。progress 就是阀位百分比 ⇒ 开阀 0→90（顺时针）、
            # 关阀 90→0（逆时针），方向自然相反。原先按 spin_dir 再翻一次
            # 导致两向都从 0→90（看着一样）——spin_dir 只用于无进度的老口径
            # 匀速动画，有真实进度时不参与。
            p = max(0.0, min(100.0, float(progress)))
            target = 90.0 * p / 100.0
            changed = changed or (abs(target - self._angle) >= 0.5)
            self._angle = target
        elif angle is not None and not spin:
            angle = float(angle) % 360
            changed = changed or (angle != self._angle)
            self._angle = angle
        self._color = color
        self._spin = spin
        # 有真实进度时按拍定位、不跑匀速定时器（progress 每 200ms 随推送来）。
        use_timer = spin and progress is None
        if use_timer and self.isVisible():
            if not self._timer.isActive():
                self._timer.start()
        else:
            self._timer.stop()
        self.update()

    def valve_state(self):
        """(color, angle, spin)——回归断言用。"""
        return self._color, round(self._angle) % 360, self._spin

    def _tick(self):
        # [2026-12-10 用户「开是一个方向，关是另一个方向」] 动作中孔槽
        # 旋转方向跟随命令意图（openCmd）：开=顺时针 / 关=逆时针。
        self._angle = (self._angle + 30 * self._spin_dir) % 360
        self.update()

    # ---- 绘制 ----
    def _base_pixmap(self):
        gen = theme.generation()
        key = (self._color, gen)
        if self._base_key == key and self._base is not None:
            return self._base
        s = self.SIZE * 2                  # 2x 抗旋转模糊
        px = QPixmap(s, s)
        px.fill(Qt.transparent)
        p = QPainter(px)
        p.setRenderHint(QPainter.Antialiasing)
        # 阀体外环（金属双色，与带灯按钮同族）
        p.setPen(QPen(QColor("#9AA2AC"), 2))
        p.setBrush(Qt.NoBrush)
        p.drawEllipse(3, 3, s - 6, s - 6)
        p.setPen(QPen(QColor("#D3D8DE"), 2))
        p.drawEllipse(5, 5, s - 10, s - 10)
        # 球芯盘（面色 = 状态色；无数据 = 浅灰）
        fr = s / 2.0 - 9.0
        rect = QRectF(s / 2.0 - fr, s / 2.0 - fr, fr * 2, fr * 2)
        p.setBrush(QColor(self._color) if self._color
                   else QColor("#D5DAE0"))
        p.drawEllipse(rect)
        # 孔槽（横置 = 关位；白色圆头槽）。无数据不画槽。
        if self._color is not None:
            sl_w = fr * 1.3
            sl_h = fr * 0.40
            slot = QRectF(s / 2.0 - sl_w / 2.0, s / 2.0 - sl_h / 2.0, sl_w, sl_h)
            p.setPen(Qt.NoPen)
            p.setBrush(QColor(255, 255, 255, 215))
            p.drawRoundedRect(slot, sl_h / 2.0, sl_h / 2.0)
        p.end()
        self._base = px
        self._base_key = key
        return px

    def paintEvent(self, event):
        p = QPainter(self)
        p.setRenderHint(QPainter.SmoothPixmapTransform)
        p.translate(self.width() / 2.0, self.height() / 2.0)
        p.rotate(self._angle)
        half = self.SIZE // 2
        p.drawPixmap(QRect(-half, -half, self.SIZE, self.SIZE),
                     self._base_pixmap())
        p.end()



class WaterFlowStrip(QWidget):
    """水流动画条（2026-12-09 用户「卡片上做水流动画，瞬时流量越快水流
    看起来越快」）：横向管路里一串水珠向右流动，速度 ∝ 瞬时流量。

    · set_flow(value, unit_text)：value=None ⇒ 无数据（水珠浅灰静止）；
      0 ⇒ 水珠在位但静止（"流量 0" 也是状态，颜色淡）；
      >0 ⇒ 蓝色水珠流动，px/拍 = min(12, max(1.5, value / ref × 3.2))，
      ref 随单位码（m³/h=6 / L/min=60 / L/h=600，其它回落 6）。
    · 定时器 50ms，只在**可见且有流量**时跑（hideEvent 停表）⇒ 停机/
      离页零开销。管路 = 圆角浅槽；水珠 = 小竖椭圆按间距平移取模。
    """

    def __init__(self, parent=None, height=10):
        QWidget.__init__(self, parent)
        self._h = int(height)
        self._value = None
        self._unit = ""
        self._offset = 0.0
        self._px = 0.0
        self._spacing = 26.0
        self.setFixedHeight(self._h)
        self._timer = QTimer(self)
        self._timer.setInterval(50)
        self._timer.timeout.connect(self._tick)

    # ---- 对外 ----
    def set_flow(self, value, unit_text=""):
        value = None if value is None else max(0.0, float(value))
        unit_text = str(unit_text or "")
        if "L/min" in unit_text:
            ref = 60.0
        elif "L/h" in unit_text:
            ref = 600.0
        else:
            ref = 6.0
        px = 0.0
        if value:
            px = min(12.0, max(1.5, value / ref * 3.2))
        if (value, unit_text, px) == (self._value, self._unit, self._px):
            return                      # 同值早退：稳态零重排
        self._value = value
        self._unit = unit_text
        self._px = px
        if self._px > 0 and self.isVisible():
            if not self._timer.isActive():
                self._timer.start()
        else:
            self._timer.stop()
        self.update()

    def showEvent(self, event):
        QWidget.showEvent(self, event)
        if self._px > 0 and not self._timer.isActive():
            self._timer.start()

    def hideEvent(self, event):
        QWidget.hideEvent(self, event)
        self._timer.stop()

    def _tick(self):
        self._offset = (self._offset + self._px) % self._spacing
        self.update()

    def paintEvent(self, event):
        p = QPainter(self)
        p.setRenderHint(QPainter.Antialiasing)
        w, h = self.width(), self.height()
        p.setPen(Qt.NoPen)
        p.setBrush(QColor("#DCE8F5"))
        p.drawRoundedRect(QRectF(0, (h - 8) / 2.0, w, 8), 4, 4)
        moving = (self._value or 0) > 0
        col = QColor("#4FA3E0") if moving else QColor("#B9C6D4")
        p.setBrush(col)
        x = -self._offset
        while x < w + self._spacing:
            if x >= -4:
                p.drawEllipse(QRectF(x - 2.6, h / 2.0 - 3.2, 5.2, 6.4))
            x += self._spacing
        p.end()



# ============================================================================
#                              标题栏

# ============================================================================
#                              标题栏
# ============================================================================

class QrBadge(QPushButton):
    """标题栏的**二维码徽章**（点击弹出访问地址弹卡）。

    [为什么自绘 2026-11-18 用户「顶部蓝色状态栏这里可以插入一个二维码
    位图」] 不引图标资源：用 QPainter 画一个**QR 风格小图案**（三个定位
    回字 + 点阵）——白色线条画在深蓝标题栏上，一眼可辨"这是二维码"；
    hover 淡白底（与 ☰ 菜单钮同款反馈）。触摸目标 32x32（标题栏高 40 内）。
    """

    def __init__(self, parent=None):
        QPushButton.__init__(self, parent)
        self.setFixedSize(32, 32)
        self.setCursor(Qt.PointingHandCursor)
        self.setAttribute(Qt.WA_AcceptTouchEvents, True)
        self.setToolTip("网页访问地址二维码（手机扫码打开）")
        self.setStyleSheet(
            "QPushButton { background: transparent; border: none; }"
            "QPushButton:hover { background-color: rgba(255,255,255,0.12);"
            " border-radius: 6px; }")

    def paintEvent(self, _event):
        from PyQt5.QtGui import QColor, QPainter, QPen
        from PyQt5.QtCore import QRectF
        p = QPainter(self)
        p.setRenderHint(QPainter.Antialiasing, True)
        side = 22.0                       # 图案边长（按钮 32 内留边）
        ox = (self.width() - side) / 2.0
        oy = (self.height() - side) / 2.0
        white = QColor("#FFFFFF")
        pen = QPen(white)
        pen.setWidthF(1.6)
        p.setPen(pen)
        p.setBrush(Qt.NoBrush)
        # 三个定位回字（左上/右上/左下）——二维码的辨识特征。
        cell = side / 7.0                 # 7x7 概念网格
        corner = cell * 3.0
        for (gx, gy) in ((0, 0), (4, 0), (0, 4)):
            x = ox + gx * cell
            y = oy + gy * cell
            p.drawRect(QRectF(x, y, corner, corner))
            inner = corner - cell * 1.6
            p.drawRect(QRectF(x + cell * 0.8, y + cell * 0.8,
                              inner, inner))
            p.fillRect(QRectF(x + cell * 1.15, y + cell * 1.15,
                              inner - cell * 0.7, inner - cell * 0.7),
                       white)
        # 右下角点阵（示意数据区）。
        for (gx, gy) in ((4, 4), (5, 4), (4, 5), (6, 5), (5, 6), (6, 6)):
            p.fillRect(QRectF(ox + gx * cell + cell * 0.25,
                              oy + gy * cell + cell * 0.25,
                              cell * 0.5, cell * 0.5), white)
        p.end()


class CameraBadge(QPushButton):
    """标题栏的**相机徽章**（点击弹/收悬浮相机画面卡）。

    [为什么自绘] 与二维码徽章同款口径：不引图标资源，QPainter 画白色
    相机轮廓（机身 + 镜头 + 取景凸起）——深蓝标题栏上一眼可辨；hover
    淡白底，触摸目标 32×32。标题栏只放**位图**，不开流：相机帧只在
    悬浮卡打开期间订阅，关闭即退订（用户口径：免得后台一直传大流量）。
    """

    def __init__(self, parent=None):
        QPushButton.__init__(self, parent)
        self.setFixedSize(32, 32)
        self.setCursor(Qt.PointingHandCursor)
        self.setAttribute(Qt.WA_AcceptTouchEvents, True)
        self.setToolTip("相机画面（点开/再点关闭）")
        self.setAccessibleName("相机画面")
        self.setStyleSheet(
            "QPushButton { background: transparent; border: none; }"
            "QPushButton:hover { background-color: rgba(255,255,255,0.12);"
            " border-radius: 6px; }")

    def paintEvent(self, _event):
        from PyQt5.QtGui import QColor, QPainter, QPen
        from PyQt5.QtCore import QRectF
        p = QPainter(self)
        p.setRenderHint(QPainter.Antialiasing, True)
        # 22×22 图案区（按钮 32 内留边，与 QrBadge 同档）
        ox = (self.width() - 22.0) / 2.0
        oy = (self.height() - 22.0) / 2.0
        white = QColor("#FFFFFF")
        pen = QPen(white)
        pen.setWidthF(1.6)
        p.setPen(pen)
        p.setBrush(Qt.NoBrush)
        # 机身（圆角矩形）+ 顶部取景凸起
        p.drawRoundedRect(QRectF(ox + 2.0, oy + 6.0, 18.0, 12.5), 2.2, 2.2)
        p.drawRoundedRect(QRectF(ox + 7.5, oy + 3.2, 7.0, 3.6), 1.0, 1.0)
        # 镜头
        p.drawEllipse(QRectF(ox + 7.0, oy + 8.3, 8.0, 8.0))
        # 闪光窗
        p.fillRect(QRectF(ox + 16.0, oy + 8.2, 2.2, 1.6), white)
        p.end()


class HealthLabel(QLabel):
    """标题栏健康徽章：看起来是文字，但**可点**（2026-11-25 用户口径）。

    [为什么不用 QPushButton] 顶栏这一段是紧排版的红字（「故障1 / 离线2」），
    QPushButton 自带 padding/最小宽会把它撑开；QLabel + 点击信号最贴近原观感，
    同时给出可点提示（手型光标 / tooltip / 文案尾部的 ▾）。

    [触摸] 板端触摸由 Qt 合成鼠标事件 ⇒ 与按钮同一套 press/release；
    只认**在标签内抬起**（按下后拖出标签不算点击，避免误触）。
    """

    clicked = pyqtSignal()

    def __init__(self, parent=None):
        QLabel.__init__(self, parent)
        self.setCursor(Qt.PointingHandCursor)
        self.setAccessibleName("设备健康详情")

    def mousePressEvent(self, event):
        # [必须显式 accept] 纯 QLabel 默认**忽略**左键按下 ⇒ 事件冒泡给
        # 标题栏，release 也就不再送回本控件 ⇒ 真实点击不触发（QTest 直投
        # 事件反而会过，别被单测骗了）。accept 后本控件成为鼠标抓取者。
        if event.button() == Qt.LeftButton:
            event.accept()
            return
        QLabel.mousePressEvent(self, event)

    def mouseReleaseEvent(self, event):
        if event.button() == Qt.LeftButton and self.rect().contains(event.pos()):
            self.clicked.emit()
            event.accept()
            return
        QLabel.mouseReleaseEvent(self, event)


class LogoAnimLabel(QLabel):
    """标题栏 Logo（支持「屏保那种」动画，本地设置可切）。

    动画集合（settings.K_LOGO_ANIM 多选串，apply_overlay 统一下发）：
      breath     呼吸（0.86~1.0 缓慢缩放，~3.6s 一轮）
      float      浮动（上下 ±2px）
      flow       流光（白色高光带沿徽章横向扫过，24 步循环——观感对齐
                 屏保的渐变流光，但帧从**标题栏徽章**预生成，不换图）
    空集合 = 静止（原静态位图）；三者可任意组合同时生效。
    [形状修复 2026-12-13 用户截图「形状都没了」] 基类 QLabel 不 setPixmap
    就没有 sizeHint ⇒ 布局把标签压成 0 宽，paintEvent 裁得只剩一条竖缝
    ⇒ set_base_pixmap 里按位图尺寸 **setFixedSize**（含流光帧同尺寸）。
    [零开销纪律] 定时器 33ms 仅在「有动画 ∧ 可见 ∧ 有位图」时跑；
    空集合/隐藏即停；每帧只 `update()` 重绘 28px 小图（板端可忽略）。
    """

    FRAME_MS = 33
    BREATH_MS = 3600.0
    FLOAT_MS = 4200.0
    SCALE_LO, SCALE_HI = 0.86, 1.0
    FLOAT_PX = 2.0
    FLOW_STEPS = 24
    FLOW_CYCLE_MS = 2400.0

    def __init__(self, parent=None):
        QLabel.__init__(self, parent)
        self.setStyleSheet("QLabel { background: transparent; }")
        self.setAlignment(Qt.AlignCenter)
        self._flags = frozenset()        # 生效动画集合（空 = 静止）
        self._pm = None                  # 原始徽章位图
        self._flow = []                  # 流光帧（从徽章预生成，同尺寸）
        self._t0 = 0                     # 当前轮动画起点（切模式时重置）
        self._timer = QTimer(self)
        self._timer.setInterval(self.FRAME_MS)
        self._timer.timeout.connect(self._tick)

    # ---- 数据/模式 ----
    def set_base_pixmap(self, pm):
        self._pm = pm
        self._flow = self._build_flow_frames(pm)
        # [形状修复] QLabel 的 sizeHint 只认 setPixmap；本类自绘不走那条
        # 路 ⇒ 不钉尺寸就会被布局压没（用户截图的"竖缝"根因）。
        if pm is not None and not pm.isNull():
            self.setFixedSize(pm.size())
        self._sync_timer()
        self.update()

    def set_anims(self, flags):
        """下发生效动画集合（iterable of settings.LOGO_ANIM_IDS）。"""
        from . import settings as _settings
        valid = frozenset(f for f in (flags or [])
                          if f in _settings.LOGO_ANIM_IDS)
        if valid != self._flags:
            self._flags = valid
            self._t0 = 0
        self._sync_timer()
        self.update()

    def anims(self):
        return set(self._flags)

    def mode(self):
        """调试/测试可读串（空集合 = "off"）。"""
        return ",".join(sorted(self._flags)) if self._flags else "off"

    # ---- 动画驱动 ----
    def _sync_timer(self):
        run = (bool(self._flags) and self._pm is not None
               and self.isVisible() and not self._pm.isNull())
        if run and not self._timer.isActive():
            if self._t0 == 0:
                import time as _t
                self._t0 = int(_t.monotonic() * 1000)
            self._timer.start()
        elif not run and self._timer.isActive():
            self._timer.stop()
            self._t0 = 0

    def showEvent(self, event):
        QLabel.showEvent(self, event)
        self._sync_timer()

    def hideEvent(self, event):
        QLabel.hideEvent(self, event)
        self._sync_timer()

    def _tick(self):
        self.update()                    # 只重绘，不重排

    # ---- 绘制 ----
    def paintEvent(self, event):
        painter = QPainter(self)
        pm = self._pm
        if pm is None or pm.isNull():
            return
        import time as _t
        import math as _math
        now = int(_t.monotonic() * 1000)
        if self._t0 == 0:
            self._t0 = now
        scale = 1.0
        dy = 0.0
        flow_idx = -1
        if "breath" in self._flags:
            ph = (1.0 - _math.cos(2.0 * _math.pi
                                  * ((now - self._t0) % self.BREATH_MS)
                                  / self.BREATH_MS)) / 2.0
            scale = self.SCALE_LO + (self.SCALE_HI - self.SCALE_LO) * ph
        if "float" in self._flags:
            ph = (1.0 - _math.cos(2.0 * _math.pi
                                  * ((now - self._t0) % self.FLOAT_MS)
                                  / self.FLOAT_MS)) / 2.0
            dy = (ph - 0.5) * 2.0 * self.FLOAT_PX
        if "flow" in self._flags:
            flow_idx = int(((now - self._t0) % self.FLOW_CYCLE_MS)
                           / self.FLOW_CYCLE_MS * self.FLOW_STEPS) \
                % self.FLOW_STEPS
        w = int(pm.width() * scale)
        h = int(pm.height() * scale)
        x = (self.width() - w) // 2
        y = (self.height() - h) // 2 + int(round(dy))
        if "flow" in self._flags and 0 <= flow_idx < len(self._flow):
            src = self._flow[flow_idx]
            painter.drawPixmap(x, y, w, h, src)
        else:
            painter.drawPixmap(x, y, w, h, pm)
        painter.end()

    @staticmethod
    def _build_flow_frames(pm):
        """从徽章位图预生成 24 帧流光（白色高光带横向扫过，SourceAtop）。

        [为什么预生成] 每帧逐像素改色吃 CPU；28px 小图 24 帧一次性生成
        （<5ms），运行时只切帧，与屏保「位图化」同一口径。
        """
        if pm is None or pm.isNull():
            return []
        frames = []
        w, h = pm.width(), pm.height()
        band = max(6, w // 2)
        for i in range(LogoAnimLabel.FLOW_STEPS):
            f = QPixmap(pm.size())
            f.fill(Qt.transparent)
            p = QPainter(f)
            p.drawPixmap(0, 0, pm)
            p.setCompositionMode(QPainter.CompositionMode_SourceAtop)
            pos = i / float(LogoAnimLabel.FLOW_STEPS)
            gx = -band + pos * (w + 2 * band)
            g = QLinearGradient(gx, 0, gx + band, 0)
            g.setColorAt(0.0, QColor(255, 255, 255, 0))
            g.setColorAt(0.5, QColor(255, 255, 255, 150))
            g.setColorAt(1.0, QColor(255, 255, 255, 0))
            p.fillRect(0, 0, w, h, g)
            p.end()
            frames.append(f)
        return frames


class TitleBar(QWidget):
    """顶部标题栏：☰ + 居中标题 + 运行模式钮 + 健康 + 时钟 + 温湿度。

    [布局与 C 端一致] 标题在 ☰ 区与右侧块之间**居中**（不是紧贴左边），
    右侧从右往左依次是 湿度 / 温度 / 时钟 / 健康 / 模式钮。
    窄栏（< 700px）时钟只显示时分秒，日期行隐藏。
    """

    menuClicked = pyqtSignal()
    modeClicked = pyqtSignal()
    qrClicked = pyqtSignal()
    cameraClicked = pyqtSignal()
    powerClicked = pyqtSignal()
    healthClicked = pyqtSignal()

    #: 窄栏阈值（C 端 m_narrowTime 的触发口径）。
    NARROW_W = 700

    def __init__(self, parent=None):
        QWidget.__init__(self, parent)
        self.setObjectName("HsfTitleBar")
        self.setFixedHeight(theme.TITLE_BAR_H)
        # [必须用 ID 选择器] 裸 `QWidget { background-color: ... }` 会级联到
        # 所有子控件（把按钮/标签底色也刷成深蓝）。用 #HsfTitleBar 精确命中。
        self.setStyleSheet(theme.title_bar_qss())
        # 纯 QWidget 默认不画样式表里的背景，必须显式开启。
        self.setAttribute(Qt.WA_StyledBackground, True)
        # [触摸 2026-12-04] 标题栏徽章要支持**原生触摸**长按拖拽：Qt 合成
        # 的鼠标事件在触摸长按期间不会先发 mousePress（要等抬手才决定是
        # 点击还是滑动），600ms 长按计时器根本没机会启动 ⇒ 必须直接收
        # Touch 事件。短按的点击由控制器在 TouchEnd 里补发（见 titlebar_dnd），
        # 所以不会因为"吃掉触摸"而丢掉点击。
        self.setAttribute(Qt.WA_AcceptTouchEvents, True)
        self.setSizePolicy(QSizePolicy.Expanding, QSizePolicy.Fixed)

        lay = QHBoxLayout(self)
        lay.setContentsMargins(0, 0, 10, 0)
        lay.setSpacing(10)

        # ---- ☰ 菜单 ----
        self.menu_btn = QPushButton("\u2630")     # ☰
        self.menu_btn.setFixedSize(46, theme.TITLE_BAR_H)
        self.menu_btn.setCursor(Qt.PointingHandCursor)
        self.menu_btn.setStyleSheet(
            "QPushButton { background: transparent; border: none;"
            " color: #FFFFFF; font-size: 30px; }"
            "QPushButton:hover { background-color: rgba(255,255,255,0.12); }")
        self.menu_btn.clicked.connect(self.menuClicked.emit)
        lay.addWidget(self.menu_btn)

        # ---- 时钟（紧跟菜单图标右侧，**左对齐**）----
        #
        # [为什么放左边] 原来挤在最右侧，与温度/湿度/健康/模式钮抢地方：
        # 窗口一窄就被裁掉，而且"看时间"是最高频动作，放左边一眼就看到。
        # 放左后右侧那组（模式/健康/温湿度）各自靠右排，互不挤压。
        clock_box = QWidget()
        clock_box.setStyleSheet("background: transparent;")
        cb = QVBoxLayout(clock_box)
        cb.setContentsMargins(0, 2, 0, 2)
        cb.setSpacing(0)
        self.date_label = QLabel("")
        self.date_label.setAlignment(Qt.AlignLeft | Qt.AlignVCenter)
        self.date_label.setStyleSheet(
            "QLabel { color: #C5D8E8; font-size: 20px; background: transparent; }")
        cb.addWidget(self.date_label)
        self.clock_label = QLabel("")
        self.clock_label.setAlignment(Qt.AlignLeft | Qt.AlignVCenter)
        self.clock_label.setStyleSheet(
            "QLabel { color: #FFFFFF; font-size: 20px; background: transparent; }")
        cb.addWidget(self.clock_label)
        self._clock_box = clock_box
        # 定宽：秒数变化时不让它左右抖动（否则标题会跟着晃）
        clock_box.setMinimumWidth(96)
        clock_box.setAttribute(Qt.WA_AcceptTouchEvents, True)
        # 时钟是**可拖拽元素**（2026-12-04 用户「时钟也参与排序」）⇒
        # 不直接进主布局，由 apply_item_layout() 放进左/右元素组。

        # ---- 左侧元素组（时钟/徽章/模式/健康/温湿度都可长按拖进来）----
        # [2026-12-04 用户口径] 中间留给 logo + 产品名，元素分居左右两侧；
        # 左侧组从左到右排序，右侧组从右到左排序。缺省左组放时钟。
        self.left_badge_box = QWidget()
        self.left_badge_box.setStyleSheet("background: transparent;")
        self.left_badge_box.setSizePolicy(QSizePolicy.Fixed, QSizePolicy.Fixed)
        self.left_badge_lay = QHBoxLayout(self.left_badge_box)
        self.left_badge_lay.setContentsMargins(0, 0, 0, 0)
        self.left_badge_lay.setSpacing(8)
        self.left_badge_box.setVisible(False)
        lay.addWidget(self.left_badge_box)

        # ---- 居中标题（logo + 产品名）----
        # [2026-11-25 用户「顶部状态栏设备名字前面加 logo」] logo 与标题
        # 放在同一个容器里；[2026-12-04 用户「图标和名字一起要在父窗的
        # 水平居中位置，现在有点偏右」] 布局里的 stretch 容器会因左右两组
        # 宽度不等而把标题推偏 ⇒ 改成**标题组脱离布局流、绝对居中**，
        # 布局只留一个等宽占位（不让左右徽章压到标题上）。
        title_box = QWidget()
        title_box.setParent(self)
        title_box.setStyleSheet("background: transparent;")
        title_box.setAttribute(Qt.WA_TransparentForMouseEvents, True)
        self._title_box = title_box
        tbox = QHBoxLayout(title_box)
        tbox.setContentsMargins(0, 0, 0, 0)
        # [2026-12-13 用户「logo 也支持下动画，屏保那种」] Logo 换成动画
        # 标签（呼吸/浮动/流光可切，本地设置 → 悬浮窗 → 标题栏内容）。
        self.logo_label = LogoAnimLabel()
        self.logo_label.setStyleSheet("QLabel { background: transparent; }")
        self.logo_label.setAlignment(Qt.AlignCenter)
        self._load_logo()
        tbox.addWidget(self.logo_label, 0, Qt.AlignRight | Qt.AlignVCenter)
        self.title = QLabel("主界面")
        self.title.setStyleSheet(
            "QLabel { color: #FFFFFF; font-size: 24px; font-weight: bold;"
            " background: transparent; }")
        self.title.setAlignment(Qt.AlignLeft | Qt.AlignVCenter)
        tbox.addWidget(self.title, 0, Qt.AlignLeft | Qt.AlignVCenter)
        # [2026-11-25 用户「图标和右边的文字间隔控制到半个字符」] 间距按
        # 标题字体实测一个全角字符宽的一半（中文标题字号 24px ⇒ 约 12px），
        # 用显式 QFont 测量避开 QSS polish 时序（构造期 title.font() 未必已
        # 是 QSS 的 24px）。字号若随缩放调整，这里跟着字体走不写死像素。
        _hf = QFont(self.title.font())
        _hf.setPixelSize(24)
        _hf.setBold(True)
        tbox.setSpacing(int(round(QFontMetrics(_hf).width("\u4e92") / 2.0)))
        # 标题组的**占位**（只占宽度，不承载可见内容；标题本身绝对居中）。
        self._title_placeholder = QWidget()
        self._title_placeholder.setStyleSheet("background: transparent;")
        self._title_placeholder.setFixedHeight(1)
        self._title_placeholder.setSizePolicy(QSizePolicy.Fixed,
                                              QSizePolicy.Fixed)
        self._title_placeholder.setFixedWidth(
            max(1, title_box.sizeHint().width()))
        lay.addStretch(1)
        lay.addWidget(self._title_placeholder)
        lay.addStretch(1)

        # ---- 右侧元素组（缺省：电源/相机/二维码/模式/健康/温湿度；
        #      右组从右往左排序）----
        self.right_badge_box = QWidget()
        self.right_badge_box.setStyleSheet("background: transparent;")
        self.right_badge_box.setSizePolicy(QSizePolicy.Fixed,
                                           QSizePolicy.Fixed)
        self.right_badge_lay = QHBoxLayout(self.right_badge_box)
        self.right_badge_lay.setContentsMargins(0, 0, 0, 0)
        self.right_badge_lay.setSpacing(8)
        lay.addWidget(self.right_badge_box)

        # ---- 电源徽章（2026-12-04 用户「这个位置添加一个关机的位图」）----
        # 点击弹出关机/重启卡（power_menu.PowerMenuCard）。只在本机生效；
        # 服务端不参与。位置由徽章排序决定（缺省在相机左侧）。
        self.power_btn = PowerBadge()

        # ---- 相机徽章（**二维码左侧**；2026-11-22 用户「顶部状态栏加相机
        #  位图」）----
        # 点击弹/收悬浮相机画面卡（camera_popup.CameraPopupCard）。标题栏
        # 本身只画位图，不订相机流；悬浮卡打开期间才订阅、关闭即退订。
        self.camera_btn = CameraBadge()

        # ---- 二维码徽章（**模式钮左侧**；2026-11-19 用户「二维码位图
        #  左移到自动这两个字左边」）----
        # 点击 → 主窗弹出「网页访问地址」弹卡（qr_access.QrPopupCard）：
        # 局域网 / 远程两个二维码可切换。放这里是因为"把网页地址发出去"
        # 是最高频的分享动作，任何页面都可直达（不必翻设置页）。
        self.qr_btn = QrBadge()

        # ---- 运行模式钮（手动/自动，可点切换） ----
        self.mode_btn = QPushButton("手动")
        self.mode_btn.setFixedHeight(24)
        self.mode_btn.setMinimumWidth(56)
        self.mode_btn.setCursor(Qt.PointingHandCursor)
        self.mode_btn.setToolTip("点击切换运行模式（需 root）")
        self.mode_btn.clicked.connect(self.modeClicked.emit)
        self._mode_auto = False
        self._mode_known = False
        #: [2026-11-22 本地设置同步] 标题栏新元素的显隐闸（缺省全显）。
        self._qr_visible = True
        self._mode_visible = True
        self._health_visible = True
        self._camera_visible = True
        self._power_visible = True
        self._last_health = (0, 0)
        #: 可拖拽徽章 + 幽灵药丸里的名字（电源/相机/二维码）。
        self._badges = {
            "power": self.power_btn,
            "camera": self.camera_btn,
            "qr": self.qr_btn,
        }
        self._badge_names = {
            "power": "电源",
            "camera": "相机",
            "qr": "二维码",
        }
        for _bid, _badge in self._badges.items():
            _badge.clicked.connect(
                lambda _checked=False, kind=_bid: self._on_badge_clicked(kind))
        self._restyle_mode()

        # ---- 自动运行状态（只读回显，紧贴模式钮右侧）----
        #
        # [为什么要单独一个标签] 模式钮只说明"人把开关拨到哪一侧"。
        # 操作员真正要确认的是"自动逻辑此刻在不在跑"。两者正常同步，
        # 但控制器没起来（装配时序错/异常退出/将来做暂停）时，只看模式钮
        # 会得到"自动在跑"的错误印象 —— 那种假正常比报故障更难查。
        #
        # 三种显示：
        #   自动 · 运行中   橙底（与模式钮同色系，一眼看出是同一条信息链）
        #   自动 · 已停止   灰底（模式自动但控制器没跑 = 异常，要看得见）
        #   手动            不显示（手动模式下"自动是否运行"无意义，别占地方）
        self.auto_state = QLabel("")
        self.auto_state.setFixedHeight(22)
        self.auto_state.setAlignment(Qt.AlignCenter)
        self.auto_state.setMinimumWidth(84)
        self._auto_running = None
        self._restyle_auto_state()
        # 模式钮 + 自动运行徽标作为一个整体拖拽（它们同属一条信息链）。
        self.mode_box = QWidget()
        self.mode_box.setStyleSheet("background: transparent;")
        self.mode_box.setAttribute(Qt.WA_AcceptTouchEvents, True)
        mbl = QHBoxLayout(self.mode_box)
        mbl.setContentsMargins(0, 0, 0, 0)
        mbl.setSpacing(4)
        mbl.addWidget(self.mode_btn)
        mbl.addWidget(self.auto_state)

        # ---- 设备健康指示（有故障/离线才显示；**可点开详情卡**）----
        self.health = HealthLabel("")
        self.health.setStyleSheet(
            "QLabel { color: #D0D0D0; background: transparent; font-size: 20px; }")
        self.health.setToolTip("点击查看具体故障设备与原因")
        self.health.clicked.connect(self.healthClicked.emit)
        self.health.setAttribute(Qt.WA_AcceptTouchEvents, True)

        # ---- 温度 / 湿度（**上下两行**）----
        # [为什么上下排] 并排时顶栏右半部分被拉得很长，时钟/模式钮/
        # 健康指示全被挤压；改成两行后每行只占一个数值宽度，顶栏更紧凑，
        # 一眼也能分清哪行是温度哪行是湿度。
        # [为什么带单位占位] 裸 "--" 在深蓝底上像两条断裂的横线，
        # 带单位后即使无数据也能读出「这是温度/湿度」。
        th_box = QWidget()
        th_box.setStyleSheet("background: transparent;")
        tb = QVBoxLayout(th_box)
        tb.setContentsMargins(0, 3, 0, 3)
        tb.setSpacing(0)
        self.temp_label = QLabel("--℃")
        self.hum_label = QLabel("--%RH")
        for lbl in (self.temp_label, self.hum_label):
            lbl.setStyleSheet(
                "QLabel { color: #FFFFFF; font-size: 18px;"
                " background: transparent; }")
            lbl.setAlignment(Qt.AlignRight | Qt.AlignVCenter)
            lbl.setMinimumWidth(64)
            tb.addWidget(lbl)
        # [现场口径] 这对温湿度是**电箱内**的读数（变送器装在电控柜里），
        # 不是环境温度；tooltip 写清楚，避免现场误解。
        self.temp_label.setToolTip("电箱温度")
        self.hum_label.setToolTip("电箱湿度")
        th_box.setAttribute(Qt.WA_AcceptTouchEvents, True)
        # [2026-11-13 合并设置页] 温湿度块的显隐要能被「悬浮窗」分区开关
        # 控制 ⇒ 留住引用（原来只是局部变量，外部拿不到）。
        self._th_box = th_box

        # ---- 可拖拽元素登记 + 初始顺序（本地持久化）----
        # 位图徽章 + 文字类信息都参与排序：时钟/模式(+自动徽标)/健康/温湿度。
        self._sortable_items = {
            "clock": self._clock_box,
            "power": self.power_btn,
            "camera": self.camera_btn,
            "qr": self.qr_btn,
            "mode": self.mode_box,
            "health": self.health,
            "th": self._th_box,
        }
        self._sortable_names = {
            "clock": "时钟",
            "power": "电源",
            "camera": "相机",
            "qr": "二维码",
            "mode": "模式",
            "health": "健康",
            "th": "温湿度",
        }
        self._badge_ids = set(self._badges)
        self.apply_badge_layout(*self._load_badge_layout())
        from .titlebar_dnd import TitleBadgeDragController
        self._badge_drag = TitleBadgeDragController(
            self, title_box, self._sortable_items, self._sortable_names,
            self.left_badge_box, self.left_badge_lay,
            self.right_badge_box, self.right_badge_lay,
            self._save_badge_layout, parent=self,
            badge_ids=self._badge_ids)

        # ---- 时钟定时器（1s，C 端同款） ----
        self._timer = QTimer(self)
        self._timer.setInterval(1000)
        self._timer.timeout.connect(self.refresh_clock)
        self._timer.start()
        self.refresh_clock()
        # 先同步摆一次（避免显示瞬间标题停在 0,0），QSS polish/布局定型
        # 后再分几拍量真实字体宽度并绝对居中。
        self._center_title_box()
        self._schedule_title_center()

    # ---- 时钟 ----
    def refresh_clock(self):
        now = QDateTime.currentDateTime()
        self.clock_label.setText(now.toString("HH:mm:ss"))
        self.date_label.setText(now.toString("yyyy-MM-dd"))
        self.date_label.setVisible(self.width() >= self.NARROW_W)

    def resizeEvent(self, event):
        QWidget.resizeEvent(self, event)
        self.date_label.setVisible(self.width() >= self.NARROW_W)
        self._center_title_box()

    def showEvent(self, event):
        QWidget.showEvent(self, event)
        self._schedule_title_center()

    def _schedule_title_center(self):
        """分几拍重算标题宽度/占位（QSS polish、字体应用、首帧布局有先后）。

        [2026-12-04 实锅] 只在构造末尾 singleShot(0) 量一次时，QSS 字体
        还没最终生效 ⇒ `title_box.sizeHint()` 偏大/偏小 ⇒ 右侧元素组被
        推到窗口外（截图实见最右温湿度被裁）。0/120/400ms 三拍兜底，
        幂等；用户测试长按拖拽时顶栏已经稳定。
        """
        for delay in (0, 120, 400):
            QTimer.singleShot(delay, self._center_title_box)

    def _center_title_box(self):
        """把 logo + 产品名作为一个整体**在父窗水平居中**（绝对定位）。

        [为什么不再用布局 stretch] 左右两组（时钟/左徽章 vs 右徽章/模式/
        温湿度）宽度不等 ⇒ 布局里的 stretch 容器中心天然偏移；标题放在
        里面必然偏。这里标题组脱离布局流，按 `(父宽 - 标题宽)/2` 绝对
        摆放；布局里留一个等宽占位，左右徽章不会压到标题上。
        """
        if getattr(self, "_centering_title", False):
            return
        title_box = getattr(self, "_title_box", None)
        if title_box is None:
            return
        self._centering_title = True
        try:
            title_box.adjustSize()
            width = max(1, title_box.width())
            height = max(1, title_box.height())
            x = max(0, (self.width() - width) // 2)
            y = max(0, (self.height() - height) // 2)
            title_box.setGeometry(x, y, width, height)
            title_box.raise_()
            placeholder = getattr(self, "_title_placeholder", None)
            if placeholder is not None:
                placeholder.setFixedWidth(width)
        finally:
            self._centering_title = False

    # ---- 文本/状态 ----
    def _load_logo(self):
        """加载标题栏 logo（白底蓝标徽章）。

        路径基于本模块文件位置，保证从任意工作目录启动都找得到；文件缺失
        时静默留空（顶栏少个图标不影响功能）。
        """
        path = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                            "assets", "hsf_logo_badge.png")
        try:
            pm = QPixmap(path)
            if not pm.isNull():
                self.logo_label.set_base_pixmap(pm)
        except Exception:
            pass

    def set_logo_anim(self, anims):
        """切换 Logo 动画集合（本地设置/启动还原走 apply_overlay 同一通道）。

        :param anims: id 集合（set/frozenset）；空集合 = 静止。
        """
        setter = getattr(self.logo_label, "set_anims", None)
        if setter is not None:
            setter(anims)

    def set_title(self, text):
        self.title.setText(text)
        # 文字宽度变了 ⇒ 重新算整体居中（分几拍等字体/布局定型）。
        self._schedule_title_center()

    def set_clock_visible(self, visible):
        """标题栏时钟显隐（本地设置页「悬浮窗」分区·显示时钟开关）。"""
        self._clock_box.setVisible(bool(visible))
        self._sync_badge_boxes()

    def set_temphum_visible(self, visible):
        """标题栏温湿度显隐（本地设置页「悬浮窗」分区·显示温湿度开关）。"""
        self._th_box.setVisible(bool(visible))
        self._sync_badge_boxes()

    def set_qr_visible(self, visible):
        """标题栏二维码徽章显隐（2026-11-22 本地设置同步扩展）。"""
        self._qr_visible = bool(visible)
        self.qr_btn.setVisible(self._qr_visible)
        self._sync_badge_boxes()

    def set_camera_visible(self, visible):
        """标题栏相机徽章显隐（2026-11-22 本地设置同步扩展）。"""
        self._camera_visible = bool(visible)
        self.camera_btn.setVisible(self._camera_visible)
        self._sync_badge_boxes()

    def set_power_visible(self, visible):
        """标题栏电源徽章显隐（2026-12-04 本地设置同步扩展）。"""
        self._power_visible = bool(visible)
        self.power_btn.setVisible(self._power_visible)
        self._sync_badge_boxes()

    # ---- 徽章顺序（本地持久化 + 长按拖拽） ----
    @staticmethod
    def _parse_badge_ids(raw):
        return [part.strip() for part in str(raw or "").split(",")
                if part.strip()]

    def _load_badge_layout(self):
        """读本机保存的徽章左右分组/顺序；非法值回缺省（fail-closed）。

        右组按**从右到左**存（用户口径：右边从右往左排序）；缺省
        ``qr,camera,power`` ⇒ 视觉从右到左是 二维码 / 相机 / 电源。
        """
        from . import settings as ui_settings
        known = set(self._sortable_items)
        # 缺省值单一事实源在 settings.DEFAULTS（此处不再手抄一份）。
        default_left = self._parse_badge_ids(
            ui_settings.default_value(ui_settings.K_TITLE_BADGES_LEFT,
                                      "clock"))
        default_right = self._parse_badge_ids(
            ui_settings.default_value(ui_settings.K_TITLE_BADGES_RIGHT,
                                      "th,health,mode,qr,camera,power"))
        try:
            left = self._parse_badge_ids(
                ui_settings.get_str(ui_settings.K_TITLE_BADGES_LEFT, "clock"))
            right = self._parse_badge_ids(
                ui_settings.get_str(ui_settings.K_TITLE_BADGES_RIGHT,
                                    "th,health,mode,qr,camera,power"))
        except Exception:                            # noqa: BLE001
            return default_left, default_right
        both = left + right
        if (len(both) != len(known) or set(both) != known):
            return default_left, default_right
        return left, right

    def _save_badge_layout(self, left, right):
        """落盘并刷新显隐/分组（拖拽松手时由控制器调）。"""
        from . import settings as ui_settings
        left = [str(x) for x in left]
        right = [str(x) for x in right]
        self._badge_left = list(left)
        self._badge_right = list(right)
        try:
            ui_settings.set_value(ui_settings.K_TITLE_BADGES_LEFT,
                                  ",".join(left))
            ui_settings.set_value(ui_settings.K_TITLE_BADGES_RIGHT,
                                  ",".join(right))
        except Exception:                            # noqa: BLE001
            pass
        self._sync_badge_boxes()

    def apply_badge_layout(self, left, right):
        """按左组（LTR）/右组（RTL）重排标题栏元素；非法输入返回 False。"""
        known = set(self._sortable_items)
        left = list(left)
        right = list(right)
        both = left + right
        if len(both) != len(known) or set(both) != known:
            return False
        for lay in (self.left_badge_lay, self.right_badge_lay):
            while lay.count():
                lay.takeAt(0)               # 只摘不删，下面重新插入
        for bid in left:
            self.left_badge_lay.addWidget(self._sortable_items[bid])
        # 右组存的是从右到左 ⇒ 视觉布局要反过来加（第一个在最右）。
        for bid in reversed(right):
            self.right_badge_lay.addWidget(self._sortable_items[bid])
        self._badge_left = list(left)
        self._badge_right = list(right)
        self._sync_badge_boxes()
        return True

    def badge_layout(self):
        """当前分组/顺序（测试与持久化用）。"""
        return list(getattr(self, "_badge_left", [])), \
            list(getattr(self, "_badge_right", []))

    def _sync_badge_boxes(self):
        """空组隐藏（空 widget 也会被主布局算一个 spacing）。"""
        def _has_visible(lay):
            for i in range(lay.count()):
                w = lay.itemAt(i).widget()
                # 用 isHidden()（自身显隐）而不是 isVisibleTo(self)：父组
                # 被隐藏时 isVisibleTo 恒 False ⇒ 组一旦空过就再也亮不起来。
                if w is not None and not w.isHidden():
                    return True
            return False
        try:
            self.left_badge_box.setVisible(_has_visible(self.left_badge_lay))
            self.right_badge_box.setVisible(
                _has_visible(self.right_badge_lay))
        except RuntimeError:
            pass

    def _on_badge_clicked(self, kind):
        """徽章点击的统一入口（拖拽刚结束的 350ms 内吞掉）。"""
        drag = getattr(self, "_badge_drag", None)
        if drag is not None and drag.just_dragged():
            return
        if kind == "power":
            self.powerClicked.emit()
        elif kind == "camera":
            self.cameraClicked.emit()
        elif kind == "qr":
            self.qrClicked.emit()

    def _on_sortable_click(self, kind):
        """触摸短按的统一点击入口（位图徽章 + 文字类元素）。

        原生触摸被控制器吃掉后 Qt 不再合成鼠标点击 ⇒ 短按必须在
        TouchEnd 补一次。位图徽章走原信号；模式/健康补发各自点击；
        时钟/温湿度是纯显示，无动作。
        """
        drag = getattr(self, "_badge_drag", None)
        if drag is not None and drag.just_dragged():
            return
        if kind in self._badges:
            self._on_badge_clicked(kind)
        elif kind == "mode":
            if self.mode_btn.isEnabled():
                self.mode_btn.click()
        elif kind == "health":
            if self.health.isVisible() and self.health.text():
                self.health.clicked.emit()

    def set_mode_visible(self, visible):
        """标题栏运行模式钮 + 自动运行徽标显隐（同一条信息链一起藏）。"""
        self._mode_visible = bool(visible)
        # 藏整只 mode_box（只藏 mode_btn 会留下 0 宽容器 + 布局间距）。
        self.mode_box.setVisible(self._mode_visible)
        self._restyle_auto_state()
        self._sync_badge_boxes()

    def set_health_visible(self, visible):
        """标题栏设备健康指示显隐（异常才显示的语义不变）。"""
        self._health_visible = bool(visible)
        self.set_health(*self._last_health)

    def set_temperature(self, celsius, valid=True):
        self.temp_label.setText("%.1f\u2103" % celsius if valid else "--")

    def set_humidity(self, percent, valid=True):
        self.hum_label.setText("%.1f%%" % percent if valid else "--")

    def set_health(self, fault_count, offline_count):
        """健康指示：全部正常时不显示（不占视觉重量）。

        [2026-11-19 用户「间距可以去掉」] 空文本的 QLabel 仍被布局分到
        ~20px 宽 ⇒ 二维码徽章与温湿度之间夹一块空白 ⇒ 正常时整件隐藏。
        """
        if fault_count or offline_count:
            parts = []
            if fault_count:
                parts.append("故障%d" % fault_count)
            if offline_count:
                parts.append("离线%d" % offline_count)
            self._last_health = (int(fault_count or 0),
                                 int(offline_count or 0))
            # 末尾 ▾ = 「这里可以点开」（触摸屏没有 hover，必须给静态提示）。
            self.health.setText(" / ".join(parts) + " \u25be")
            self.health.setStyleSheet(
                "QLabel { color: #FFB4B4; background: transparent;"
                " font-size: 20px; font-weight: bold; }")
            self.health.setVisible(self._health_visible)
        else:
            self._last_health = (0, 0)
            # 全部正常时不占位（顶栏空间宝贵，异常才提示）。
            self.health.setText("")
            self.health.setVisible(False)
        self._sync_badge_boxes()

    def set_mode(self, auto, known=True):
        self._mode_auto = bool(auto)
        self._mode_known = bool(known)
        self._restyle_mode()
        # 模式变了，"自动运行"标签的可见性/含义也跟着变
        self._restyle_auto_state()

    def set_auto_running(self, running, known=True):
        """设置自动控制器运行状态。

        :param running: True=在跑 False=已停；known=False 时按"未知"显示。
        """
        self._auto_running = None if not known else bool(running)
        self._restyle_auto_state()

    def _restyle_auto_state(self):
        """自动运行标签的文案与配色。

        [手动模式下隐藏] 手动时"自动是否在跑"没有意义，留着只会占顶栏
        宝贵宽度（窄窗口最先被挤掉的就是这些坑位）。
        [「自动 · 已停止」是**正常默认态**，不是异常] 2026-11-05 订正：
        切到自动模式只代表"授权自动可以跑"，要真的跑还得人按一次启动。
        初版把它标成故障红，等于把正常待命说成异常，反而误导操作员。
        三种状态用颜色区分"要不要管"：橙=在跑、灰=待命/未知、红=不用。
        """
        if (not self._mode_visible or not self._mode_known
                or not self._mode_auto):
            self.auto_state.setVisible(False)
            return
        self.auto_state.setVisible(True)
        if self._auto_running is None:
            text, bg, fg = "自动 · 未知", "#5A6572", "#E0E0E0"
        elif self._auto_running:
            text, bg, fg = "自动 · 运行中", "#ED6C02", "#FFFFFF"
        else:
            # 已授权但没按启动：正常待命，中性灰（不是故障红）
            text, bg, fg = "自动 · 已停止", "#5A6572", "#E0E0E0"
        self.auto_state.setText(text)
        self.auto_state.setToolTip(
            "自动控制器的实际运行状态（不是模式开关的位置）。\n"
            "「自动 · 已停止」= 已授权自动但还没按过启动（正常待命）。\n"
            "切到自动模式只是授权，要真正自动运行需在「远端设置」按启动。")
        self.auto_state.setStyleSheet(
            "QLabel { background-color: %s; color: %s; border-radius: 3px;"
            " font-size: 18px; padding: 0 6px; }" % (bg, fg))

    def _restyle_mode(self):
        if not self._mode_known:
            text, bg, fg = "未知", "#5A6572", "#D0D0D0"
        elif self._mode_auto:
            text, bg, fg = "自动", "#ED6C02", "#FFFFFF"
        else:
            text, bg, fg = "手动", "#2E7D32", "#FFFFFF"
        self.mode_btn.setText(text)
        self.mode_btn.setStyleSheet(
            "QPushButton { background-color: %s; color: %s; border: none;"
            " border-radius: 4px; padding: 3px 10px; font-size: 18px;"
            " font-weight: bold; }"
            "QPushButton:hover { background-color: %s; }"
            % (bg, fg, theme.CLR_ACCENT_LINE))

    def set_mode_enabled(self, enabled):
        self.mode_btn.setEnabled(enabled)


# ============================================================================
#                              状态栏
# ============================================================================

class StatusBar(QWidget):
    """底部状态栏：黑底 28px，左侧状态文本 + 连接信息 + 右侧账户菜单。

    [不显示时钟 2026-11-06] 顶栏右上角已经有时间（TitleBar 的 clock/date），
    底部再来一个是重复占位。用户明确要求：「客户端顶部有显示时间了，底部
    不用显示时间了」。故这里只留状态消息与连接信息。

    [账户入口 2026-11-11] 右下角加可点「账号·角色 ▾」按钮，点击弹菜单
    （切换账户 / 退出登录）。位置对齐 C 端 `HsfStatusBar` 同日把账户从
    标题栏搬到状态栏右下角的口径（`root·管理员` / 未登录 `未登录`）。
    **标题栏右侧已 7 个元素**（时钟/温湿度/健康/模式钮/自动状态），源码
    记着两次「抢地方被裁」的实锅 ⇒ 不往顶栏加。
    `message` 有 stretch=1，左侧文本天然给右侧让位（等价 C 端保留宽 +
    ElideRight），不会挤没。
    """

    #: 账户菜单动作（MainWindow 接到后执行；控件本身不碰业务逻辑）。
    switchUserRequested = pyqtSignal()
    logoutRequested = pyqtSignal()

    def __init__(self, parent=None):
        QWidget.__init__(self, parent)
        self.setObjectName("HsfStatusBar")
        self.setFixedHeight(theme.STATUS_BAR_H)
        self.setAttribute(Qt.WA_StyledBackground, True)
        self.setStyleSheet(theme.status_bar_qss())

        lay = QHBoxLayout(self)
        lay.setContentsMargins(12, 0, 12, 0)
        lay.setSpacing(16)

        self.message = QLabel("就绪")
        lay.addWidget(self.message, 1)

        self.conn = QLabel("未连接")
        lay.addWidget(self.conn)

        # ---- 账户入口（右下角）----
        # [和 C 端同款三态] 未登录 / 账号·角色 / 只有账号；用 QPushButton
        # 而非 QLabel 是为了可点弹菜单（C 端目前只是只读自绘文本，本次
        # Python 端超出 C 端，AGENTS.md 已标注待拍板是否同步）。
        self.account_btn = QPushButton("未登录  ▾")
        self.account_btn.setObjectName("HsfAccountBtn")
        self.account_btn.setCursor(Qt.PointingHandCursor)
        self.account_btn.setFlat(True)
        self.account_btn.clicked.connect(self._show_account_menu)
        lay.addWidget(self.account_btn)

    # ---- 账户显示 / 菜单 ----

    def set_account(self, user, role_name="", logged_in=True):
        """刷新账户按钮文案（**同值早退**，配合 1Hz 兜底零脏区）。

        :param user: 登录账号（空 = 未登录）
        :param role_name: 角色显示名（如「管理员」），可空
        :param logged_in: 是否已连接（False 时强制显示「未登录」）
        """
        if not logged_in or not user:
            text = "未登录  ▾"
        else:
            text = ("%s·%s" % (user, role_name)) if role_name else str(user)
            text += "  ▾"
        if self.account_btn.text() != text:
            self.account_btn.setText(text)

    def account_text(self):
        """当前账户按钮文案（测试/诊断入口）。"""
        return self.account_btn.text()

    def _show_account_menu(self):
        """点账户按钮 → 弹菜单（Popup 语义：点别处自动收）。"""
        menu = QMenu(self)
        menu.addAction("切换账户", self.switchUserRequested.emit)
        menu.addAction("退出登录", self.logoutRequested.emit)
        # [在按钮下方弹] 状态栏贴着窗口底边，往上弹才不会被裁到屏外。
        pos = self.account_btn.mapToGlobal(
            QPoint(0, -menu.sizeHint().height()))
        menu.exec_(pos)

    # ---- 状态文本 ----

    def set_message(self, text):
        self.message.setText(text)

    def set_connection(self, text, ok=True):
        self.conn.setText(text)
        self.conn.setStyleSheet(
            "QLabel { color: %s; background: transparent; }"
            % ("#A8D8A8" if ok else "#FFB4B4"))


# ============================================================================
#                              导航面板
# ============================================================================

class NavPanel(QWidget):
    """左侧停靠导航：树形条目（父节点 + 缩进子节点），当前页常亮。

    与 C 端 HsfNavPanel 同源：条目来自同一棵树（pages.NAV_TREE），
    支持两级缩进、分组标题不可点、当前页高亮。

    [宽度/高度按字体实测 2026-11-22] 界面缩放 150% 时现场截图条目文字被
    面板右边界横向裁切：QApplication 字体是放大后的（15pt），面板宽度却
    仍是设计稿的固定 176px，而 **QPushButton 不会自动省略号**（超宽直接
    裁字）。⇒ 面板最小/首选宽度与条目高度一律由 QFontMetrics 按**实际
    字体**实测，不再假设某个固定像素能装下文字。
    """

    navigate = pyqtSignal(int)

    # ---- 度量常量（与 nav_panel_qss / 条目内联 QSS 同源，改一处必须同步）----
    #: 条目左右内边距（px，= nav_panel_qss 的 `padding: 8px 12px` 左右值）。
    _ITEM_PAD_H = 12
    #: 条目上下内边距（px，= nav_panel_qss 的 `padding: 8px 12px` 上下值）。
    _ITEM_PAD_V = 8
    #: 二级条目的每级缩进（px；内联 QSS 里按 `indent * 2` 叠加）。
    _CHILD_INDENT = 12
    #: 面板内容布局左右边距（px，= setContentsMargins(6, 4, 6, 8) 的左右值）。
    _CONTENT_MARGIN_X = 6
    #: 宽度余量（px）：留一点防选中态 bold 增宽与亚像素取整累积。
    _WIDTH_SLACK = 8
    #: 分组标题字号（px）。**必须与构造里内联 QSS 的 `font-size: 18px`
    #: 同值**——宽度按字体实测，量的时候若用条目字体（更小）就会少算。
    _GROUP_FONT_PX = 18

    def __init__(self, tree, parent=None):
        """tree: [(caption, page_index, child_of), ...] —— -1 表示顶层。"""
        QWidget.__init__(self, parent)
        self.setObjectName("HsfNavPanel")
        self.setAttribute(Qt.WA_StyledBackground, True)
        self.setStyleSheet(theme.nav_panel_qss())
        self.setMinimumWidth(theme.NAV_MIN_W)

        outer = QVBoxLayout(self)
        outer.setContentsMargins(0, 0, 0, 0)
        outer.setSpacing(0)

        title = QLabel("导航")
        title.setObjectName("HsfNavTitle")
        outer.addWidget(title)

        content = QWidget()
        content.setObjectName("HsfNavContent")
        self._lay = QVBoxLayout(content)
        self._lay.setContentsMargins(6, 4, 6, 8)
        self._lay.setSpacing(2)

        # [2026-11-22 高缩放下窗口矮 ⇒ 条目必须可滚，不能被压扁重叠]
        # 条目高度按字体实测（1.5× 时约 48px）后，18 条合计 ~860px；
        # 窗口一矮（现场 ~560px 高），QVBoxLayout 把按钮压到最小高以下
        # ⇒ 文字上下互相叠、右边被面板裁掉（用户截图）。包一层滚动区后
        # 条目保持实测高度，装不下就出现竖向滚动条。
        scroll = QScrollArea()
        scroll.setObjectName("HsfNavScroll")
        scroll.setWidgetResizable(True)
        scroll.setFrameShape(QFrame.NoFrame)
        scroll.setHorizontalScrollBarPolicy(Qt.ScrollBarAlwaysOff)
        scroll.setVerticalScrollBarPolicy(Qt.ScrollBarAsNeeded)
        scroll.setStyleSheet(
            "QScrollArea#HsfNavScroll { background: transparent;"
            " border: none; }")
        scroll.setWidget(content)
        outer.addWidget(scroll, 1)

        # [导航触摸拖动 2026-11-23 用户口径「导航支持下触摸拖动，移动端手机
        #  那种」] 面板本来就是 QScrollArea（条目超一屏有滚动条），但板端
        # 触摸屏上"拖不动/松手即停" ⇒ 挂项目既有的 FlickScroller
        # （flick.py：原生触摸拖动 + 自实现惯性；PyQt5 不导出 QScroller）。
        # 事件来源：手指按在条目按钮上 → QAbstractButton 不处理触摸 ⇒
        # 触摸事件沿父链冒泡到视口 ⇒ 视口上的过滤器收得到（与页面滚动同路）。
        # [误点抑制] 触摸拖动后系统会补一对合成鼠标 press/release，按钮会
        # 照常发 clicked ⇒ 松手就误点"正拖过的那一项"。⇒ 拖动结束后 250ms
        # 内忽略条目点击（正常点按不会紧跟在一个拖动后 250ms 内；比"只吞
        # 一次"稳，不依赖合成事件与 TouchEnd 的先后顺序）。
        from .flick import FlickScroller
        self._nav_drag_guard = False
        self._flick = FlickScroller(
            scroll,
            on_drag_begin=self._nav_drag_begin,
            on_drag_end=self._nav_drag_end)

        self._buttons = []
        #: 与 _buttons 同序的缩进（px，0=一级 / 12=二级）。
        #: [为什么单独一条列表] `_buttons` 的 (page_index, btn) 二元组形状
        #: 是回归锁（test_hsf_regression §30）直接解包依赖的契约，不能改成
        #: 三元组；缩进只在宽度实测里用，平行存一份即可。
        self._indents = []
        self._current = -1

        for caption, page_index, child_of in tree:
            btn = QPushButton(caption)
            btn.setObjectName("HsfNavItem")
            btn.setCursor(Qt.PointingHandCursor)
            # 缩进：二级条目左移出层级感（C 端同款层级缩进口径）。
            # [注意] 这个 12px 基础值必须与 _ITEM_PAD_H 一致（宽度实测按
            # 「_ITEM_PAD_H + 缩进」算左侧占用）。
            indent = self._CHILD_INDENT if child_of >= 0 else 0
            if page_index < 0:
                # 分组标题：不可点，只是视觉分隔。
                btn.setEnabled(False)
                btn.setStyleSheet(
                    "QPushButton#HsfNavItem { color: #8B98A5; border: none;"
                    " background: transparent; text-align: left;"
                    " padding-left: %dpx; font-size: %dpx; }"
                    % (self._ITEM_PAD_H + indent * 2, self._GROUP_FONT_PX))
            else:
                btn.setStyleSheet(
                    "QPushButton { text-align: left; padding-left: %dpx; }"
                    % (self._ITEM_PAD_H + indent * 2))
                idx = page_index
                btn.clicked.connect(lambda _checked=False, i=idx:
                                    self._on_item_clicked(i))
            # [tooltip 兜底] 用户把分割条拖到极窄时按钮不会省略号、直接裁字
            # ⇒ 整条文本进 tooltip。**只是兜底**，不是"修好"——面板宽度已
            # 按字体实测给足（见 _measure_preferred_width）。
            btn.setToolTip(caption)
            # [合成鼠标事件过滤 2026-11-24] 触摸拖动后的合成 click 由这里吞掉；
            # 比 250ms 时间闸精确（时间闸会把"拖完紧接着真点一下"一起吞掉，
            # 用户实报「导航点远端设置打不开、先切主界面再点就能开」）。
            btn.installEventFilter(self)
            self._lay.addWidget(btn)
            self._buttons.append((page_index, btn))
            self._indents.append(indent)

        self._lay.addStretch(1)

        # 面板首选宽度按**实际字体**实测（条目已全部建好 ⇒ 字体/metrics
        # 都能取到真实值），minimumWidth 取实测值与设计下限的较大者。
        self._preferred_width = self._measure_preferred_width()
        self.setMinimumWidth(max(theme.NAV_MIN_W, self._preferred_width))
        self.set_compact(False)

    # ---- 字体实测（宽度/高度）----

    def _item_font(self, btn, page_index):
        """条目**实际渲染**用的字体。

        分组标题的内联 QSS 把字号钉成 18px（不是应用字体）⇒ 必须单独
        构造一个 pixelSize=18 的字体来量，否则量出来比实际显示窄。
        """
        font = QFont(btn.font())
        if page_index < 0:
            font.setPixelSize(self._GROUP_FONT_PX)
        return font

    def _item_height(self, btn, page_index, compact):
        """条目高度 = max(设计稿基准高, 字体行高 + 上下内边距)。

        [为什么必须加 padding] QSS 的 padding 占**盒内**空间，文字可画
        区域 = 高度 - 上下各 8px；字体行高超过「基准高 - 16」时写死高度
        就把字上下削掉（缩放 1.5× 时行高约 28px ⇒ 需要 44px）。
        """
        base = theme.NAV_ITEM_H_MOBILE if compact else theme.NAV_ITEM_H
        fm = QFontMetrics(self._item_font(btn, page_index), btn)
        return max(base, fm.height() + 2 * self._ITEM_PAD_V)

    # ---- 导航触摸拖动：误点抑制（见 __init__ 里 FlickScroller 的注释）----
    def _nav_drag_begin(self):
        self._nav_drag_guard = True
        # 拖动开始就把闸拉起来（松手后还有合成 click 会来）。

    def _nav_drag_end(self):
        # [250ms 窗口] 覆盖"合成鼠标 release → clicked"这段；正常点按不会
        # 紧跟在拖动之后 ⇒ 不会误伤真点击。
        QTimer.singleShot(250, self._nav_guard_clear)

    def _nav_guard_clear(self):
        self._nav_drag_guard = False

    def eventFilter(self, obj, event):
        """导航条目上的**合成鼠标事件**过滤（触摸拖动后的误点）。

        [为什么不用 250ms 时间闸] 旧实现拖动结束后 250ms 内一律吞 clicked
        —— 板端用户"拖到远端设置 → 松手立刻点"时真点击也被吞，表现为
        **导航点远端设置没反应，先点主界面再点就能开**（2026-11-24 实报）。
        Qt 触摸拖动会在 TouchEnd 后补一对 `MouseEventSynthesizedByQt`
        的 press/release；这里只吞这一对，并借 release 立即解除 guard
        （新的一次真点 = 新 touch 序列，不会带这对合成事件）。
        """
        et = event.type()
        if et in (QEvent.MouseButtonPress, QEvent.MouseButtonRelease,
                  QEvent.MouseButtonDblClick):
            synth = (event.source() == Qt.MouseEventSynthesizedByQt)
            if self._nav_drag_guard and synth:
                if et == QEvent.MouseButtonRelease:
                    # 拖动的合成 release 已吞掉 ⇒ guard 使命完成。
                    self._nav_drag_guard = False
                return True
            if not synth:
                # 真鼠标按下/松手：不是拖动产生的，guard 立刻失效。
                self._nav_drag_guard = False
        return QWidget.eventFilter(self, obj, event)

    def _on_item_clicked(self, index):
        if getattr(self, "_nav_drag_guard", False):
            return                       # 刚拖过：这次 click 是合成误点
        self.navigate.emit(index)

    def _measure_preferred_width(self):
        """按实际字体算出「完整放得下所有条目」的面板宽度（px）。

        组成：条目文本宽 + 左 padding（一级 12px；二级另加 24px 缩进）
        + 右 padding 12px，再叠加内容布局左右边距 6+6px 与 8px 余量。

        [为什么选中态也按 bold 量] `QPushButton#HsfNavItem:checked` 是
        `font-weight: bold`，加粗会把文字加宽几像素 ⇒ 按常规体量出来的
        宽度在「该页一选中」时仍可能裁字。
        """
        need = 0
        for (page_index, btn), indent in zip(self._buttons, self._indents):
            font = self._item_font(btn, page_index)
            bold = QFont(font)
            bold.setBold(True)
            caption = btn.text()
            text_w = max(
                QFontMetrics(font, btn).horizontalAdvance(caption),
                QFontMetrics(bold, btn).horizontalAdvance(caption))
            need = max(need, text_w + self._ITEM_PAD_H + indent * 2
                       + self._ITEM_PAD_H)
        # 竖向滚动条出现时占内容宽 ⇒ 预留 theme.SCROLL_W，否则最长条目会被
        # 滚动条压掉几个像素（20+px 的触摸滚动条尤其明显）。
        return (need + 2 * self._CONTENT_MARGIN_X + self._WIDTH_SLACK
                + theme.SCROLL_W)

    def preferred_width(self):
        """面板按字体实测得出的**首选宽度**（ChromeFrame 初始化分割条用）。"""
        return self._preferred_width

    def set_current(self, page_index):
        """高亮当前页条目。"""
        if self._current == page_index:
            return
        self._current = page_index
        for idx, btn in self._buttons:
            if idx < 0:
                continue
            btn.setChecked(idx == page_index)

    def set_compact(self, compact):
        """紧凑形态：条目加高（触控友好），高度仍按当前字体实测。

        [为什么不再写死 40/44] 缩放 1.5× 时字体行高约 28px、加上下 8+8
        内边距需要 44px，写死 40px 会把字削掉；紧凑态同理随字体走。
        """
        for page_index, btn in self._buttons:
            btn.setFixedHeight(self._item_height(btn, page_index, compact))


# ============================================================================
#                              主窗三段式骨架
# ============================================================================

class ChromeFrame(QWidget):
    """三段式主窗骨架：顶部标题栏 + 中部（导航 | 堆栈）+ 底部状态栏。

    中部用 QSplitter 承载「导航面板 | 页面堆栈」，与 C 端
    XSplitter 的口径一致（拖拽把手宽 8px，可改导航宽）。
    """

    def __init__(self, title, nav_tree, parent=None):
        QWidget.__init__(self, parent)
        # [为什么要 objectName + ID 选择器] 用无 ID 的 `background-color`
        # 会**级联到所有子控件**（Qt 样式表按控件树向下继承），把标题栏、
        # 导航、卡片的底色全刷成页面灰——之前截图里顶栏发灰就是这个原因。
        self.setObjectName("HsfChrome")
        self.setStyleSheet(
            "QWidget#HsfChrome { background-color: %s; }" % theme.COLOR_PAGE_BG)

        outer = QVBoxLayout(self)
        outer.setContentsMargins(0, 0, 0, 0)
        outer.setSpacing(0)

        self.title_bar = TitleBar()
        outer.addWidget(self.title_bar)
        self.title_bar.set_title(title)

        self.splitter = QSplitter(Qt.Horizontal)
        self.splitter.setHandleWidth(theme.SPLITTER_HANDLE_W)
        self.splitter.setChildrenCollapsible(False)

        self.nav = NavPanel(nav_tree)
        self.splitter.addWidget(self.nav)

        self.stack_host = QWidget()
        self.stack_host.setObjectName("HsfStackHost")
        self.stack_host.setStyleSheet(
            "QWidget#HsfStackHost { background-color: %s; }"
            % theme.COLOR_PAGE_BG)
        self.stack_layout = QVBoxLayout(self.stack_host)
        # [10→6 2026-11-12] 内容区外边距收窄，给页面腾一屏高度。
        self.stack_layout.setContentsMargins(6, 6, 6, 6)
        self.stack_layout.setSpacing(0)
        self.splitter.addWidget(self.stack_host)

        self.splitter.setStretchFactor(0, 0)
        self.splitter.setStretchFactor(1, 1)
        # [导航宽度按字体实测 2026-11-22] 固定 176px 在界面缩放 1.5× 时装
        # 不下条目文字（QPushButton 直接裁字，现场截图即此）⇒ 取设计缺省
        # 宽与面板实测首选宽度的较大者；面板自身的 minimumWidth 同样已是
        # 实测值（拖窄也拖不到裁字的宽度）。
        self.splitter.setSizes(
            [max(theme.NAV_DEFAULT_W, self.nav.preferred_width()), 1100])
        outer.addWidget(self.splitter, 1)

        self.status_bar = StatusBar()
        outer.addWidget(self.status_bar)

    def set_page_widget(self, widget):
        """把页面控件装进内容区（旧页面由调用方删除）。"""
        while self.stack_layout.count():
            item = self.stack_layout.takeAt(0)
            w = item.widget()
            if w is not None:
                w.setParent(None)
        self.stack_layout.addWidget(widget)

    def set_nav_visible(self, visible):
        self.nav.setVisible(visible)
