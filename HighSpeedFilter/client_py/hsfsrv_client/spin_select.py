# -*- coding: utf-8 -*-
"""微调框输入守卫：点击/触摸全选 + 键盘输入永远落在数字区。

[两个实锅，2026-12-04 用户「微调框数字用键盘输入无效，一失去焦点就恢复
原始数值了，只有微调框左右的加减符号可以修改数值」]
  ① **光标落在后缀之后**：带 `setSuffix(" ms")` 的 QSpinBox，双击/连点两次
    / 点击文字右侧空白，QLineEdit 会把光标放到文本末尾（后缀 " ms" 之后）。
    此后每敲一个数字都被 QSpinBox 的校验器整段判非法 ⇒ **按键被静默丢弃**
    ⇒ 看起来"键盘输入无效"；失焦时文本按 value 重绘 ⇒ "恢复原始数值"。
    只有加减按钮还能改数（它们不走文本校验）。
  ② **全角数字**：中文输入法处于全角模式时提交 ０-９（U+FF10..FF19），
    校验器同样整段拒绝。用户看起来一样是"打不进"。

[修法] 应用级事件过滤器（一次装好全窗口生效）：
  · MouseButtonPress / **MouseButtonDblClick** / TouchBegin ⇒ 全选数字区
    （[为什么双击也要] Qt 把第二次按下派发成 MouseButtonDblClick，只挂
    press 会漏；而 QLineEdit 的双击默认行为是选词/放光标到末尾，正好把
    选区和光标都搞坏 ⇒ 必须覆盖）。
  · KeyPress 数字/小数点/正负号：若当前没有选区且光标在**数字区之外**
    （落在后缀里或后缀之后）⇒ 先 selectAll 再放行 ⇒ 按键替换整个数值。
    光标本来就在数字区内时不干预（保留逐位编辑）。
  · KeyPress / InputMethod 提交全角数字 ⇒ 归一化成半角再插入。
  · 其余事件一律放行（本过滤器只"追加"行为，不改默认语义）。

[为什么挂在 QApplication 上] 微调框遍布各页（采集周期/变频器/自动配置/
阈值…），逐控件安装会漏；一次装好全窗口生效。过滤器不持 Python 引用 ⇒
必须由 app 强引用（见 install），退出前 uninstall（UAF，见 __main__）。
"""

from PyQt5.QtCore import QObject, QEvent, QTimer
from PyQt5.QtWidgets import QAbstractSpinBox, QWidget

#: 向上找 spinbox 的层数上限（filter 挂在 app 上，收到的 obj 可能是
#: spinbox 内部的 lineEdit 或外壳层的子控件；三层足以归位，再多就是
#: 别的控件树了）。
_PARENT_HOPS = 3

#: 全角 ０-９ ⇒ 半角（中文输入法全角模式提交的就是这些码位）。
_FULLWIDTH_DIGITS = {0xFF10 + i: 0x30 + i for i in range(10)}

#: 会引发"替换整个数值"的字符：数字、小数点、正负号。
_NUMERIC_CHARS = set("0123456789.-+")


def _normalize_fullwidth(text):
    """全角数字 → 半角；其余字符原样。"""
    if not text:
        return text
    out = []
    changed = False
    for ch in text:
        code = _FULLWIDTH_DIGITS.get(ord(ch))
        if code is None:
            out.append(ch)
        else:
            out.append(chr(code))
            changed = True
    return "".join(out) if changed else text


