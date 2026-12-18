# -*- coding: utf-8 -*-
"""电磁阀监视/操作页：6 路阀的卡片式看板。

================================================================================
                              页面设计
================================================================================

每路阀一张卡片，卡片内三段：

    ┌──────────────────────────┐
    │  ●  进水阀          [开] │  ← 状态灯 + 名称 + 状态徽标
    │                          │
    │   ●  开到位              │  ← 开到位反馈（绿=到位）
    │   ○  关到位              │  ← 关到位反馈
    │                          │
    │   [ 开阀 ]   [ 关阀 ]    │  ← 手动模式下的操作按钮
    └──────────────────────────┘

状态用**颜色 + 文字**双编码（不只靠颜色，色弱/黑白屏也能读出）：

    已开    绿    #2E7D32
    已关    灰蓝  #37474F
    动作中  橙    #ED6C02（并显示"动作中…"）
    故障    红    #C62828
    未配置  浅灰  #9E9E9E（点位还没接线）

================================================================================
                            客户端职责边界
================================================================================

客户端**只知道 6 路阀的状态**（服务端算好给的），不知道也不该知道：

    · 哪路阀接在哪个数字量模块的哪个 DO/DI
    · 是单电控还是双电控
    · 反馈信号是常开还是常闭

这些全在服务端（`hsfsrv/valves.py` + 配置）。将来接线一改，服务端改配置，
客户端零改动。

================================================================================
                                控制闸门
================================================================================

和变频器/数字量同一套：自动模式拒绝、需 root、未配置点位不可操作。
按钮禁用时在页面顶部说明原因，而不是让用户点了没反应。

================================================================================
                        智能执行器区块（2026-12-02 新增）
================================================================================

6 路电动球阀卡片之下另有「智能执行器（485 阀位控制）」区块（区块**不带
标题**，直接铺卡；2026-12-05 用户口径）：485 阀位式
执行器（Modbus-RTU，协议见 docs/精小型智能执行器_485通讯整理_20261202.md），
台数由服务端下发（快照/推送的 count），0 台时整块不出现。

每台一张卡：名称 + 状态徽标 + 当前开度大字 + 0..100 开度滑块（触摸按哪
跳哪，与变频器页拖动调速共用 widgets.TouchSlider）+ 目标/提示恒占位行。

滑块下发口径（对齐变频器页）：拖动中只更新显示；松手立即发一条、拖动
停手 250ms 去抖发一条（单点滑槽不产生 released，靠去抖兜住）。命令后
3s 内旧遥测不把滑块拉回去（等真正的新位置回报），失败恢复遥测值并在
状态栏报错。数据一律以 model.smart_valve 为唯一事实源（推送/快照/控制
应答三路同键空间，页面只从这里读）。
"""

import time

from PyQt5.QtCore import Qt, QTimer
from PyQt5.QtWidgets import (QGridLayout, QHBoxLayout, QLabel, QPushButton,
                             QSizePolicy, QVBoxLayout, QWidget)

from . import proto, theme
from .page_base import Page, elide_text, fit_text_width
from .widgets import Card, TouchSlider


def _now_ms():
    """单调钟毫秒（pending 窗口判定用；与服务端推送节拍无跨进程语义）。"""
    return int(time.monotonic() * 1000)


#: 拖动停手的**下发去抖窗口**（毫秒）——与变频器页
#: VfdPage.SLIDER_SEND_DELAY_MS 同口径（250ms 内不再变化才发）。
SMART_SEND_DELAY_MS = 250

#: 命令后**旧遥测回拉抑制窗**（毫秒）：滑块下发后到设备真正走到位之间，
#: 周期推送里还是命令前的旧开度；不挡的话刚拖好的值 200ms 后就被旧帧
#: 拉回去（体验是"拖不动/自己跳回来"，变频器页 _preset_dirty 同一坑）。
SMART_VALVE_PENDING_MS = 3000

#: 每行卡数上限（窄窗按视口宽自适应减少，宁可多几行也不裁字）。
SMART_VALVE_COLUMNS = 2

#: 状态 → (中文, 颜色)。
#:
#: [Unknown 的语义] 它表示"状态未知"，**不是**"未配置"——
#: 未配置由独立的 ready 字段表达（未配置时直接用"未配置"覆盖显示）。
#: 现场最常见的情形：点位配好了但行程开关没接 → 两个反馈恒为 0 →
#: 状态 Unknown + 提示"检查行程开关接线"。这时候说"未配置"会把人
#: 引到错误的排查方向（去翻配置而不是去看接线）。
VALVE_STATE_TEXT = {
    proto.HsfValveState.Unknown: ("状态未知", "#9E9E9E"),
    proto.HsfValveState.Closed: ("已关", "#37474F"),
    proto.HsfValveState.Open: ("已开", "#2E7D32"),
    proto.HsfValveState.Moving: ("动作中", "#ED6C02"),
    proto.HsfValveState.Fault: ("故障", "#C62828"),
}

#: 控制命令的处置结果 → 状态栏文案（与服务端 valves.VALVE_CMD_TEXT 同口径）。
#:
#: [为什么客户端要区分] 服务端对"重复点同一侧"有三种处置：
#:   issued   真的动了
#:   repeated 动作中重发，**不重置 20s 计时**（防止卡阀被反复点击掩盖）
#:   reversed 反向，重新计时
#:   ignored  已在目标位置，什么都没做
#: 若一律显示"命令已受理"，用户会以为重复点击也生效了 —— 与事实相反。
VALVE_CMD_TEXT = {
    "issued": "命令已下发",
    "repeated": "动作中，重复命令不重置计时",
    "reversed": "已反向（重新计时）",
    "ignored": "已在目标位置，无需动作",
}


class FeedbackDot(QWidget):
    """到位反馈指示点：实心=到位（绿），空心=未到位（灰）。

    [为什么自绘] 与数字量页同一个理由：板上 256 色渲染字符圆点会出条纹，
    QPainter 画圆与字体/色深无关。
    """

    DIAMETER = 10

    def __init__(self, parent=None):
        QWidget.__init__(self, parent)
        self._on = False
        self.setFixedSize(self.DIAMETER + 6, self.DIAMETER + 6)

    def set_on(self, on):
        on = bool(on)
        if self._on != on:
            self._on = on
            self.update()

    def paintEvent(self, _event):
        from PyQt5.QtGui import QColor, QPainter, QPen
        painter = QPainter(self)
        painter.setRenderHint(QPainter.Antialiasing, False)
        margin = 3
        rect = (margin, margin,
                self.width() - 2 * margin, self.height() - 2 * margin)
        if self._on:
            fill = QColor("#2E7D32")
            painter.setPen(QPen(fill.darker(150), 1))
            painter.setBrush(fill)
        else:
            painter.setPen(QPen(QColor("#B0BEC5"), 1))
            painter.setBrush(Qt.NoBrush)
        painter.drawEllipse(*rect)
        painter.end()


