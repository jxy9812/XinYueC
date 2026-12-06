# -*- coding: utf-8 -*-
"""标题栏**徽章长按拖拽排序**（2026-12-04 用户口径）。

[交互]
======
* 电源 / 相机 / 二维码三个徽章支持**长按 600ms** 起拖；
* 拖到标题**左半边** ⇒ 进左侧徽章组（从左到右排序）；
* 拖到标题**右半边** ⇒ 进右侧徽章组（从右到左排序，右端是第 0 位）；
* 中间留给 logo + 产品名（两组徽章分居标题两侧，不占标题中央）；
* 拖拽时：原位置变淡（留出空位），目标位置出现**虚线空槽**（图标+名字
  的落点），手指下方跟一个白色**图标 + 名字**小药丸；
* 松手 ⇒ 落位并本地持久化；松手在空白/原位置 ⇒ 不变。

[为什么不像看板卡那样用顶层快照] 2026-11-24 的实锅：顶层 Qt.ToolTip
快照在页面切走后收不到松手 ⇒ 永不关闭。这里全部是 **TitleBar 的子控件**
（幽灵/空槽都挂在标题栏上），随窗口隐藏/销毁，不可能留下悬浮窗。

[鼠标 + 触摸] 与 card_dnd 同思路：事件过滤器装在标题栏/两个徽章组/每个
徽章上；鼠标靠隐式抓取，触摸按 TouchBegin 的 screenPos 命中徽章。长按前
移动超过 10px 视为点击/滑动，不进入拖拽。
"""

import os
import sys
import time

from PyQt5.QtCore import (QAbstractAnimation, QEasingCurve, QEvent, QObject,
                          QPoint, QRectF, QTimer, QPropertyAnimation, Qt)
from PyQt5.QtGui import QColor, QPainter, QPen, QPixmap
from PyQt5.QtWidgets import (QFrame, QGraphicsOpacityEffect, QHBoxLayout,
                             QLabel, QWidget)

#: 排障开关（HSF_TITLE_DND_DEBUG=1 时向 stderr 打触摸路由日志）。
_DND_DEBUG = bool(os.environ.get("HSF_TITLE_DND_DEBUG"))


def _dbg(msg):
    if _DND_DEBUG:
        print("[title-dnd]", msg, file=sys.stderr, flush=True)

#: 长按进入拖拽的时长（ms）。500ms 是移动端长按的常见口径；看板卡仍 600。
LONG_PRESS_MS = 500
#: 鼠标长按前允许的手抖位移（px）。
MOVE_TOLERANCE_PX = 10
#: 触摸长按前允许的抖动（px）。手指按住时 10px 太容易超（实机反馈"长按
#: 拖不动"），放宽到 24px；超过仍视为滑动/点击，不进入拖拽。
TOUCH_TOLERANCE_PX = 24
#: 拖拽结束后的点击抑制窗口（ms）。
CLICK_SUPPRESS_MS = 350


def _badge_icon_pixmap(badge, size=24):
    """把徽章的白线图标贴到深蓝圆底上（幽灵药丸左侧的小图标）。"""
    src = badge.grab()
    ratio = 2
    pm = QPixmap(size * ratio, size * ratio)
    pm.fill(Qt.transparent)
    p = QPainter(pm)
    p.setRenderHint(QPainter.Antialiasing, True)
    p.scale(ratio, ratio)
    p.setPen(Qt.NoPen)
    p.setBrush(QColor("#1F4E79"))
    p.drawEllipse(QRectF(0.0, 0.0, float(size), float(size)))
    if not src.isNull():
        p.drawPixmap(3, 3, size - 6, size - 6, src)
    p.end()
    pm.setDevicePixelRatio(ratio)
    return pm