class SpinSelectAllFilter(QObject):
    """应用级过滤器：点击/触摸全选 + 键盘输入保证落在数字区。"""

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

    @staticmethod
    def _numeric_span(spin):
        """当前文本里**数字区**的 [start, end)（不含 prefix/suffix）。

        [为什么要算] 光标落在 end 之后（后缀里/之后）时按键会被校验器整段
        拒绝 ⇒ 必须先把光标拉回数字区，靠 selectAll 做替换语义。
        """
        editor = spin.lineEdit()
        if editor is None:
            return 0, 0
        text = editor.text()
        pre = spin.prefix() or ""
        suf = spin.suffix() or ""
        start = len(pre) if pre and text.startswith(pre) else 0
        end = len(text) - len(suf) if suf and text.endswith(suf) else len(text)
        return start, max(start, end)

    def _select_all_later(self, spin):
        """全选（异步：必须晚于 Qt 默认的放光标处理）。

        MouseButtonPress 的默认处理会清选区 ⇒ 同步 selectAll 会被它清掉，
        故排到事件队列尾（singleShot(0)）。
        """
        QTimer.singleShot(0, spin.selectAll)

    def eventFilter(self, obj, event):
        # [getattr 兜底] 老 PyQt5 构建缺 TouchBegin/DblClick 时不炸。
        etype = event.type()
        press = QEvent.MouseButtonPress
        dbl = getattr(QEvent, "MouseButtonDblClick", None)
        touch = getattr(QEvent, "TouchBegin", None)

        # ---- 1) 按下类事件：全选数字区（含双击）----
        if etype == press or (dbl is not None and etype == dbl) or \
                (touch is not None and etype == touch):
            spin = self._resolve_spin(obj)
            if (spin is not None and spin.isEnabled()
                    and not spin.isReadOnly()):
                self._select_all_later(spin)
            return False

        # ---- 2) 键盘：全角归一化 + 保证落在数字区 ----
        if etype == QEvent.KeyPress:
            spin = self._resolve_spin(obj)
            if spin is None or not spin.isEnabled() or spin.isReadOnly():
                return False
            editor = spin.lineEdit()
            if editor is None:
                return False
            text = event.text()
            if not text:
                return False
            norm = _normalize_fullwidth(text)

            # 全角数字：归一化后手工插入（替换选区/整个数值），吞掉原事件
            # （原字符会被校验器拒，放行等于什么都不会发生）。
            #
            # [两条纪律]
            #   ① 光标在数字区内（逐位编辑）⇒ **原地插入**，不能每次都
            #      selectAll——否则连打 "６００" 变成逐字符覆盖，最终只剩
            #      最后一位（实测打成 "0 ms"）。
            #   ② 插入后必须把光标放回插入点之后：QSpinBox 在文本被改写后
            #      会把光标挪到末尾（后缀 " ms" 之后）⇒ 下一个字符又被判
            #      "在数字区外" ⇒ 又被全选覆盖。
            if norm != text:
                if not editor.hasSelectedText():
                    start, end = self._numeric_span(spin)
                    if not (start <= editor.cursorPosition() <= end):
                        spin.selectAll()        # 光标在数字区外 ⇒ 替换整值
                pos = (editor.selectionStart()
                       if editor.hasSelectedText() else editor.cursorPosition())
                editor.insert(norm)
                try:
                    editor.setCursorPosition(
                        min(pos + len(norm), len(editor.text())))
                except (AttributeError, RuntimeError):
                    pass
                return True

            # 半角数字/小数点/正负号：光标不在数字区 ⇒ 先全选，让这一键
            # 替换整个数值（否则会被校验器静默丢弃）。
            if norm[0] in _NUMERIC_CHARS:
                start, end = self._numeric_span(spin)
                if not editor.hasSelectedText() and not (
                        start <= editor.cursorPosition() <= end):
                    spin.selectAll()
            return False

        # ---- 3) 输入法提交：全角数字归一化 ----
        if etype == QEvent.InputMethod:
            spin = self._resolve_spin(obj)
            if spin is None or not spin.isEnabled() or spin.isReadOnly():
                return False
            editor = spin.lineEdit()
            if editor is None:
                return False
            try:
                commit = event.commitString()
            except (AttributeError, RuntimeError):
                return False
            norm = _normalize_fullwidth(commit)
            if norm != commit:
                if not editor.hasSelectedText():
                    spin.selectAll()
                editor.insert(norm)
                return True                  # 原提交串会被校验器拒，吞掉
            return False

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