class ValveCard(Card):
    """单路电磁阀卡片。"""

    #: 状态徽标的左右内边距（与 QSS 里的 ``padding: 2px 10px`` 同源）。
    #: 徽标底宽按「**最宽状态文案** + 内边距」实测给出 ⇒ 任何状态都不裁字。
    STATE_PAD_H = 10

    #: 名称的**最长候选**（服务端按约定下发「电动球阀1」…「电动球阀6」）。
    #: 底宽按它实测 ⇒ 名称永远装得下（更长的名字按宽度省略 + tooltip）。
    NAME_CANDIDATES = tuple("电动球阀%d" % i for i in range(1, 7))

    def __init__(self, index, on_request, parent=None):
        self.index = index
        #: 操作回调 (index, want_on) -> None
        self._on_request = on_request
        #: 阀名全文（标签里可能是省略过的 ⇒ 状态栏/提示用这个）。
        self._name_text = "电动球阀%d" % (index + 1)

        Card.__init__(self, parent=parent)
        # [不要再钉死最小宽] 原来 `setMinimumWidth(220)` **盖掉了**卡片
        # 内容自己算出来的最小宽（≈250）⇒ 窄窗时布局把卡片压到 220 ⇒
        # 顶部两个标签互相挤 ⇒ 名称（"电动球阀1"）被裁掉 4px、状态徽标
        # （"未配置"）被裁成"未配"（用户可见的硬裁）。⇒ 交回给内容自己
        # 决定（Qt 按 minimumSizeHint 给），页面再按可用宽决定排几列。

        # ---- 顶部：状态点 + 名称 + 状态徽标 ----
        top = QHBoxLayout()
        top.setSpacing(8)
        self.status_dot = FeedbackDot()
        self.status_dot.setFixedSize(16, 16)
        top.addWidget(self.status_dot)

        self.name_label = QLabel(self._name_text)
        self.name_label.setStyleSheet(
            "QLabel { font-size: 22px; font-weight: bold; color: palette(text);"
            " background: transparent; }")
        # [名称不裁字] 底宽按**实测**最长候选名给（不写死像素 ⇒ 字号缩放
        # 后依然成立）；服务端下发更长的名字时按宽度省略 + tooltip 全文。
        self.name_label.setMinimumWidth(
            fit_text_width(self.name_label, self.NAME_CANDIDATES) + 4)
        top.addWidget(self.name_label, 1)

        self.state_label = QLabel("未配置")
        self.state_label.setAlignment(Qt.AlignCenter)
        # [先上样式再量宽] 徽标的字号来自**它自己的 QSS**（18px 粗体）⇒
        # 样式没挂上时量的是继承来的 app 字号（偏小）⇒ 徽标会比字窄 ⇒
        # 「状态未知」被裁。⇒ 先 _style_state（挂 QSS）再实测底宽。
        self._style_state("未配置", "#616A73")
        # [徽标底宽按最宽状态文案实测] 状态有 6 种（未配置/状态未知/已开/
        # 已关/动作中/故障）⇒ 底宽取最宽的那一档 ⇒ 换状态时徽标宽度
        # **不变**（几何恒定，名字那一格也不会忽宽忽窄）。
        self._state_min_w = (
            fit_text_width(self.state_label,
                           [t for (t, _c) in VALVE_STATE_TEXT.values()]
                           + ["未配置"])
            + 2 * self.STATE_PAD_H + 4)
        self.state_label.setMinimumWidth(self._state_min_w)
        self.state_label.setMaximumWidth(self._state_min_w)
        top.addWidget(self.state_label)
        self.body.addLayout(top)

        # ---- 中部：两个到位反馈 ----
        feedback = QVBoxLayout()
        feedback.setSpacing(4)
        self.open_dot, self.open_label = self._make_feedback_row(
            feedback, "开到位")
        self.close_dot, self.close_label = self._make_feedback_row(
            feedback, "关到位")
        self.body.addLayout(feedback)

        # ---- 底部：操作按钮 ----
        buttons = QHBoxLayout()
        buttons.setSpacing(8)
        self.btn_open = QPushButton("开阀")
        self.btn_open.setMinimumHeight(34)
        self.btn_open.clicked.connect(lambda: self._request(True))
        self.btn_close = QPushButton("关阀")
        self.btn_close.setMinimumHeight(34)
        self.btn_close.clicked.connect(lambda: self._request(False))
        buttons.addWidget(self.btn_open, 1)
        buttons.addWidget(self.btn_close, 1)
        self.body.addLayout(buttons)

        # ---- 提示行（未配置 / 故障原因）----
        # [恒占位，别用 setVisible] 状态在「动作中 ↔ 已开/已关」之间切换时
        # 提示文案会时有时无；若用 setVisible(False) 把整行从布局里拿掉，
        # 卡片高度就跟着变 ⇒ **按钮上下跳**（用户反馈「卡片布局变化有点大，
        # 按钮都动了」）。改为：这一行**永远占位**、高度按当前字体实测固定，
        # 没文案就 setText("") 留空；长文案用省略号（WordWrap=False），
        # 不换行把卡片撑高。对齐「尺寸交布局、别靠显隐改结构」铁律。
        self.hint_label = QLabel("")
        self.hint_label.setWordWrap(False)
        self.hint_label.setStyleSheet(
            "QLabel { color: palette(mid); font-size: 20px;"
            " background: transparent; }")
        from PyQt5.QtGui import QFontMetrics
        self.hint_label.setFixedHeight(
            QFontMetrics(self.hint_label.font()).lineSpacing() + 2)
        # [横向不参与最小宽计算 2026-11-20] 提示行装的是**长文案**（实测
        # 「点位未配置（服务端 config 的 valves.items）」要 640px）⇒ 若让它
        # 按 sizeHint 参与布局 ⇒ 卡片最小宽被撑到 666px ⇒ 窄窗下整个页面
        # 出**横向滚动条**（用户看到"页面比窗口宽"）。⇒ 横向策略设为
        # Ignored（sizeHint 不参与最小宽计算），文字按**卡片当前宽度**
        # 省略显示、全文挂 tooltip（见 _refresh_hint）。
        self.hint_label.setSizePolicy(QSizePolicy.Ignored, QSizePolicy.Fixed)
        #: 提示行全文（标签里是按宽度省略过的版本）。
        self._hint_text = ""
        self.body.addWidget(self.hint_label)

    def resizeEvent(self, event):
        """卡片宽度变了 ⇒ 提示行**重新按新宽度省略**（QLabel 自己不会省略）。

        [为什么] 提示行是固定高度的一行 ⇒ 文案只能靠省略号收窄；卡片宽度
        变了（窄窗折行、窗口缩放）⇒ 旧的省略结果不再合适 ⇒ 重算一遍。
        """
        Card.resizeEvent(self, event)
        self._refresh_hint()

    def _refresh_hint(self):
        """提示行按**当前可用宽**省略（QLabel 默认直接裁字）。"""
        text = self._hint_text or ""
        if not text:
            self.hint_label.setText("")
            return
        self.hint_label.setText(elide_text(self.hint_label, text))
        self.hint_label.setToolTip(text)

    def _make_feedback_row(self, parent_layout, caption):
        row = QHBoxLayout()
        row.setSpacing(6)
        dot = FeedbackDot()
        row.addWidget(dot)
        label = QLabel("%s：--" % caption)
        label.setStyleSheet(
            "QLabel { color: palette(mid); font-size: 18px;"
            " background: transparent; }")
        row.addWidget(label, 1)
        parent_layout.addLayout(row)
        return dot, label

    def _request(self, want_on):
        if self._on_request:
            self._on_request(self.index, want_on)

    def _style_state(self, text, color):
        self.state_label.setText(text)
        self.state_label.setStyleSheet(
            "QLabel { color: #FFFFFF; background-color: %s; border-radius: 9px;"
            " padding: 2px %dpx; font-size: 18px; font-weight: bold; }"
            % (color, self.STATE_PAD_H))

    def name_text(self):
        """阀名**全文**（标签里可能是按宽度省略过的）。"""
        return self._name_text

    def apply_state(self, item, blocked_reason):
        """把服务端下发的单路状态刷到卡片上。

        :param item: dict（name/openCmd/openFb/closeFb/state/ready/valid/text）
        :param blocked_reason: 非空时禁用操作按钮并显示原因
        """
        ready = bool(item.get("ready", False))
        state = int(item.get("state", proto.HsfValveState.Unknown))
        text, color = VALVE_STATE_TEXT.get(
            state, ("未知", "#9E9E9E"))

        # [名字不裁字] 服务端按约定下发「电动球阀1」…「电动球阀6」⇒ 底宽
        # 装得下；万一现场改了名更长 ⇒ 按宽度省略 + tooltip 全文（与提示
        # 行同款口径），状态栏/提示仍用全文。
        self._name_text = str(item.get("name") or
                              ("电动球阀%d" % (self.index + 1)))
        self.name_label.setText(elide_text(self.name_label, self._name_text))
        self.name_label.setToolTip(self._name_text)
        if not ready:
            self._style_state("未配置", "#616A73")
            self.status_dot.set_on(False)
        else:
            self._style_state(text, color)
            # 顶部状态点：开=绿、关=灰、动作中=橙、故障=红（用"亮"表示非关）
            self.status_dot.set_on(state in (proto.HsfValveState.Open,
                                             proto.HsfValveState.Moving,
                                             proto.HsfValveState.Fault))

        open_fb = bool(item.get("openFb", False))
        close_fb = bool(item.get("closeFb", False))
        self.open_dot.set_on(open_fb)
        self.close_dot.set_on(close_fb)
        if ready:
            self.open_label.setText("开到位：%s" % ("是" if open_fb else "否"))
            self.close_label.setText("关到位：%s" % ("是" if close_fb else "否"))
        else:
            self.open_label.setText("开到位：--")
            self.close_label.setText("关到位：--")

        # 提示：优先显示服务端给的故障/状态说明
        hint = item.get("text", "") or ""
        if not hint and not ready:
            hint = "点位未配置（服务端 config 的 valves.items）"
        # [动作中要说清能干什么] 阀在途中时两个按钮都可点：点另一侧＝
        # **反向**（服务端会重新计时），点同一侧＝重复请求（服务端防抖，
        # 不重置计时）。不说的话用户不知道自己在干嘛。
        if ready and state == proto.HsfValveState.Moving:
            hint = (hint + " · " if hint else "") + "点另一侧可反向"
        # [恒占位] 不 setVisible：空文案只清文字，行高不变 ⇒ 按钮不跳。
        # [长文案省略 2026-11-14] 一行高度放不下长提示（实测「点位未配置
        # （服务端 config 的 valves.items）」要 640px、卡片只有 265px ⇒
        # 后半截被直接裁掉）⇒ 按宽度省略，全文挂 tooltip。
        self._hint_text = hint
        self._refresh_hint()

        # 按钮可用性
        #
        # [动作中两个都保留] 在途中点另一侧是合法的"反向"操作（现场常见：
        # 发现开错了立刻叫回）。只有**已到位**那一侧才置灰 —— 那时再点同侧
        # 没有意义（服务端也会幂等忽略，但界面上不该给出可点的假象）。
        can_control = ready and not blocked_reason
        self.btn_open.setEnabled(can_control)
        self.btn_close.setEnabled(can_control)
        if can_control:
            if state == proto.HsfValveState.Open:
                self.btn_open.setEnabled(False)
            elif state == proto.HsfValveState.Closed:
                self.btn_close.setEnabled(False)


def _sv_raw_error_code(item):
    """s{i}_errorCode → int 非 0 的原码；其余（缺键/None/0/非 int）→ None。

    [ZXQ 2026-12-07] ZXQ 系列执行器自带错误码寄存器（0x0003，RO，
    见 verify/zxq_probe_control.py 头部寄存器表），快照键
    ``s{i}_errorCode``（int）。非 0 = 设备报故障 → 界面直接给原码
    「ZXQ错误码 N」，**不套旧 11 个故障名映射**（服务端 FC02 位表
    FAULT_BITS 拼出的 text 那套）。
    [为何排除 bool] Python 的 bool 是 int 子类（isinstance(True, int)
    为真）→ 显式排除，别把 true 当错误码 1。
    [旧阀兼容] 缺键/None/0（老服务端不发这键、或设备没报故障）一律
    None → 走既有 text（旧故障名）路径，显示行为一字不变。
    """
    value = item.get("errorCode") if isinstance(item, dict) else None
    if isinstance(value, bool) or not isinstance(value, int):
        return None
    return value if value != 0 else None