def _text_icon_pixmap(kind, size=24):
    """文字类元素（时钟/模式/健康/温湿度）的白色线稿小图标。"""
    ratio = 2
    pm = QPixmap(size * ratio, size * ratio)
    pm.fill(Qt.transparent)
    p = QPainter(pm)
    p.setRenderHint(QPainter.Antialiasing, True)
    p.scale(ratio, ratio)
    p.setPen(Qt.NoPen)
    p.setBrush(QColor("#1F4E79"))
    p.drawEllipse(QRectF(0.0, 0.0, float(size), float(size)))
    pen = QPen(QColor("#FFFFFF"))
    pen.setWidthF(1.8)
    pen.setCapStyle(Qt.RoundCap)
    p.setPen(pen)
    p.setBrush(Qt.NoBrush)
    if kind == "clock":
        p.drawEllipse(QRectF(6.0, 6.0, 12.0, 12.0))
        p.drawLine(QPoint(12, 8), QPoint(12, 12))
        p.drawLine(QPoint(12, 12), QPoint(15, 14))
    elif kind == "mode":
        p.drawRoundedRect(QRectF(4.0, 9.0, 16.0, 7.0), 3.5, 3.5)
        p.setBrush(QColor("#FFFFFF"))
        p.setPen(Qt.NoPen)
        p.drawEllipse(QRectF(14.0, 10.0, 5.0, 5.0))
    elif kind == "health":
        p.drawLine(QPoint(12, 6), QPoint(12, 18))
        p.drawLine(QPoint(6, 12), QPoint(18, 12))
    elif kind == "th":
        p.drawLine(QPoint(12, 6), QPoint(12, 14))
        p.setBrush(QColor("#FFFFFF"))
        p.setPen(Qt.NoPen)
        p.drawEllipse(QRectF(8.5, 13.0, 7.0, 7.0))
    else:
        for y in (8, 12, 16):
            p.drawLine(QPoint(7, y), QPoint(17, y))
    p.end()
    pm.setDevicePixelRatio(ratio)
    return pm


