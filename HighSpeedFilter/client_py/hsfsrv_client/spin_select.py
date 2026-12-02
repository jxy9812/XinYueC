# -*- coding: utf-8 -*-
"""微调框点击/触摸即全选：QSpinBox / QDoubleSpinBox 按下即选中全部文本。

[为什么需要] Windows 上点进微调框默认只把光标放到位，用户想改一个数得
先手动全选（Ctrl+A）或反复退格；触摸屏上更麻烦（没有 Ctrl 键）。板端
软键盘路径早已在按下时 selectAll，桌面鼠标/触摸没这条待遇。这里挂**应用级**
事件过滤器，一次装好全窗口生效。

[为什么 singleShot(0)] Qt 默认的 MouseButtonPress 处理（放光标 / 清选区）
发生在事件过滤器返回**之后**；同步调 selectAll 会被默认处理清掉
（同 pages_other._SpecialValueSelectAll 与 softkeyboard 的既有口径）——
必须等这一轮事件派发完再全选。
"""

from PyQt5.QtCore import QObject, QEvent, QTimer
from PyQt5.QtWidgets import QAbstractSpinBox, QWidget

#: 向上找 spinbox 的层数上限（filter 挂在 app 上，收到的 obj 可能是
#: spinbox 内部的 lineEdit 或外壳层的子控件；三层足以归位，再多就是
#: 别的控件树了）。
_PARENT_HOPS = 3


class SpinSelectAllFilter(QObject):
    """应用级过滤器：MouseButtonPress / TouchBegin ⇒ 目标微调框全选。"""

    def _resolve_spin(self, obj):
        """把事件对象归位到微调框：obj 本身是 QAbstractSpinBox 直接用，
        否则向上找至多三层 parentWidget；找不到返回 None（放行）。"""
        spin = obj if isinstance(obj, QAbstractSpinBox) else None
        if spin is not None:
            return spin
        w = obj.parentWidget() if isinstance(obj, QWidget) else None
        for _ in range(_PARENT_HOPS):
            if w is None:
                break
            if isinstance(w, QAbstractSpinBox):
                return w
            w = w.parentWidget()
        return None

    def eventFilter(self, obj, event):
        # [getattr 兜底] 老 PyQt5 构建缺 TouchBegin 时不炸（少装一个事件
        # 类型而已，MouseButtonPress 仍在）。
        press = QEvent.MouseButtonPress
        touch = getattr(QEvent, "TouchBegin", None)
        etype = event.type()
        if etype == press or (touch is not None and etype == touch):
            spin = self._resolve_spin(obj)
            if (spin is not None and spin.isEnabled()
                    and not spin.isReadOnly()):
                # 必须晚于 Qt 默认放光标：singleShot(0) 排到事件队列尾，
                # 否则选区被默认处理清掉。
                QTimer.singleShot(0, spin.selectAll)
        # 永远放行：本过滤器只"追加"全选，不改任何默认行为。
        return False


def install(app):
    """装到应用上（全窗口生效）；过滤器本体留在 app 上防被回收。"""
    f = SpinSelectAllFilter(app)
    app.installEventFilter(f)
    # [强引用] 过滤器没有别的持有者，交给 Python GC 就静默失效。
    app._hsf_spin_select_filter = f
    return f


def uninstall(app):
    """摘掉过滤器（退出期必摘：app 拆卸后过滤器悬空会 UAF）。"""
    f = getattr(app, "_hsf_spin_select_filter", None)
    if f is not None:
        app.removeEventFilter(f)
    app._hsf_spin_select_filter = None