class SmartValveCard(Card):
    """单台智能执行器卡片（485 阀位控制）。

    [与 ValveCard 的差别] 这路设备是**阀位百分比**（0..100 连续量），
    不是"开/关"两个命令 ⇒ 操作件是滑块不是按钮；状态字与到位语义
    （HsfValveState）与 6 路阀共用同一套文案。

    [下发路径只走 on_commit] 卡片不发网络帧：滑块的"松手/停手去抖"
    收口成一个回调 (index, pos)，由页面统一发 CMD_SMART_VALVE_CONTROL
    （闸门/权限/pending 都在页面层）。
    """

    #: 状态徽标的左右内边距（与 QSS ``padding: 2px 10px`` 同源，同 ValveCard）。
    STATE_PAD_H = 10

    #: 徽标底宽候选（含未配置/离线两态；取最宽 ⇒ 换状态宽度不变）。
    STATE_CANDIDATES = ("未配置", "离线", "状态未知", "已开", "已关",
                        "动作中", "故障")

    #: 名称最长候选（服务端缺省命名「智能执行器N」；更长的按宽省略）。
    NAME_CANDIDATES = tuple("智能执行器%d" % i for i in range(1, 9))

    #: [开度渐变 2026-12-03] 量化档数（32 档，与变频器页拖动调速
    #: SPEED_GRADIENT_STEPS 同口径）：颜色随开度连续变化，但只在跨档时
    #: setStyleSheet ⇒ 拖动全程最多 ~33 次 polish，不逐格重刷卡顿。
    POS_GRADIENT_STEPS = 32

    #: 开度渐变的阈值域＝百分比本身 0..100（搅拌泵是 rpm 0..额定）。
    POS_RANGE = (0.0, 100.0)

    def __init__(self, index, on_commit, parent=None):
        self.index = index
        #: 下发回调 (index, pos_float) -> None（页面发命令的唯一出口）。
        self._on_commit = on_commit
        #: 名称全文（标签里可能是省略过的 ⇒ 状态栏/提示用这个）。
        self._name_text = "智能执行器%d" % (index + 1)

        Card.__init__(self, parent=parent)

        # ---- 顶部：名称 + 状态徽标 ----
        top = QHBoxLayout()
        top.setSpacing(8)
        self.name_label = QLabel(self._name_text)
        self.name_label.setStyleSheet(
            "QLabel { font-size: 22px; font-weight: bold; color: palette(text);"
            " background: transparent; }")
        # [名称不裁字] 底宽按实测最长候选名给（字号缩放后仍成立）。
        self.name_label.setMinimumWidth(
            fit_text_width(self.name_label, self.NAME_CANDIDATES) + 4)
        top.addWidget(self.name_label, 1)
        self.state_label = QLabel("未配置")
        self.state_label.setAlignment(Qt.AlignCenter)
        # [先上样式再量宽] 同 ValveCard：徽标字号来自自己的 QSS，先挂再量。
        self._style_state("未配置", "#616A73")
        self._state_min_w = (
            fit_text_width(self.state_label, self.STATE_CANDIDATES)
            + 2 * self.STATE_PAD_H + 4)
        self.state_label.setMinimumWidth(self._state_min_w)
        self.state_label.setMaximumWidth(self._state_min_w)
        #: 徽标当前生效宽（_fit_state_width 的缓存；同值不重设 → 不逐拍
        #: 触发无谓的 updateGeometry/重排）。
        self._state_w = self._state_min_w
        top.addWidget(self.state_label)
        self.body.addLayout(top)

        # ---- 当前开度大字 ----
        # [大字随档位变色 2026-12-03] 颜色由 `_sync_band` 按开度下发；
        # 初值＝蓝端（theme.gradient_color(0)＝CLR_COOL，与搅拌泵同源）。
        self.pos_label = QLabel("--")
        self.pos_label.setStyleSheet(
            theme.value_label_qss(color=theme.CLR_COOL, size=34))
        self.body.addWidget(self.pos_label)

        # ---- 0..100 开度滑块（触摸按哪跳哪；与变频器页共用一份）----
        slider_row = QHBoxLayout()
        slider_row.setSpacing(8)
        slider_row.addWidget(QLabel("开度"))
        self.slider = TouchSlider(Qt.Horizontal)
        self.slider.setRange(0, 100)
        # [触摸目标] 同变频器页：56px 高（轨道 10px + 34px 手柄 + 上下富余）。
        self.slider.setMinimumHeight(56)
        self.slider.setTracking(True)
        self.slider.setMinimumWidth(260)
        self.slider.valueChanged.connect(self._on_moved)
        self.slider.sliderReleased.connect(self._on_released)
        slider_row.addWidget(self.slider, 1)
        self.body.addLayout(slider_row)

        # ---- 目标/提示恒占位行 ----
        # [恒占位，别用 setVisible] 同 ValveCard 提示行：固定高度、长文案
        # 省略号 + tooltip，无文案只清字，行高不变 ⇒ 卡片不跳。
        self.hint_label = QLabel("")
        self.hint_label.setWordWrap(False)
        self.hint_label.setStyleSheet(
            "QLabel { color: palette(mid); font-size: 18px;"
            " background: transparent; }")
        from PyQt5.QtGui import QFontMetrics
        self.hint_label.setFixedHeight(
            QFontMetrics(self.hint_label.font()).lineSpacing() + 2)
        # [横向不参与最小宽计算] 长提示（故障文案/闸门原因）不撑宽卡片，
        # 按卡片当前宽度省略显示（同 ValveCard.hint_label 口径）。
        self.hint_label.setSizePolicy(QSizePolicy.Ignored, QSizePolicy.Fixed)
        self._hint_text = ""
        self.body.addWidget(self.hint_label)

        # ---- 下发去抖（松手立即发；拖动停手 250ms 发）----
        self._syncing = False
        self._send_timer = QTimer(self)
        self._send_timer.setSingleShot(True)
        self._send_timer.setInterval(SMART_SEND_DELAY_MS)
        self._send_timer.timeout.connect(self._on_settled)

        # ---- 开度渐变（参考搅拌泵拖动调速的分档着色，2026-12-03）----
        # [缓存档位] 只在跨档时 setStyleSheet（见 POS_GRADIENT_STEPS）；
        # [主题代数] own-QSS 的 :disabled 灰取主题 token ⇒ 换主题后缓存
        # 里的旧色作废，按代数强制重下一遍（apply_state 每拍都调
        # _sync_band ⇒ 换主题一个刷新拍内收敛；与变频器页
        # _speed_band_theme_gen 同一机制）。
        self._band_now = None
        self._band_theme_gen = theme.generation()
        self._sync_band(self.slider.value())

    # ---- 滑块交互（下发口径见模块头注释）----

    def _on_moved(self, value):
        """拖动/点按中：只更新显示 + 重置去抖计时（不下发）。"""
        if self._syncing:
            return
        self.pos_label.setText("%d %%" % int(value))
        self._sync_band(value)            # 分档着色（跨档才改样式）
        self._send_timer.start()

    # ---- 开度渐变（参考 pages_monitor 搅拌泵拖动调速，2026-12-03）----

    def _pos_color(self, value):
        """当前开度(0..100) → 渐变色（量化 32 档；蓝→绿→橙→红连续）。

        [与搅拌泵同源] 颜色函数就是 theme.gradient_color（阈值域用开度
        百分比本身：0%=蓝端、100%=红端）；量化到 32 档 ⇒ 拖动全程最多
        ~33 次 setStyleSheet（既有实现是 0 次＝固定主题样式；换来连续
        观感，仍远低于逐格 101 次）。
        """
        lo, hi = self.POS_RANGE
        t = (float(value) - lo) / (hi - lo)
        t = 0.0 if t < 0.0 else (1.0 if t > 1.0 else t)
        t = round(t * self.POS_GRADIENT_STEPS) / self.POS_GRADIENT_STEPS
        return theme.gradient_color(lo + t * (hi - lo), lo, hi) \
            or theme.CLR_INFO

    def _band_qss(self, color, tokens=None, hover_color=None):
        """滑条 own-QSS：**整条轨道 + 手柄同一个当前值色**（搅拌泵同款）。

        [用户口径 2026-11-24「我要的是整体一个颜色改变不是这种」] 轨道
        不是全长渐变，是**整条同色**，拖动时随开度在蓝→绿→红里连续变化。
        [几何照抄主题/搅拌泵] 轨道 10px/圆角 5px、手柄 34px/圆角 17px；
        :disabled 仍压成灰轨灰柄（token 取 theme.theme_tokens()）。
        """
        tok = tokens if tokens is not None else theme.theme_tokens()
        hov = hover_color or color
        return (
            "QSlider::groove:horizontal { height: 10px; background: %s;"
            " border-radius: 5px; }\n"
            "QSlider::handle:horizontal { background: %s;"
            " border: 1px solid %s; width: 34px; height: 34px;"
            " margin: -12px 0; border-radius: 17px; }\n"
            "QSlider::handle:horizontal:hover { background: %s; }\n"
            "QSlider::handle:horizontal:pressed { background: %s; }\n"
            "QSlider::groove:horizontal:disabled { background: %s; }\n"
            "QSlider::handle:horizontal:disabled { background: %s;"
            " border: 1px solid %s; }"
            % (color, color, color, hov, hov,
               tok.get("scroll_handle", theme.CLR_BORDER_SOFT),
               tok.get("border_soft", theme.CLR_BORDER_SOFT),
               tok.get("border_sub", theme.CLR_BORDER_SUB)))

    def _sync_band(self, value):
        """按当前开度取渐变色，**整条轨道 + 手柄 + 开度大字**一起换色。

        [只跨档才 setStyleSheet] 32 档量化缓存（``_band_now``）⇒ 遥测
        回显每拍都调到这里，同色直接早退，不逐拍重下 QSS。
        [换主题重刷] own-QSS 的 :disabled 灰取**主题** token ⇒ 换主题后
        缓存色还是旧主题下算的；按主题代数（theme.generation()）比对，
        变了就清缓存强制重下（apply_state 每拍都调 ⇒ 一个刷新拍内收敛；
        与变频器页 _speed_band_theme_gen 同一机制）。
        """
        gen = theme.generation()
        if self._band_theme_gen != gen:
            self._band_theme_gen = gen
            self._band_now = None       # 换主题 ⇒ 旧色作废，强制重下
        color = self._pos_color(value)
        if color == self._band_now:
            return
        self._band_now = color
        tok = theme.theme_tokens()
        self.slider.setStyleSheet(self._band_qss(color, tok, color))
        self.pos_label.setStyleSheet(
            theme.value_label_qss(color=color, size=34))

    def _on_released(self):
        """松手：意图明确，立即提交（不等 250ms）。"""
        if self._syncing:
            return
        self._send_timer.stop()
        self._commit()

    def _on_settled(self):
        """停手 250ms：提交（拖动彻底停下 / 单点滑槽不产生 released 走这里）。"""
        if self._syncing:
            return
        self._commit()

    def _commit(self):
        if self._on_commit:
            self._on_commit(self.index, float(self.slider.value()))

    def is_interacting(self):
        """操作员正在动它（拖动中或去抖计时未走完）⇒ 遥测暂不回拉。"""
        return self.slider.isSliderDown() or self._send_timer.isActive()

    def adopt(self, pos):
        """遥测回显：滑块与大字回到服务端值（_syncing 防触发下发）。"""
        self._syncing = True
        try:
            value = int(round(float(pos)))
            value = max(0, min(100, value))
            if self.slider.value() != value:
                self.slider.setValue(value)
            self.pos_label.setText("%.1f %%" % float(pos))
        finally:
            self._syncing = False
        # [回显也按档位着色] _on_moved 在 _syncing 下早退（防误下发），
        # 档位色必须在这里补上（跨档才 setStyleSheet，同拍同值早退）。
        self._sync_band(self.slider.value())

    # ---- 状态落地 ----

    def resizeEvent(self, event):
        """卡片宽度变了 ⇒ 提示行按新宽度重新省略（同 ValveCard）。"""
        Card.resizeEvent(self, event)
        self._refresh_hint()

    def _refresh_hint(self):
        text = self._hint_text or ""
        if not text:
            self.hint_label.setText("")
            return
        self.hint_label.setText(elide_text(self.hint_label, text))
        self.hint_label.setToolTip(text)

    def _style_state(self, text, color):
        self.state_label.setText(text)
        self.state_label.setStyleSheet(
            "QLabel { color: #FFFFFF; background-color: %s; border-radius: 9px;"
            " padding: 2px %dpx; font-size: 18px; font-weight: bold; }"
            % (color, self.STATE_PAD_H))

    def _fit_state_width(self, text):
        """徽标宽随文本：基准宽装不下「ZXQ错误码 N」→ 按当前文本放宽。

        [ZXQ 原码 2026-12-07] 徽标底宽按 STATE_CANDIDATES 最宽候选定死
        （换状态宽度不变）；原码位数不定（"ZXQ错误码 3"…"ZXQ错误码
        255"）→ 按当前文本重测、取与基准的**较大者**：候选文字量出来
        不超过基准（同一把尺 fit_text_width + 同一 padding 公式）→ 旧
        口径宽度一字不变；带原码时放宽，故障清除回候选文字时收回基准宽。
        [只宽徽标不裁字] 徽标 min=max 定宽是防"换状态宽度跳"；不放宽的
        话长码会被 QLabel 直接裁尾（QLabel 不自带省略）。
        """
        w = max(self._state_min_w,
                fit_text_width(self.state_label, (text,))
                + 2 * self.STATE_PAD_H + 4)
        if w != self._state_w:
            self._state_w = w
            self.state_label.setMinimumWidth(w)
            self.state_label.setMaximumWidth(w)

    def name_text(self):
        """名称全文（标签里可能是按宽度省略过的）。"""
        return self._name_text

    def apply_state(self, item, blocked_reason, adopt_display=True):
        """把服务端下发的单台状态刷到卡片上。

        :param item: dict（name/online/ready/pos/target/state/text/unit/bus/raw）
        :param blocked_reason: 非空时禁用滑块并显示原因
        :param adopt_display: False = 命令后 pending 窗口内，遥测**不回拉**
            滑块/大字（等真正的新位置回报）；徽标/提示照常刷新。

        [离线/未配置/被闸 ⇒ 滑块禁用] 控制闸沿用页面传入的
        control_blocked_reason()（自动模式/权限/未连接），未配置与离线
        是本卡自己的可用性事实。
        """
        ready = bool(item.get("ready", False))
        online = bool(item.get("online", False))
        try:
            state = int(item.get("state", proto.HsfValveState.Unknown) or 0)
        except (TypeError, ValueError):
            state = proto.HsfValveState.Unknown

        # 名称（服务端更长的名字按宽度省略 + tooltip，全文留状态栏用）
        self._name_text = str(item.get("name") or
                              ("智能执行器%d" % (self.index + 1)))
        self.name_label.setText(elide_text(self.name_label, self._name_text))
        self.name_label.setToolTip(self._name_text)

        # 状态徽标：未配置 > 离线 > ZXQ原码 > 运行状态
        # [ZXQ 原码 2026-12-07] s{i}_errorCode 为 int 非 0 = 设备自带错误
        # 码寄存器（0x0003）报了故障 → 徽标直接给原码（fault 色），不再
        # 套旧 11 个故障名映射。
        err_code = _sv_raw_error_code(item)
        if not ready:
            self._style_state("未配置", "#616A73")
            badge_text = "未配置"
        elif not online:
            self._style_state("离线", "#9E9E9E")
            badge_text = "离线"
        elif err_code is not None:
            badge_text = "ZXQ错误码 %d" % err_code
            self._style_state(
                badge_text, VALVE_STATE_TEXT[proto.HsfValveState.Fault][1])
        else:
            badge_text, color = VALVE_STATE_TEXT.get(
                state, ("状态未知", "#9E9E9E"))
            self._style_state(badge_text, color)
        # [宽随文本] 候选基准宽装不下带原码的徽标 → 这里放宽（同值早退）。
        self._fit_state_width(badge_text)

        # 滑块可用性
        self.slider.setEnabled(ready and online and not blocked_reason)

        # 开度大字 + 滑块回显（pending 窗口内不回拉；拖动中不抢）
        pos = item.get("pos")
        try:
            pos = None if pos is None else float(pos)
        except (TypeError, ValueError):
            pos = None
        if pos is None:
            self.pos_label.setText("--")
        elif adopt_display and not self.is_interacting():
            self.adopt(pos)

        # 提示行：站号/总线 + 目标 + 状态说明 + 闸门原因（恒占位）
        parts = []
        try:
            unit = int(item.get("unit", 0) or 0)
        except (TypeError, ValueError):
            unit = 0
        bus = str(item.get("bus") or "")
        if unit > 0 and bus:
            parts.append("站 %d · %s 路" % (unit, bus.upper()))
        elif unit > 0:
            parts.append("站 %d" % unit)
        target = item.get("target")
        try:
            target = None if target is None else float(target)
        except (TypeError, ValueError):
            target = None
        if target is not None and target >= 0:
            parts.append("目标 %.1f%%" % target)
        else:
            parts.append("目标 --")
        if ready and online and state == proto.HsfValveState.Moving:
            parts.append("动作中…")
        if err_code is not None:
            # [ZXQ 原码 2026-12-07] 设备错误码寄存器非 0 → 提示行直接给
            # 原码，**不套旧 11 个故障名映射**（服务端 FC02 位表 FAULT_BITS
            # 拼出的 text 那套）；此时服务端 text 就是旧故障名，不再并排
            # 显示两套口径。
            parts.append("ZXQ错误码 %d" % err_code)
        else:
            text = str(item.get("text") or "")
            if text:
                parts.append(text)
        if blocked_reason:
            parts.append("控制已禁用：%s" % blocked_reason)
        self._hint_text = " · ".join(parts)
        self._refresh_hint()