class TitleBadgeDragController(QObject):
    """管理标题栏徽章的长按拖拽 / 左右分组 / 顺序回调。"""

    def __init__(self, host, title_box, badges, names,
                 left_box, left_lay, right_box, right_lay,
                 on_layout_changed, parent=None, badge_ids=None):
        QObject.__init__(self, parent)
        self._host = host
        self._title_box = title_box
        self._badges = dict(badges)
        self._names = dict(names)
        #: 有「位图徽章原图」的 id（其余用文字类线稿图标）。
        self._badge_ids = set(badge_ids or ())
        self._ghost_anim = None
        self._left_box = left_box
        self._left_lay = left_lay
        self._right_box = right_box
        self._right_lay = right_lay
        self._on_layout_changed = on_layout_changed
        self._press_id = None
        self._press_pos = QPoint()
        self._last_pos = QPoint()
        self._press_touch_id = None
        self._mouse_down = False
        self._dragging = False
        self._source_lay = None
        self._slot = None
        self._ghost = None
        self._suppress_until = 0.0
        self._timer = QTimer(self)
        self._timer.setSingleShot(True)
        self._timer.setInterval(LONG_PRESS_MS)
        self._timer.timeout.connect(self._maybe_start_drag)
        # 兜底收口：触摸屏 TouchEnd 可能丢（滚动/切页/系统手势）。
        self._safety = QTimer(self)
        self._safety.setSingleShot(True)
        self._safety.setInterval(15000)
        self._safety.timeout.connect(self.cancel)
        self._install_filters()

    # ---- 生命周期 ----
    def _install_filters(self):
        targets = [self._host, self._title_box, self._left_box,
                   self._right_box]
        for item in self._badges.values():
            targets.append(item)
            # 文字类元素的鼠标/触摸事件先到**子控件**（模式按钮、时钟/温湿度
            # 的 QLabel）⇒ 子控件也必须挂过滤器，否则长按根本看不到。
            try:
                targets.extend(item.findChildren(QWidget))
            except RuntimeError:
                continue
        self._watched = []
        for widget in targets:
            try:
                widget.installEventFilter(self)
                self._watched.append(widget)
            except RuntimeError:
                continue

    def detach(self, *_args):
        self._timer.stop()
        self._safety.stop()
        self.cancel()
        for widget in list(getattr(self, "_watched", [])):
            try:
                widget.removeEventFilter(self)
            except RuntimeError:
                pass
        self._watched = []

    # ---- 查询/测试入口 ----
    def is_dragging(self):
        return self._dragging

    def just_dragged(self):
        return time.monotonic() < self._suppress_until

    def press_badge(self, badge_id):
        badge = self._badges.get(badge_id)
        if badge is None:
            return False
        self._begin(badge_id, badge.mapToGlobal(badge.rect().center()), None)
        return True

    def force_long_press(self):
        self._maybe_start_drag()

    def drag_to_global(self, pos):
        self._move(pos)

    def drop(self):
        self._finish(self._last_pos)

    def cancel(self):
        self._restore_source()
        self._reset_press()
        self._safety.stop()
        self._dragging = False
        self._source_lay = None
        self._clear_visuals()

    # ---- 命中/布局 ----
    def _visible(self):
        try:
            return bool(self._host is not None and self._host.isVisible())
        except RuntimeError:
            return False

    def _layout_of(self, widget):
        if widget is None:
            return None
        for lay in (self._left_lay, self._right_lay):
            try:
                if lay.indexOf(widget) >= 0:
                    return lay
            except RuntimeError:
                continue
        return None

    def _badge_of(self, widget):
        if widget is None:
            return None
        for bid, badge in self._badges.items():
            try:
                if widget is badge or badge.isAncestorOf(widget):
                    return bid
            except RuntimeError:
                continue
        return None

    def _badge_at_global(self, pos):
        for bid, badge in self._badges.items():
            try:
                if not badge.isVisible():
                    continue
                if badge.rect().contains(badge.mapFromGlobal(pos)):
                    return bid
            except RuntimeError:
                continue
        return None

    def _side_for(self, pos):
        """指针在标题中央 logo/名字的左侧还是右侧。"""
        try:
            center = self._title_box.mapToGlobal(
                QPoint(self._title_box.width() // 2, 0)).x()
            if self._title_box.width() > 0:
                return "left" if pos.x() < center else "right"
        except RuntimeError:
            pass
        try:
            mid = self._host.mapToGlobal(
                QPoint(self._host.width() // 2, 0)).x()
        except RuntimeError:
            mid = 0
        return "left" if pos.x() < mid else "right"

    def _layout_for_side(self, side):
        return self._left_lay if side == "left" else self._right_lay

    def _box_for_side(self, side):
        return self._left_box if side == "left" else self._right_box

    def _visual_insert_index(self, lay, pos, exclude):
        """按卡片中心 x 求布局插入位（含被拖徽章自身，排除空槽）。"""
        index = 0
        for i in range(lay.count()):
            widget = lay.itemAt(i).widget()
            # 隐藏徽章宽度 0，不能参与视觉插入位计算（否则会多算一位）。
            if widget is None or widget is exclude or widget.isHidden():
                continue
            try:
                center = widget.mapToGlobal(widget.rect().center()).x()
            except RuntimeError:
                continue
            if center < pos.x():
                index += 1
        return index

    # ---- 状态机 ----
    def _begin(self, badge_id, pos, touch_id):
        self._timer.stop()
        self._press_id = badge_id
        self._press_pos = QPoint(pos)
        self._last_pos = QPoint(pos)
        self._press_touch_id = touch_id
        self._timer.start()

    def _reset_press(self):
        self._timer.stop()
        self._press_id = None
        self._press_touch_id = None
        self._mouse_down = False

    def _maybe_start_drag(self):
        if self._press_id is None or self._dragging:
            return
        _dbg("long-press fire: press=%s visible=%s"
             % (self._press_id, self._visible()))
        if not self._visible():
            self.cancel()
            return
        badge = self._badges.get(self._press_id)
        if badge is None:
            self._reset_press()
            return
        try:
            if not badge.isVisible():
                self._reset_press()
                return
        except RuntimeError:
            self._reset_press()
            return
        source_lay = self._layout_of(badge)
        if source_lay is None:
            self._reset_press()
            return
        self._source_lay = source_lay
        self._dragging = True
        self._safety.start()
        self._dim_badge(badge, True)
        self._create_ghost(self._press_id, badge,
                           self._names.get(self._press_id, ""))
        self._move(self._last_pos)

    def _move(self, pos):
        self._last_pos = QPoint(pos)
        if not self._dragging:
            return
        if not self._visible():
            self.cancel()
            return
        self._place_ghost(pos)
        self._update_slot(pos)

    def _finish(self, pos):
        badge = self._badges.get(self._press_id)
        slot = self._slot
        moved = False
        if badge is not None and slot is not None:
            target_lay = self._layout_of(slot)
            if target_lay is not None:
                # 先摘源（同组时它会改变空槽下标），再按空槽位置落回。
                if self._source_lay is not None:
                    self._source_lay.removeWidget(badge)
                index = target_lay.indexOf(slot)
                target_lay.removeWidget(slot)
                slot.deleteLater()
                if index >= 0:
                    target_lay.insertWidget(index, badge)
                moved = True
            else:
                try:
                    slot.deleteLater()
                except RuntimeError:
                    pass
        self._slot = None
        if badge is not None:
            badge.show()
            self._dim_badge(badge, False)
        if self._dragging:
            self._suppress_until = (
                time.monotonic() + CLICK_SUPPRESS_MS / 1000.0)
        self._clear_ghost()
        self._dragging = False
        self._source_lay = None
        self._reset_press()
        self._safety.stop()
        if moved:
            try:
                self._on_layout_changed(self._left_ids(), self._right_ids())
            except Exception:                        # noqa: BLE001
                pass
        try:
            self._host._sync_badge_boxes()
        except Exception:                            # noqa: BLE001
            pass

    def _restore_source(self):
        """取消：源徽章一直在原位（拖拽期只变淡），清掉目标空槽即可。"""
        if self._slot is not None:
            lay = self._layout_of(self._slot)
            if lay is not None:
                lay.removeWidget(self._slot)
            self._slot.deleteLater()
            self._slot = None
        badge = self._badges.get(self._press_id)
        if badge is not None:
            self._dim_badge(badge, False)
            try:
                badge.show()
            except RuntimeError:
                pass
        try:
            self._host._sync_badge_boxes()
        except Exception:                            # noqa: BLE001
            pass

    def _update_slot(self, pos):
        side = self._side_for(pos)
        lay = self._layout_for_side(side)
        # 先把旧空槽摘掉，按当前指针重算（同组/跨组都走同一条路）。
        if self._slot is not None:
            old_lay = self._layout_of(self._slot)
            if old_lay is not None:
                old_lay.removeWidget(self._slot)
        badge = self._badges.get(self._press_id)
        index = self._visual_insert_index(lay, pos, self._slot)
        if side == self._side_for_badge(badge):
            src_index = lay.indexOf(badge) if badge is not None else -1
            # 落在源位本身/紧邻 ⇒ 不显示空槽（松手等于没动）。
            if src_index >= 0 and index in (src_index, src_index + 1):
                self._sync_boxes()
                return
        if self._slot is None:
            self._slot = self._make_slot(badge)
        lay.insertWidget(index, self._slot)
        self._slot.show()
        self._slot.raise_()
        self._sync_boxes()

    def _side_for_badge(self, badge):
        if badge is None:
            return "right"
        return "left" if self._layout_of(badge) is self._left_lay else "right"

    def _sync_boxes(self):
        try:
            self._host._sync_badge_boxes()
        except Exception:                            # noqa: BLE001
            pass

    def _left_ids(self):
        out = []
        for i in range(self._left_lay.count()):
            widget = self._left_lay.itemAt(i).widget()
            for bid, badge in self._badges.items():
                if widget is badge:
                    out.append(bid)
        return out

    def _right_ids(self):
        """右组按**从右到左**存（用户口径：右边从右往左排序）。"""
        visual = []
        for i in range(self._right_lay.count()):
            widget = self._right_lay.itemAt(i).widget()
            for bid, badge in self._badges.items():
                if widget is badge:
                    visual.append(bid)
        visual.reverse()
        return visual

    # ---- 视觉件 ----
    def _dim_badge(self, badge, dim):
        if badge is None:
            return
        try:
            if dim:
                if badge.graphicsEffect() is None:
                    effect = QGraphicsOpacityEffect(badge)
                    effect.setOpacity(0.15)
                    badge.setGraphicsEffect(effect)
            else:
                if badge.graphicsEffect() is not None:
                    badge.setGraphicsEffect(None)
        except RuntimeError:
            pass

    def _make_slot(self, badge):
        slot = QFrame(self._host)
        slot.setObjectName("HsfBadgeSlot")
        slot.setAttribute(Qt.WA_StyledBackground, True)
        slot.setAttribute(Qt.WA_TransparentForMouseEvents, True)
        slot.setStyleSheet(
            "#HsfBadgeSlot { background: rgba(255,255,255,0.12);"
            " border: 1px dashed rgba(255,255,255,0.85);"
            " border-radius: 6px; }")
        if badge is not None:
            slot.setFixedSize(badge.size())
        else:
            slot.setFixedSize(32, 32)
        # 空槽也淡入（120ms），拖过另一个元素时不会"硬跳"出现。
        try:
            effect = QGraphicsOpacityEffect(slot)
            effect.setOpacity(0.25)
            slot.setGraphicsEffect(effect)
            anim = QPropertyAnimation(effect, b"opacity", slot)
            anim.setDuration(120)
            anim.setStartValue(0.25)
            anim.setEndValue(1.0)
            anim.setEasingCurve(QEasingCurve.OutCubic)
            anim.start(QAbstractAnimation.DeleteWhenStopped)
        except Exception:                            # noqa: BLE001
            pass
        return slot

    def _create_ghost(self, item_id, widget, name):
        self._clear_ghost()
        ghost = QFrame(self._host)
        ghost.setObjectName("HsfTitleDragGhost")
        ghost.setAttribute(Qt.WA_StyledBackground, True)
        ghost.setAttribute(Qt.WA_TransparentForMouseEvents, True)
        ghost.setStyleSheet(
            "#HsfTitleDragGhost { background: rgba(255,255,255,0.97);"
            " border: 1px solid #90CAF9; border-radius: 8px; }")
        lay = QHBoxLayout(ghost)
        lay.setContentsMargins(6, 2, 10, 2)
        lay.setSpacing(6)
        icon = QLabel()
        if item_id in self._badge_ids:
            icon.setPixmap(_badge_icon_pixmap(widget, 24))
        else:
            icon.setPixmap(_text_icon_pixmap(item_id, 24))
        icon.setAttribute(Qt.WA_TransparentForMouseEvents, True)
        icon.setStyleSheet("QLabel { background: transparent; }")
        lay.addWidget(icon)
        label = QLabel(str(name or ""))
        label.setAttribute(Qt.WA_TransparentForMouseEvents, True)
        label.setStyleSheet(
            "QLabel { color: #1F4E79; font-size: 14px; font-weight: bold;"
            " background: transparent; }")
        lay.addWidget(label)
        ghost.setFixedHeight(30)
        ghost.adjustSize()
        # [拖拽动画 2026-12-04] 幽灵从 55% 淡入到 94%（140ms OutCubic）；
        # 之后跟手 1:1 移动，不加位置缓动（避免触摸/鼠标拖动发飘）。
        try:
            effect = QGraphicsOpacityEffect(ghost)
            effect.setOpacity(0.55)
            ghost.setGraphicsEffect(effect)
            anim = QPropertyAnimation(effect, b"opacity", ghost)
            anim.setDuration(140)
            anim.setStartValue(0.55)
            anim.setEndValue(0.94)
            anim.setEasingCurve(QEasingCurve.OutCubic)
            anim.start(QAbstractAnimation.DeleteWhenStopped)
            self._ghost_anim = anim
        except Exception:                            # noqa: BLE001
            self._ghost_anim = None
        ghost.show()
        ghost.raise_()
        self._ghost = ghost

    def _place_ghost(self, pos):
        ghost = self._ghost
        if ghost is None:
            return
        try:
            local = self._host.mapFromGlobal(pos)
            x = local.x() - ghost.width() // 2
            x = max(0, min(x, self._host.width() - ghost.width()))
            y = max(0, (self._host.height() - ghost.height()) // 2)
            ghost.move(x, y)
            ghost.raise_()
        except RuntimeError:
            self._ghost = None

    def _clear_ghost(self):
        ghost = self._ghost
        self._ghost = None
        self._ghost_anim = None
        if ghost is not None:
            try:
                ghost.hide()
                ghost.deleteLater()
            except RuntimeError:
                pass

    def _clear_visuals(self):
        self._clear_ghost()
        if self._slot is not None:
            lay = self._layout_of(self._slot)
            if lay is not None:
                lay.removeWidget(self._slot)
            self._slot.deleteLater()
            self._slot = None

    # ---- 事件 ----
    def eventFilter(self, obj, event):
        try:
            return self._event_filter(obj, event)
        except RuntimeError:
            return False
        except Exception:                            # noqa: BLE001
            return False

    def _event_filter(self, obj, event):
        et = event.type()
        if et == QEvent.Hide and obj is self._host:
            self.cancel()
            return False
        if not self._visible():
            return False
        if et == QEvent.TouchCancel:
            if self._press_id is not None or self._dragging:
                self.cancel()
                return True
            return False
        if et == QEvent.MouseButtonPress:
            if event.button() == Qt.LeftButton:
                bid = self._badge_of(obj)
                _dbg("MouseButtonPress obj=%s bid=%s pos=(%d,%d)"
                     % (obj.__class__.__name__, bid,
                        event.globalPos().x(), event.globalPos().y()))
                if bid is not None:
                    self._mouse_down = True
                    self._begin(bid, event.globalPos(), None)
            return False
        if et == QEvent.MouseMove:
            if self._press_id is None:
                return False
            if not self._dragging:
                if (event.globalPos() - self._press_pos).manhattanLength() \
                        > MOVE_TOLERANCE_PX:
                    self._reset_press()
                return False
            self._move(event.globalPos())
            return True
        if et == QEvent.MouseButtonRelease:
            if not self._mouse_down:
                return False
            self._mouse_down = False
            if self._dragging:
                self._finish(event.globalPos())
                return True
            self._reset_press()
            return False
        if et == QEvent.TouchBegin:
            pts = event.touchPoints()
            if not pts:
                return False
            pos = pts[0].screenPos().toPoint()
            bid = self._badge_of(obj) or self._badge_at_global(pos)
            _dbg("TouchBegin obj=%s bid=%s pos=(%d,%d)"
                 % (obj.__class__.__name__, bid, pos.x(), pos.y()))
            if bid is None and _DND_DEBUG:
                for _bid, _item in self._badges.items():
                    try:
                        gp = _item.mapToGlobal(_item.rect().topLeft())
                        _dbg("  item %-6s global=(%d,%d) size=%dx%d hidden=%s"
                             % (_bid, gp.x(), gp.y(), _item.width(),
                                _item.height(), _item.isHidden()))
                    except RuntimeError:
                        continue
            if bid is not None:
                self._begin(bid, pos, pts[0].id())
                # 吃掉 TouchBegin：既然徽章声明了 WA_AcceptTouchEvents，
                # 就不让 Qt 再合成鼠标（否则长按期间只有"抬手才发"的
                # mousePress，600ms 计时器起不来；短按点击由 TouchEnd 补发）。
                return True
            return False
        if et == QEvent.TouchUpdate:
            if self._press_id is None:
                return False
            pts = [p for p in event.touchPoints()
                   if self._press_touch_id is None
                   or p.id() == self._press_touch_id]
            if not pts:
                return False
            pos = pts[0].screenPos().toPoint()
            if not self._dragging:
                if (pos - self._press_pos).manhattanLength() \
                        > TOUCH_TOLERANCE_PX:
                    # 长按前就滑走 ⇒ 视为手势，不再算点击。
                    self._reset_press()
                return True
            self._move(pos)
            return True
        if et == QEvent.TouchEnd:
            if self._press_id is None:
                _dbg("TouchEnd without press")
                return False
            bid = self._press_id
            _dbg("TouchEnd bid=%s dragging=%s" % (bid, self._dragging))
            if self._dragging:
                self._finish(self._last_pos)
                return True
            # [短按点击 2026-12-04] 原生触摸被我们吃掉后 Qt 不会再合成
            # 鼠标点击 ⇒ 在 TouchEnd 补发一次徽章点击（拖拽刚结束的窗口内
            # `_on_sortable_click` 自己会吞掉）。
            moved = (self._last_pos - self._press_pos).manhattanLength()
            self._reset_press()
            if moved <= TOUCH_TOLERANCE_PX:
                try:
                    self._host._on_sortable_click(bid)
                except Exception:                    # noqa: BLE001
                    pass
            return True
        return False