class DosingValveCard(Card):
    """加药调节阀卡片（RS485 角度控制，2026-12-03）。

    [与 SmartValveCard 的差别] 同是 0..100% 滑块阀位控制，但这是**单台**
    设备（没有 count/s{i}_ 前缀键空间，model.dosing_valve 直读）；角度
    口径 0~90.00° = 0~100%（raw/90.0 换算在服务端），卡片大字同时给
    「% 与 °」两个读数。

    [下发路径只走 on_commit] 卡片不发网络帧：滑块的"松手/停手去抖"
    收口成一个回调 (pos)，由页面统一发 CMD_DOSING_VALVE_CONTROL
    （闸门/权限/pending 都在页面层）——与 SmartValveCard 同口径。
    """

    #: 状态徽标的左右内边距（与 SmartValveCard 同源）。
    STATE_PAD_H = 10
    #: 徽标底宽候选（含未配置/离线两态；取最宽 ⇒ 换状态宽度不变）。
    STATE_CANDIDATES = ("未配置", "离线", "状态未知", "已开", "已关",
                        "动作中", "故障")
    #: 名称最长候选（缺省名「加药调节阀」；更长的按宽省略）。
    NAME_CANDIDATES = ("加药调节阀（485 角度控制）", "加药调节阀")

    #: [渐变同款 2026-12-03] 量化档数 32 档（智能执行器卡同口径：颜色随
    #: 开度连续变化，只在跨档时 setStyleSheet）。
    POS_GRADIENT_STEPS = 32
    #: 渐变阈值域 = 百分比本身 0..100。
    POS_RANGE = (0.0, 100.0)

    def __init__(self, on_commit, parent=None):
        #: 下发回调 (pos_float) -> None（页面发命令的唯一出口）。
        self._on_commit = on_commit
        #: 名称全文（标签里可能是省略过的 ⇒ 状态栏/提示用这个）。
        self._name_text = "加药调节阀"

        Card.__init__(self, parent=parent)

        # ---- 顶部：名称 + 状态徽标 ----
        top = QHBoxLayout()
        top.setSpacing(8)
        self.name_label = QLabel(self._name_text)
        self.name_label.setStyleSheet(
            "QLabel { font-size: 22px; font-weight: bold; color: palette(text);"
            " background: transparent; }")
        self.name_label.setMinimumWidth(
            fit_text_width(self.name_label, self.NAME_CANDIDATES) + 4)
        top.addWidget(self.name_label, 1)
        self.state_label = QLabel("未配置")
        self.state_label.setAlignment(Qt.AlignCenter)
        self._style_state("未配置", "#616A73")
        self._state_min_w = (
            fit_text_width(self.state_label, self.STATE_CANDIDATES)
            + 2 * self.STATE_PAD_H + 4)
        self.state_label.setMinimumWidth(self._state_min_w)
        self.state_label.setMaximumWidth(self._state_min_w)
        top.addWidget(self.state_label)
        self.body.addLayout(top)

        # ---- 当前开度大字（% 与 ° 同一行两个标签）----
        # [两个标签] pos 是主读数（渐变色大字）、deg 是同基线的角度副读数
        # （次要色、小一号）——合成一个富文本会在 set_value 时整段重拼，
        # 两个标签各自 setText 更简单（行高由两者最大者决定，恒定）。
        pos_row = QHBoxLayout()
        pos_row.setSpacing(10)
        self.pos_label = QLabel("--")
        self.pos_label.setStyleSheet(
            theme.value_label_qss(color=theme.CLR_COOL, size=34))
        pos_row.addWidget(self.pos_label)
        self.deg_label = QLabel("--")
        self.deg_label.setStyleSheet(
            "QLabel { font-size: 22px; color: palette(mid);"
            " background: transparent; }")
        self.deg_label.setAlignment(Qt.AlignBottom | Qt.AlignLeft)
        pos_row.addWidget(self.deg_label)
        pos_row.addStretch(1)
        self.body.addLayout(pos_row)

        # ---- 0..100 开度滑块（触摸按哪跳哪；与智能执行器卡共用一份）----
        slider_row = QHBoxLayout()
        slider_row.setSpacing(8)
        slider_row.addWidget(QLabel("开度"))
        self.slider = TouchSlider(Qt.Horizontal)
        self.slider.setRange(0, 100)
        self.slider.setMinimumHeight(56)
        self.slider.setTracking(True)
        self.slider.setMinimumWidth(260)
        self.slider.valueChanged.connect(self._on_moved)
        self.slider.sliderReleased.connect(self._on_released)
        slider_row.addWidget(self.slider, 1)
        self.body.addLayout(slider_row)

        # ---- 目标/提示恒占位行 ----
        # [恒占位，别用 setVisible] 同 SmartValveCard 提示行：固定高度、
        # 长文案省略号 + tooltip，无文案只清字，行高不变 ⇒ 卡片不跳。
        self.hint_label = QLabel("")
        self.hint_label.setWordWrap(False)
        self.hint_label.setStyleSheet(
            "QLabel { color: palette(mid); font-size: 18px;"
            " background: transparent; }")
        from PyQt5.QtGui import QFontMetrics
        self.hint_label.setFixedHeight(
            QFontMetrics(self.hint_label.font()).lineSpacing() + 2)
        # [横向不参与最小宽计算] 长提示（故障文案/闸门原因）不撑宽卡片，
        # 按卡片当前宽度省略显示（同 SmartValveCard.hint_label 口径）。
        self.hint_label.setSizePolicy(QSizePolicy.Ignored, QSizePolicy.Fixed)
        self._hint_text = ""
        self.body.addWidget(self.hint_label)

        # ---- 下发去抖（松手立即发；拖动停手 250ms 发）----
        self._syncing = False
        self._send_timer = QTimer(self)
        self._send_timer.setSingleShot(True)
        self._send_timer.setInterval(SMART_SEND_DELAY_MS)
        self._send_timer.timeout.connect(self._on_settled)

        # ---- 开度渐变（智能执行器卡同款：整条轨道同色 32 档）----
        self._band_now = None
        self._band_theme_gen = theme.generation()
        self._sync_band(self.slider.value())

    # ---- 滑块交互（下发口径见 SmartValveCard，同一份实现思路）----

    def _on_moved(self, value):
        """拖动/点按中：只更新显示 + 重置去抖计时（不下发）。"""
        if self._syncing:
            return
        self.pos_label.setText("%d %%" % int(value))
        self._sync_band(value)            # 分档着色（跨档才改样式）
        self._send_timer.start()

    # ---- 开度渐变（与 SmartValveCard 同源，只换持有者）----

    def _pos_color(self, value):
        lo, hi = self.POS_RANGE
        t = (float(value) - lo) / (hi - lo)
        t = 0.0 if t < 0.0 else (1.0 if t > 1.0 else t)
        t = round(t * self.POS_GRADIENT_STEPS) / self.POS_GRADIENT_STEPS
        return theme.gradient_color(lo + t * (hi - lo), lo, hi) \
            or theme.CLR_INFO

    def _band_qss(self, color, tokens=None, hover_color=None):
        """滑条 own-QSS：整条轨道 + 手柄同一个当前值色（智能执行器卡同款）。"""
        tok = tokens if tokens is not None else theme.theme_tokens()
        hov = hover_color or color
        return (
            "QSlider::groove:horizontal { height: 10px; background: %s;"
            " border-radius: 5px; }\n"
            "QSlider::handle:horizontal { background: %s;"
            " border: 1px solid %s; width: 34px; height: 34px;"
            " margin: -12px 0; border-radius: 17px; }\n"
            "QSlider::handle:horizontal:hover { background: %s; }\n"
            "QSlider::handle:horizontal:pressed { background: %s; }\n"
            "QSlider::groove:horizontal:disabled { background: %s; }\n"
            "QSlider::handle:horizontal:disabled { background: %s;"
            " border: 1px solid %s; }"
            % (color, color, color, hov, hov,
               tok.get("scroll_handle", theme.CLR_BORDER_SOFT),
               tok.get("border_soft", theme.CLR_BORDER_SOFT),
               tok.get("border_sub", theme.CLR_BORDER_SUB)))

    def _sync_band(self, value):
        """按当前开度取渐变色，整条轨道 + 手柄 + 开度大字一起换色。"""
        gen = theme.generation()
        if self._band_theme_gen != gen:
            self._band_theme_gen = gen
            self._band_now = None
        color = self._pos_color(value)
        if color == self._band_now:
            return
        self._band_now = color
        tok = theme.theme_tokens()
        self.slider.setStyleSheet(self._band_qss(color, tok, color))
        self.pos_label.setStyleSheet(
            theme.value_label_qss(color=color, size=34))

    def _on_released(self):
        """松手：意图明确，立即提交（不等 250ms）。"""
        if self._syncing:
            return
        self._send_timer.stop()
        self._commit()

    def _on_settled(self):
        """停手 250ms：提交（单点滑槽不产生 released 走这里）。"""
        if self._syncing:
            return
        self._commit()

    def _commit(self):
        if self._on_commit:
            self._on_commit(float(self.slider.value()))

    def is_interacting(self):
        """操作员正在动它（拖动中或去抖计时未走完）⇒ 遥测暂不回拉。"""
        return self.slider.isSliderDown() or self._send_timer.isActive()

    def adopt(self, pos, deg=None):
        """遥测回显：滑块/大字/角度回到服务端值（_syncing 防触发下发）。"""
        self._syncing = True
        try:
            value = int(round(float(pos)))
            value = max(0, min(100, value))
            if self.slider.value() != value:
                self.slider.setValue(value)
            self.pos_label.setText("%.1f %%" % float(pos))
            if deg is not None:
                self.deg_label.setText("%.2f°" % float(deg))
        finally:
            self._syncing = False
        # [回显也按档位着色] _on_moved 在 _syncing 下早退（防误下发），
        # 档位色必须在这里补上（跨档才 setStyleSheet，同拍同值早退）。
        self._sync_band(self.slider.value())

    # ---- 状态落地 ----

    def resizeEvent(self, event):
        """卡片宽度变了 ⇒ 提示行按新宽度重新省略（同 SmartValveCard）。"""
        Card.resizeEvent(self, event)
        self._refresh_hint()

    def _refresh_hint(self):
        text = self._hint_text or ""
        if not text:
            self.hint_label.setText("")
            return
        self.hint_label.setText(elide_text(self.hint_label, text))
        self.hint_label.setToolTip(text)

    def _style_state(self, text, color):
        self.state_label.setText(text)
        self.state_label.setStyleSheet(
            "QLabel { color: #FFFFFF; background-color: %s; border-radius: 9px;"
            " padding: 2px %dpx; font-size: 18px; font-weight: bold; }"
            % (color, self.STATE_PAD_H))

    def name_text(self):
        """名称全文（标签里可能是按宽度省略过的）。"""
        return self._name_text

    def apply_state(self, item, blocked_reason, adopt_display=True):
        """把服务端下发的状态刷到卡片上（item = model.dosing_valve 的直读值）。

        :param item: dict（online/ready/pos/deg/target/targetDeg/state/
            text/bus/unitId/raw）
        :param blocked_reason: 非空时禁用滑块并显示原因
        :param adopt_display: False = 命令后 pending 窗口内，遥测**不回拉**
            滑块/大字（等真正的新位置回报）；徽标/提示照常刷新。

        [离线/未配置/被闸 ⇒ 滑块禁用] 控制闸沿用页面传入的
        control_blocked_reason()（自动模式/权限/未连接），未配置与离线
        是本卡自己的可用性事实。
        """
        ready = bool(item.get("ready", False))
        online = bool(item.get("online", False))
        try:
            state = int(item.get("state", proto.HsfValveState.Unknown) or 0)
        except (TypeError, ValueError):
            state = proto.HsfValveState.Unknown

        self._name_text = str(item.get("name") or "加药调节阀")
        self.name_label.setText(elide_text(self.name_label, self._name_text))
        self.name_label.setToolTip(self._name_text)

        # 状态徽标：未配置 > 离线 > 运行状态
        if not ready:
            self._style_state("未配置", "#616A73")
        elif not online:
            self._style_state("离线", "#9E9E9E")
        else:
            text, color = VALVE_STATE_TEXT.get(
                state, ("状态未知", "#9E9E9E"))
            self._style_state(text, color)

        # 滑块可用性
        self.slider.setEnabled(ready and online and not blocked_reason)

        # 开度大字 + 角度 + 滑块回显（pending 窗口内不回拉；拖动中不抢）
        pos = item.get("pos")
        deg = item.get("deg")
        try:
            pos = None if pos is None else float(pos)
        except (TypeError, ValueError):
            pos = None
        try:
            deg = None if deg is None else float(deg)
        except (TypeError, ValueError):
            deg = None
        if pos is None:
            self.pos_label.setText("--")
            self.deg_label.setText("--")
        elif adopt_display and not self.is_interacting():
            self.adopt(pos, deg)

        # 提示行：站号/总线 + 目标 + 状态说明 + 闸门原因（恒占位）
        parts = []
        try:
            unit = int(item.get("unitId", 0) or 0)
        except (TypeError, ValueError):
            unit = 0
        bus = str(item.get("bus") or "")
        if unit > 0 and bus:
            parts.append("站 %d · %s 路" % (unit, bus.upper()))
        elif unit > 0:
            parts.append("站 %d" % unit)
        target = item.get("target")
        target_deg = item.get("targetDeg")
        try:
            target = None if target is None else float(target)
        except (TypeError, ValueError):
            target = None
        if target is not None and target >= 0:
            if isinstance(target_deg, (int, float)) and target_deg >= 0:
                parts.append("目标 %.1f%%（%.2f°）"
                             % (target, float(target_deg)))
            else:
                parts.append("目标 %.1f%%" % target)
        else:
            parts.append("目标 --")
        if ready and online and state == proto.HsfValveState.Moving:
            parts.append("动作中…")
        text = str(item.get("text") or "")
        if text:
            parts.append(text)
        if blocked_reason:
            parts.append("控制已禁用：%s" % blocked_reason)
        self._hint_text = " · ".join(parts)
        self._refresh_hint()


class ValvePage(Page):
    """6 路电磁阀总览页（下含「智能执行器」区块）。"""

    #: [2026-12-02] 加订智能执行器遥测主题（TOPIC_SMART_VALVE_STATUS）。
    #: [2026-12-03] 加订加药调节阀遥测主题（TOPIC_DOSING_VALVE_STATUS）。
    TOPICS = (proto.TOPIC_VALVE_STATUS, proto.TOPIC_SMART_VALVE_STATUS,
              proto.TOPIC_DOSING_VALVE_STATUS)

    #: 每行卡片数（宽屏 3 列 × 2 行 = 6 路）。
    COLUMNS = 3

    #: 智能执行器卡每行上限（卡更宽；窄窗自适应减少）。
    SMART_VALVE_COLUMNS = SMART_VALVE_COLUMNS

    #: 命令后旧遥测不回拉滑块的窗口（毫秒）。
    SMART_VALVE_PENDING_MS = SMART_VALVE_PENDING_MS

    def __init__(self, ctx):
        Page.__init__(self, ctx)
        self.add_header("电动球阀", "%d 路 · 1 路输出 + 2 路到位反馈"
                        % proto.HSF_VALVE_COUNT)

        # ---- 顶部：控制可用性提示 ----
        # [恒占位] 与卡片提示行同款：不 setVisible。横幅出现/消失会把整张
        # 卡片网格往下推（用户反馈的「布局变化有点大」第二来源）。改为永远
        # 占一行、高度按当前字体实测固定；无内容时文字留空且**去掉底色/
        # 边框**（视觉上等于没有横幅，但布局不变），有内容才上色。
        self.gate_label = QLabel("")
        self.gate_label.setWordWrap(True)
        from PyQt5.QtGui import QFontMetrics
        self._gate_empty_qss = (
            "QLabel { color: transparent; background: transparent;"
            " border: 1px solid transparent; padding: 6px 10px;"
            " font-size: 18px; }")
        self._gate_alert_qss = (
            "QLabel { color: #B26500; background-color: #FFF4E5;"
            " border: 1px solid #FFD8A8; border-radius: 4px;"
            " padding: 6px 10px; font-size: 18px; }")
        self.gate_label.setStyleSheet(self._gate_empty_qss)
        self.gate_label.setText(" ")
        self.gate_label.setFixedHeight(
            QFontMetrics(self.gate_label.font()).lineSpacing() + 16)
        self.root.addWidget(self.gate_label)

        # ---- 卡片网格 ----
        grid_host = QWidget()
        grid = QGridLayout(grid_host)
        grid.setContentsMargins(0, 0, 0, 0)
        grid.setSpacing(12)
        self._grid_host = grid_host
        self._grid = grid
        self._cols = 0
        self.cards = []
        for index in range(proto.HSF_VALVE_COUNT):
            card = ValveCard(index, self._request_control)
            grid.addWidget(card, index // self.COLUMNS,
                           index % self.COLUMNS)
            self.cards.append(card)
        self.root.addWidget(grid_host)
        self.root.addStretch(1)
        # [列数随宽度自适应] 见 _adapt_columns 的说明。
        grid_host.installEventFilter(self)
        # 视口变了也要重排（内容最小宽比视口大时，网格容器自身宽度不变
        # ⇒ 只盯容器会漏掉视口变化）。
        self.scroll.viewport().installEventFilter(self)

        #: 最近一次收到的 6 路状态（dict: index -> item dict）
        self._items = {}

        # ---- 智能执行器区块（2026-12-02；动态按服务端 count 建卡）----
        #: 区块宿主（count=0 时整块不存在 ⇒ 页面上没有这一段）。
        self.smart_section = None
        #: index -> SmartValveCard（count 变化时整块重建）。
        self.smart_cards = {}
        self._smart_grid = None
        self._smart_count = 0
        self._smart_cols = 0
        #: index -> pending 截止时刻（单调毫秒）：窗口内旧遥测不回拉滑块。
        self._smart_pending_ms = {}

        # ---- 加药调节阀区块（2026-12-03；智能执行器区块之后）----
        # [常驻单卡] 单台设备（模型恒有对象），但**没收到过任何帧**时区块
        # 不出现（与智能执行器"0 台整块不存在"同口径——老服务端/未装配
        # 不显示一块恒 "--" 的死卡）。
        self._dosing_seen = False
        self.dosing_section = None
        self.dosing_card = None
        #: 命令后旧遥测不回拉滑块的截止时刻（单调毫秒）。
        self._dosing_pending_ms = 0

    def _set_gate(self, text):
        """顶部横幅统一入口：有文案上色、无文案透明占位（**布局恒定**）。"""
        text = text or ""
        self.gate_label.setText(text or " ")
        self.gate_label.setStyleSheet(self._gate_alert_qss if text
                                      else self._gate_empty_qss)

    # ---- 网格自适应（宁可多几行也不裁字）----

    def _adapt_columns(self):
        """按**当前可用宽**决定每行排几张卡。

        [为什么] 原来固定 3 列：窄窗（板端竖屏 800×1280 / 640×900）时
        3×卡片最小宽 > 视口 ⇒ 页面出**横向滚动条**、卡片被压到最小宽
        以下 ⇒ 卡片里的名称/状态徽标被硬裁（实测"电动球阀1"少 4px、
        "未配置"被裁成"未配"）。⇒ 与 page_base.adaptive_columns 同款
        纪律：**装不下就少排一列**（宁可多几行也不裁字）。

        [卡片宽怎么量] 用卡片自己的 minimumSizeHint（= 内容算出来的最小
        宽）——不写死像素 ⇒ 字号缩放后依然成立。

        [为什么按**视口**宽算、而不是网格容器自己的宽] 网格容器的宽 =
        页面内容宽，而内容宽 ≥ 视口宽（内容最小宽更大时页面会出横向
        滚动条）⇒ 用容器宽算会**自我循环**：3 列 ⇒ 内容最小宽变大 ⇒ 容器
        变宽 ⇒ 「3 列放得下」⇒ 永远 3 列 ⇒ 窄窗仍是横向滚动 + 卡片被
        压扁。⇒ 取**滚动区视口**宽（= 用户真正看得到的宽度）来定列数。
        """
        avail = self._viewport_w()
        if avail <= 0:
            return                       # 布局还没稳定 ⇒ 下一拍再来
        card_min = 1
        for c in self.cards:
            try:
                card_min = max(card_min, int(c.minimumSizeHint().width()))
            except Exception:           # noqa: BLE001
                continue
        spacing = int(self._grid.spacing())
        cols = max(1, min(int(self.COLUMNS),
                          (avail + spacing) // (card_min + spacing)))
        if cols == self._cols:
            return
        self._cols = cols
        for c in self.cards:
            self._grid.removeWidget(c)
        for i, c in enumerate(self.cards):
            self._grid.addWidget(c, i // cols, i % cols)
        # [同拍适配智能执行器区] 视口变了两块网格都要重排（下面自己判
        # 「列数没变就早退」，不会重复抖动）。
        self._smart_adapt_columns()

    def _smart_adapt_columns(self):
        """智能执行器卡按当前视口宽自适应列数（口径同 _adapt_columns）。"""
        if not self.smart_cards or self._smart_grid is None:
            return
        avail = self._viewport_w()
        if avail <= 0:
            return
        card_min = 1
        for c in self.smart_cards.values():
            try:
                card_min = max(card_min, int(c.minimumSizeHint().width()))
            except Exception:                       # noqa: BLE001
                continue
        spacing = int(self._smart_grid.spacing())
        cols = max(1, min(int(self.SMART_VALVE_COLUMNS),
                          (avail + spacing) // (card_min + spacing)))
        if cols == self._smart_cols:
            return
        self._smart_cols = cols
        cards = sorted(self.smart_cards.items())
        for _i, c in cards:
            self._smart_grid.removeWidget(c)
        for i, (_idx, c) in enumerate(cards):
            self._smart_grid.addWidget(c, i // cols, i % cols)

    def _viewport_w(self):
        """页面滚动区的**视口**宽（用户真正看得到的宽度）。"""
        try:
            return int(self.scroll.viewport().width())
        except Exception:                               # noqa: BLE001
            return 0

    def eventFilter(self, obj, event):
        """视口/网格尺寸变了 ⇒ 重排列数（窄窗少排一列，别裁字）。"""
        from PyQt5.QtCore import QEvent
        if event.type() == QEvent.Resize:
            if obj is self._grid_host:
                self._adapt_columns()
            elif obj is self.scroll.viewport():
                self._adapt_columns()
        return QWidget.eventFilter(self, obj, event)

    # ---- 控制 ----
    def _request_control(self, index, want_on):
        reason = self.ctx.control_blocked_reason()
        if reason:
            self.ctx.set_status("禁止操作：%s" % reason)
            return
        card = self.cards[index]
        if not card.btn_open.isEnabled() and not card.btn_close.isEnabled():
            return
        self.ctx.set_status("%s → 正在%s…"
                            % (card.name_text(),
                               "开阀" if want_on else "关阀"))

        def _done(code, dtype, data):
            """阀控制应答（**网络线程**）：全部改动投递到 UI 线程。

            [这是崩溃点] 原实现在这里直接调 `card.name_label.text()`
            （读控件）和 `self._apply_doc()`（重建卡片）——从网络线程碰
            QWidget 会让 Qt **直接崩进程**，且没有任何 Python traceback。
            实测症状：点"开阀/关阀"后界面立刻消失。
            """
            from . import bson
            try:
                doc = bson.decode(data) if dtype == proto.DATATYPE_BSON else {}
            except ValueError:
                doc = {}
            ok = bool(doc.get("ok"))
            err = doc.get("err", "未知原因")

            def _apply():
                if ok:
                    # [按服务端的处置结果给不同文案] 服务端可能做三件不同
                    # 的事：真动了 / 动作中重发但不重置计时 / 已到位什么都没
                    # 做。统一显示"命令已受理"会让用户以为重复点击也生效了，
                    # 而实际上服务端是为了防"卡阀被反复点击掩盖超时"才这么干。
                    result = doc.get("v%d_%s" % (index,
                                                 proto.KEY_VALVE_CMD_RESULT))
                    text = VALVE_CMD_TEXT.get(result, "命令已受理")
                    self.ctx.set_status("%s %s"
                                        % (card.name_label.text(), text))
                    self._apply_doc(doc)
                else:
                    self.ctx.set_status("%s 操作失败：%s"
                                        % (card.name_label.text(), err))
            self.ctx.bridge.run_in_ui(_apply)

        def _err(msg):
            self.ctx.bridge.run_in_ui(
                lambda: self.ctx.set_status(
                    "%s 操作失败：%s" % (card.name_text(), msg)))

        self.ctx.bridge.request(proto.CMD_VALVE_CONTROL,
                                {"index": int(index), "on": bool(want_on)},
                                on_done=_done, on_error=_err)

    # ---- 智能执行器（2026-12-02）----
    #
    # [单一事实源] 推送（TOPIC_SMART_VALVE_STATUS）/ 快照应答
    # （CMD_SMART_VALVE_SNAPSHOT）/ 控制应答（CMD_SMART_VALVE_CONTROL）
    # 是**同一键空间**（count + s{i}_*）。推送由 bridge 落进
    # model.smart_valve；快照/控制应答由本页也写回 model.smart_valve；
    # refresh() 只从 model 读 ⇒ 三条路永远同一份数据（与 6 路阀页的
    # 「点一下没反应」实锅同一修法）。

    def _smart_state(self):
        """model 里的智能执行器状态（未收到任何帧时 items 为空）。"""
        model = getattr(self.ctx.bridge, "model", None)
        return getattr(model, "smart_valve", None) if model is not None \
            else None

    def _smart_name(self, index):
        st = self._smart_state()
        name = st.name_of(index) if st is not None else ""
        return name or ("智能执行器%d" % (index + 1))

    def _smart_teardown(self):
        """0 台 ⇒ 整块移除（区块不占位、不显示）。"""
        section = self.smart_section
        if section is None:
            return
        self.root.removeWidget(section)
        section.deleteLater()
        self.smart_section = None
        self.smart_cards = {}
        self._smart_grid = None
        self._smart_count = 0
        self._smart_cols = 0

    def _smart_rebuild(self, count, indexes=None):
        """按台数重建区块（台数变化是配置级事件，整块重建最不易漏）。

        :param count: 可见台数（停用台已过滤，_smart_count 语义 = 建卡数）。
        :param indexes: 实际要建卡的**原始 item 下标**列表（停用台被剔除后
            剩余台的下标可能不连续，如 0 停用、剩 1）。缺省 None = 0..count-1
            （兼容未传的调用）。卡以原始下标为键，保证遥测落地与控制下发
            （CMD_SMART_VALVE_CONTROL 的 index）都对准同一台设备。
        """
        self._smart_teardown()
        host = QWidget()
        lay = QVBoxLayout(host)
        lay.setContentsMargins(0, 2, 0, 0)
        lay.setSpacing(6)
        grid_host = QWidget()
        grid = QGridLayout(grid_host)
        grid.setContentsMargins(0, 0, 0, 0)
        grid.setSpacing(12)
        lay.addWidget(grid_host)
        # 插在 6 路阀网格之后、页尾 stretch 之前（保持页面顺序稳定）；
        # indexOf 失手（-1）时落到 stretch 前一格，别插到页头去。
        pos = self.root.indexOf(self._grid_host)
        if pos < 0:
            pos = self.root.count() - 2
        self.root.insertWidget(pos + 1, host)
        self.smart_section = host
        self._smart_grid = grid
        self._smart_count = count
        self.smart_cards = {}
        if indexes is None:
            indexes = list(range(count))
        for card_pos, index in enumerate(indexes):
            card = SmartValveCard(index, self._request_position)
            grid.addWidget(card, card_pos // self.SMART_VALVE_COLUMNS,
                           card_pos % self.SMART_VALVE_COLUMNS)
            self.smart_cards[index] = card
        self._smart_cols = 0
        self._smart_adapt_columns()

    def _refresh_smart(self):
        """从 model 读最新快照：台数变了重建区块，逐卡落地状态。"""
        st = self._smart_state()
        items = dict(st.items) if st is not None else {}
        # [停用隐藏 2026-12-15] 服务端停用某台时发 s{i}_text="已停用"（无独立
        # disabled 键，SV 走 s{i}_ 前缀）；过滤掉停用台再建卡——避免停用台
        # 占位，重新启用后 text 变化 ⇒ keys 变化自然重建回来。
        items = {i: v for i, v in items.items()
                 if str(v.get("text") or "") != "已停用"}
        if not items:
            # 没有数据 = 服务端 0 台（或没装配/全停用）：区块整块不出现。
            self._smart_teardown()
            return
        # 建卡数取**过滤后**的台数（不拿 st.count 建出停用台的空卡）；
        # _smart_count 语义仍是"当前建卡数"。
        n = len(items)
        if (n != self._smart_count
                or set(self.smart_cards) != set(items)):
            # 传原始下标（停用台剔除后可能不连续，如 0 停、剩 1）——卡的
            # 字典键与下发 index 都必须是原始下标，不能拿 0..n-1 顶替。
            self._smart_rebuild(n, sorted(items))
        self._smart_apply_cards(items)

    def _smart_apply_cards(self, items):
        """逐卡落地（pending 窗口内的台不回拉滑块）。"""
        reason = self.ctx.control_blocked_reason()
        now = _now_ms()
        for index, card in self.smart_cards.items():
            pending = now < self._smart_pending_ms.get(index, 0)
            card.apply_state(items.get(index, {}), reason,
                             adopt_display=not pending)

    def _smart_apply_doc(self, doc):
        """快照/控制应答落地：**先写回 model**（与推送同一事实源）再刷新。"""
        st = self._smart_state()
        if st is not None:
            st.apply(doc)
        self._refresh_smart()

    def _smart_restore(self, index):
        """命令失败 ⇒ 清 pending、滑块/大字恢复遥测值。"""
        self._smart_pending_ms.pop(index, None)
        card = self.smart_cards.get(index)
        st = self._smart_state()
        if card is not None and st is not None:
            pos = st.pos_of(index)
            if pos is not None:
                card.adopt(pos)

    # ---- 加药调节阀（2026-12-03）----
    #
    # [单一事实源] 推送（TOPIC_DOSING_VALVE_STATUS）/ 快照应答
    # （CMD_DOSING_VALVE_SNAPSHOT）/ 控制应答（CMD_DOSING_VALVE_CONTROL）
    # 是**同一键空间**。推送由 bridge 落进 model.dosing_valve；快照/控制
    # 应答由本页也写回 model.dosing_valve；refresh() 只从 model 读
    # ⇒ 三条路永远同一份数据（与智能执行器同款）。

    def _dosing_state(self):
        """model 里的加药调节阀状态（未收到任何帧时 updated_ms=0）。"""
        model = getattr(self.ctx.bridge, "model", None)
        return getattr(model, "dosing_valve", None) if model is not None \
            else None

    def _dosing_teardown(self):
        """收过帧后数据消失（不会发生，防御性兜底）⇒ 整块移除。"""
        section = self.dosing_section
        if section is None:
            return
        self.root.removeWidget(section)
        section.deleteLater()
        self.dosing_section = None
        self.dosing_card = None

    def _dosing_build(self):
        """建加药调节阀区块（一次性；插在智能执行器区块之后）。"""
        host = QWidget()
        lay = QVBoxLayout(host)
        lay.setContentsMargins(0, 2, 0, 0)
        lay.setSpacing(6)
        card = DosingValveCard(self._request_dosing_position)
        lay.addWidget(card)
        # 插在智能执行器区块之后、页尾 stretch 之前；smart 区块不存在时
        # 落在 6 路阀网格之后。indexOf 失手（-1）时落到 stretch 前一格。
        anchor = self.smart_section if self.smart_section is not None \
            else self._grid_host
        pos = self.root.indexOf(anchor)
        if pos < 0:
            pos = self.root.count() - 2
        self.root.insertWidget(pos + 1, host)
        self.dosing_section = host
        self.dosing_card = card

    def _refresh_dosing(self):
        """从 model 读最新快照：没收到过帧 ⇒ 区块不存在；收到 ⇒ 建块+落地。"""
        st = self._dosing_state()
        if st is None or not st.updated_ms:
            # 一帧都没收到 = 服务端没装配加药阀（或老服务端）：整块不出现。
            self._dosing_teardown()
            return
        # [停用隐藏 2026-12-15] 服务端停用该阀时发 text="已停用"（无独立
        # disabled 键，DV 走顶层键）；隐藏整块。重新启用后 text 变化 ⇒
        # 下一帧自然建回卡片。
        if st.text == "已停用":
            self._dosing_teardown()
            return
        if self.dosing_section is None or self.dosing_card is None:
            self._dosing_build()
        pending = _now_ms() < self._dosing_pending_ms
        item = {
            "online": st.online,
            "ready": st.ready,
            "pos": st.pos,
            "deg": st.deg,
            "target": st.target,
            "targetDeg": st.target_deg,
            "state": st.state,
            "text": st.text,
            "bus": st.bus,
            "unitId": st.unit_id,
            "raw": st.raw,
        }
        self.dosing_card.apply_state(item,
                                     self.ctx.control_blocked_reason(),
                                     adopt_display=not pending)

    def _dosing_apply_doc(self, doc):
        """快照/控制应答落地：先写回 model（与推送同一事实源）再刷新。"""
        st = self._dosing_state()
        if st is not None:
            st.apply(doc)
        self._dosing_seen = True
        self._refresh_dosing()

    def _dosing_restore(self):
        """命令失败 ⇒ 清 pending、滑块/大字恢复遥测值。"""
        self._dosing_pending_ms = 0
        card = self.dosing_card
        st = self._dosing_state()
        if card is not None and st is not None and st.pos is not None:
            card.adopt(st.pos, st.deg)

    def _request_dosing_position(self, pos):
        """加药阀滑块下发（松手/去抖两个入口的唯一收口）。

        闸门顺序同智能执行器：先 ctx.control_blocked_reason()（自动模式/
        权限/未连接），再本卡的可用性（未配置/离线拒绝）。命令在途与成功
        后的 3s 内旧遥测不回拉滑块（pending），失败恢复并在状态栏报错。
        """
        card = self.dosing_card
        if card is None:
            return
        reason = self.ctx.control_blocked_reason()
        if reason:
            self.ctx.set_status("禁止操作：%s" % reason)
            self._dosing_restore()
            return
        st = self._dosing_state()
        if st is None or not (st.ready and st.online):
            self.ctx.set_status("%s 不可控制：未配置或从站失联"
                                % card.name_text())
            self._dosing_restore()
            return
        try:
            pos = max(0.0, min(100.0, float(pos)))
        except (TypeError, ValueError):
            self._dosing_restore()
            return
        name = card.name_text()
        # pending 从**发包时刻**起算（在途窗口也算，等应答/遥测刷新）。
        self._dosing_pending_ms = _now_ms() + SMART_VALVE_PENDING_MS
        self.ctx.set_status("%s → 设定开度 %.1f%%…" % (name, pos))

        def _done(code, dtype, data):
            """控制应答（**网络线程**）：改动投递到 UI 线程（同智能执行器）。"""
            from . import bson
            try:
                doc = bson.decode(data) if dtype == proto.DATATYPE_BSON \
                    else {}
            except ValueError:
                doc = {}
            ok = bool(doc.get(proto.KEY_OK))
            err = str(doc.get(proto.KEY_ERR) or "未知原因")

            def _apply():
                if ok:
                    # 应答带全量快照 ⇒ 写回 model（同源），立即刷新界面；
                    # pending 顺延到「成功 + 3s」，盖住可能还在途的旧推送。
                    self._dosing_pending_ms = (
                        _now_ms() + SMART_VALVE_PENDING_MS)
                    self._dosing_apply_doc(doc)
                else:
                    self._dosing_restore()
                    self.ctx.set_status("%s 设定失败：%s" % (name, err))
            self.ctx.bridge.run_in_ui(_apply)

        def _err(msg):
            def _fail():
                self._dosing_restore()
                self.ctx.set_status("%s 设定失败：%s" % (name, msg))
            self.ctx.bridge.run_in_ui(_fail)

        # [超时 5s] 服务端处理 = FC06 写 + 现读一帧（应答带命令后的回显）
        # ——485 一问一答且同总线还有别的从站在轮（与智能执行器控制
        # 同口径，sim 实测秒级往返）；与 vfd_params/history 的 5s 同口径。
        self.ctx.bridge.request(
            proto.CMD_DOSING_VALVE_CONTROL,
            {proto.KEY_DV_CTRL_POS: float(pos)},
            on_done=_done, on_error=_err, timeout=5.0)

    def _request_position(self, index, pos):
        """滑块下发（松手/去抖两个入口的唯一收口）。

        闸门顺序与阀控制同精神：先 ctx.control_blocked_reason()（自动
        模式/权限/未连接），再本卡的可用性（未配置/离线拒绝）。命令在途
        与成功后的 3s 内旧遥测不回拉滑块（pending），失败恢复并在状态栏
        报错——不发假成功，也不让界面停在操作员没发的值上。
        """
        card = self.smart_cards.get(int(index))
        if card is None:
            return
        reason = self.ctx.control_blocked_reason()
        if reason:
            self.ctx.set_status("禁止操作：%s" % reason)
            self._smart_restore(index)
            return
        st = self._smart_state()
        if st is None or not (st.ready_of(index) and st.online_of(index)):
            self.ctx.set_status(
                "%s 不可控制：未配置或从站失联" % card.name_text())
            self._smart_restore(index)
            return
        try:
            pos = max(0.0, min(100.0, float(pos)))
        except (TypeError, ValueError):
            self._smart_restore(index)
            return
        name = self._smart_name(index)
        # pending 从**发包时刻**起算（在途窗口也算，等应答/遥测刷新）。
        self._smart_pending_ms[index] = _now_ms() + self.SMART_VALVE_PENDING_MS
        self.ctx.set_status("%s → 设定开度 %.1f%%…" % (name, pos))

        def _done(code, dtype, data):
            """控制应答（**网络线程**）：改动投递到 UI 线程（同阀控制）。"""
            from . import bson
            try:
                doc = bson.decode(data) if dtype == proto.DATATYPE_BSON \
                    else {}
            except ValueError:
                doc = {}
            ok = bool(doc.get(proto.KEY_OK))
            err = str(doc.get(proto.KEY_ERR) or "未知原因")

            def _apply():
                if ok:
                    # 应答带全量快照 ⇒ 写回 model（同源），立即刷新界面；
                    # pending 顺延到「成功 + 3s」，盖住可能还在途的旧推送。
                    self._smart_pending_ms[index] = (
                        _now_ms() + self.SMART_VALVE_PENDING_MS)
                    self._smart_apply_doc(doc)
                else:
                    self._smart_restore(index)
                    self.ctx.set_status("%s 设定失败：%s" % (name, err))
            self.ctx.bridge.run_in_ui(_apply)

        def _err(msg):
            def _fail():
                self._smart_restore(index)
                self.ctx.set_status("%s 设定失败：%s" % (name, msg))
            self.ctx.bridge.run_in_ui(_fail)

        # [超时 5s] 服务端处理 = FC06 写 + 现读一帧（应答带命令后的回显）
        # ——485 一问一答且同总线还有别的从站在轮，sim 实测往返 ~2.3s，
        # 默认 3s 在忙时会假超时（界面报"失败"而设备其实在动）。与
        # vfd_params/history 的 5s 同口径。
        self.ctx.bridge.request(
            proto.CMD_SMART_VALVE_CONTROL,
            {proto.KEY_SV_CTRL_INDEX: int(index),
             proto.KEY_SV_CTRL_POS: float(pos)},
            on_done=_done, on_error=_err, timeout=5.0)

    # ---- 数据落地 ----
    def _apply_doc(self, doc):
        """把服务端快照（含 v0_*/v1_* 前缀键）拆成每路 dict。

        [控制应答也走这里] 应答里同样带整帧 6 路状态，故与推送同一套解析。
        注意应答现在由服务端在**强制现读数字量模块之后**生成（见
        app._h_valve_control），所以这份数据是命令之后的新反馈，可直接落地。

        [必须同步写进 model] 本页面板 refresh() 优先从 model 取数（model 是
        推送的落地点）。若应答只写 `self._items` 不写 model，200ms 后下一拍
        **命令之前**的旧推送会把刚拿到的应答状态覆盖回去 —— 症状正是
        "点第一下没反应"。故应答与推送必须汇入同一个事实源。
        """
        count = int(doc.get("count", 0) or 0)
        items = {}
        for index in range(min(count, proto.HSF_VALVE_COUNT)):
            prefix = "v%d_" % index
            items[index] = {
                key[len(prefix):]: value
                for key, value in doc.items() if key.startswith(prefix)
            }
        self._items = items
        # 写回 model：让周期刷新与应答看到同一份数据。
        model = getattr(self.ctx.bridge, "model", None)
        valves = getattr(model, "valve", None) if model is not None else None
        if valves is not None and items:
            valves.items = dict(items)
        reason = self.ctx.control_blocked_reason()
        for index, card in enumerate(self.cards):
            card.apply_state(items.get(index, {}), reason)
        # [名字可能比默认名长] ⇒ 卡片最小宽变了 ⇒ 重排列数（别裁字）。
        self._adapt_columns()

        # 顶部提示（恒占位，不 setVisible）
        if reason:
            self._set_gate("控制已禁用：%s" % reason)
        else:
            unconfigured = sum(
                1 for item in items.values() if not item.get("ready", False))
            if unconfigured:
                self._set_gate(
                    "%d 路点位未配置（服务端 config 的 valves.items 里补 "
                    "module/do/openDi/closeDi 即可启用）" % unconfigured)
            else:
                self._set_gate("")

    # ---- 周期刷新 ----
    def on_enter(self):
        """入页拉一次快照（不依赖周期推送的首帧时机）。"""
        def _done(code, dtype, data):
            """快照应答（**网络线程**）：_apply_doc 会重建卡片，必须投递。"""
            from . import bson
            try:
                doc = bson.decode(data) if dtype == proto.DATATYPE_BSON else {}
            except ValueError:
                return
            if doc.get("count") is not None:
                self.ctx.bridge.run_in_ui(lambda: self._apply_doc(doc))

        def _smart_done(code, dtype, data):
            """智能执行器快照应答（**网络线程**）：写回 model 后整块刷新。"""
            from . import bson
            try:
                doc = bson.decode(data) if dtype == proto.DATATYPE_BSON else {}
            except ValueError:
                return
            if doc.get(proto.KEY_SV_COUNT) is not None:
                self.ctx.bridge.run_in_ui(
                    lambda: self._smart_apply_doc(doc))

        def _dosing_done(code, dtype, data):
            """加药阀快照应答（**网络线程**）：写回 model 后整块刷新。"""
            from . import bson
            try:
                doc = bson.decode(data) if dtype == proto.DATATYPE_BSON else {}
            except ValueError:
                return
            # 快照帧必有 online 键（与推送同键空间；坏帧/空帧不动区块）。
            if doc.get(proto.KEY_DV_ONLINE) is None:
                return
            self.ctx.bridge.run_in_ui(lambda: self._dosing_apply_doc(doc))

        self.ctx.bridge.request(proto.CMD_VALVE_SNAPSHOT, None, on_done=_done)
        # 智能执行器：入页同样先拉一次（推送 500ms 一拍，快照让区块首帧
        # 不必等推送；应答写进 model.smart_valve，与推送同一份事实源）。
        # [超时 5s] 服务端要现读 485（FC01 一帧），总线忙时一去一回要
        # 秒级（sim 实测 ~1.0s）；与 vfd_params/history 的 5s 同口径。
        self.ctx.bridge.request(proto.CMD_SMART_VALVE_SNAPSHOT, None,
                                on_done=_smart_done, timeout=5.0)
        # 加药调节阀：入页拉一次快照（服务端现读 FC03 0x0003；超时 5s
        # 同口径；应答写进 model.dosing_valve，与推送同一份事实源）。
        self.ctx.bridge.request(proto.CMD_DOSING_VALVE_SNAPSHOT, None,
                                on_done=_dosing_done, timeout=5.0)

    def refresh(self):
        """周期刷新：**从 model 取最新推送**，不要只用入页时那份快照。

        [实锅 2026-11-05：阀状态要点两下才变] 原来这里只读 `self._items`，
        而它只在「控制应答」和「入页快照」时被写入 —— 服务端每 200ms 推
        的 TOPIC_VALVE_STATUS 全进了 `model.valve`，页面**一次都没读过**。
        后果：卡片状态只能靠"下一次控制应答"推动，而那段窗口里显示的是
        上一拍的值，用户看到的就是"点第一下没反应、点第二下才动"。

        现在改成本处直接与 model 对齐（model 是推送的落地处，永远最新）：
        model 有数据就用它，没有才退回入页快照。
        """
        reason = self.ctx.control_blocked_reason()
        model_items = self._model_items()
        if model_items:
            self._items = model_items
        for index, card in enumerate(self.cards):
            item = self._items.get(index, {})
            card.apply_state(item, reason)
        if reason:
            self._set_gate("控制已禁用：%s" % reason)
        # 智能执行器区块：从 model.smart_valve 读最新推送（200ms 一拍）。
        self._refresh_smart()
        # 加药调节阀区块：从 model.dosing_valve 读最新推送（200ms 一拍）。
        self._refresh_dosing()
        self._drain_alarms()

    def _model_items(self):
        """从 model 取最新 6 路状态（推送的落地处）。

        :returns: {index: item_dict}；model 还没收到任何推送时返回 {}。

        [为什么不能直接信 self._items] 那是"页面最后一次被写"的快照，
        不是"最新"。推送进的是 model（bridge._apply_doc），页面必须从
        model 读才算跟上。
        """
        model = getattr(self.ctx.bridge, "model", None)
        valves = getattr(model, "valve", None) if model is not None else None
        if valves is None:
            return {}
        items = getattr(valves, "items", None)
        if not items:
            return {}
        return dict(items)

    def _drain_alarms(self):
        """把服务端推来的阀告警显示到状态栏与顶部横幅。

        [为什么只显示不判断] "超没超时、算不算故障"全在服务端算（现场满开
        满关约 10s，超时阈值 20s）。客户端只是复述服务端给的文案——两边各
        算一套必然对不上（服务端说超时、客户端觉得还早，或反之）。
        """
        model = getattr(self.ctx.bridge, "model", None)
        if model is None:
            return
        valves = getattr(model, "valve", None)
        if valves is None:
            return
        alarms = valves.drain_alarms()
        for alarm in alarms:
            name = alarm.get(proto.KEY_ALARM_VALVE_NAME, "阀")
            text = alarm.get(proto.KEY_ALARM_TEXT, "")
            kind = int(alarm.get(proto.KEY_ALARM_KIND, 0) or 0)
            if kind == proto.VALVE_ALARM_CLEARED:
                self.ctx.set_status("%s 已恢复：%s" % (name, text))
            else:
                self.ctx.set_status("%s 告警：%s" % (name, text))
                # 顶部横幅留一条最近的告警（不清除，直到下一条覆盖）。
                self._set_gate("⚠ %s：%s" % (name, text))
