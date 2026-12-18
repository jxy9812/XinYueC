# -*- coding: utf-8 -*-
"""监视类页面：数字量 / 模拟量 / 变频器 / 水质 / 流量。

对齐 C 端：
    pages/HsfMonitorDigital.c     → DigitalPage
    pages/HsfMonitorAnalog.c      → AnalogPage
    pages/HsfMonitorVfd.c         → VfdPage
    pages/HsfMonitorFlowMeter.c   → WaterPage（浊度×2）+ FlowPage
                                    （流量计 + 进水泵）
    [2026-11-22 用户定案] 「水质监测」拆成页 6「水质」与页 18「流量」；
    C 端**未拆**（仍是一页 HsfMonitorFlowMeter，含流量+浊度+泵）。
"""

import time
from collections import deque

from PyQt5.QtCore import Qt, QTimer
from PyQt5.QtGui import QColor, QPainter, QPen
from PyQt5.QtWidgets import (QComboBox, QGridLayout, QHBoxLayout, QLabel,
                             QPushButton, QSizePolicy, QSpinBox, QVBoxLayout,
                             QWidget)
# [QSlider/QStyle/QStyleOptionSlider 2026-12-02] 触摸滑块类已上移
# widgets.TouchSlider（下方 _TouchSlider 别名），这三个 Qt 名随之移走。

from . import proto, settings, theme
from .data_toolbar import MultiCheckCombo
from .page_base import DataTable, LampRow, Page, ToggleGrid, section_title
# [import 复用] 趋势图的配色/整型收缩直接取历史折线图的同一份定义，
# 不复制一份（两处图表读起来是同一套视觉口径）。
from .pages_other import LineChartDialog, _px
# [报警文案复用] 流量计报警位 → 中文（口径与 C 端 fmAlarmText 一致），
# 首页流量计卡与本页共用同一份定义，别各写各的。
from .model import (flow_alarm_text, mono_to_epoch_ms,
                    vfd_display_rpm, VFD_RPM_PER_HZ)
from .widgets import Card, TouchSlider


# ============================================================================
#                          监视 - 数字量
# ============================================================================

class DigitalPage(Page):
    """数字量监视/操作页（点数由服务端下发）。

    上下两区：DI 只读灯阵列、DO 可操作按钮阵。多台模块用顶部下拉切换。

    [为什么点数不能在客户端写死] 单模块物理 16 点，但该型号支持主从聚合
    （多台合成一台的地址空间，最多 32 点）。点数是**服务端说了算**且会随
    现场接线变化：写死 16 会让聚合后的上半区永远看不到，而服务端明明在发
    —— 表现为"界面只有 16 个灯，但服务端日志说 32"。故灯阵/按钮阵按快照里
    的 count 键**按需重建**。

    [现场当前 16 点] .12 已于 2026-11-06 下线拆除，只剩 .13 单台 16 点；
    聚合能力仍保留在协议与实现里，将来加第二台不用改客户端。

    [初值 16 只是占位] 首帧推送到达前还不知道真实点数，先摆 16 个格子；
    收到 count=32 的帧会自动重建成 32 个。
    """

    TOPICS = (proto.TOPIC_DIGITAL_STATUS,)

    #: 首帧到达前的占位格数（真实点数见快照 count）。
    PLACEHOLDER_COUNT = 16

    def __init__(self, ctx):
        Page.__init__(self, ctx)
        self.add_header("数字量", "点数由服务端下发")
        self._current_dev = 0
        #: 当前已按多少点布好阵（避免每拍重建）。
        self._laid_out = 0
        #: 两个卡片（点数变化时要同步调它们的最小高度）。
        self._di_card = None
        self._do_card = None

        # ---- 模块选择 ----
        top = QHBoxLayout()
        top.setSpacing(8)
        top.addWidget(QLabel("模块"))
        self.dev_combo = QComboBox()
        self.dev_combo.setMinimumWidth(160)
        self.dev_combo.currentIndexChanged.connect(self._on_dev_changed)
        top.addWidget(self.dev_combo)
        self.state_label = QLabel("--")
        self.state_label.setStyleSheet(theme.caption_label_qss())
        top.addWidget(self.state_label)
        top.addStretch(1)
        self.refresh_btn = QPushButton("请求快照")
        self.refresh_btn.clicked.connect(self._request_snapshot)
        top.addWidget(self.refresh_btn)
        self.root.addLayout(top)

        # ---- DI 区 ----
        di_card = Card("输入 DI（只读）")
        self.di_lamp = LampRow(self.PLACEHOLDER_COUNT, 8)
        di_card.add(self.di_lamp)
        self.root.addWidget(di_card)

        # ---- DO 区 ----
        do_card = Card("输出 DO（点击切换）")
        self.do_grid = ToggleGrid(self.PLACEHOLDER_COUNT, 8)
        self.do_grid.on_toggle = self._on_do_toggle
        do_card.add(self.do_grid)
        self.do_hint = QLabel("")
        self.do_hint.setStyleSheet(theme.caption_label_qss())
        do_card.add(self.do_hint)
        # [卡片不设死高度] 高度完全交给 Qt 布局：网格自己声明"我至少这么高"
        # （= 内容自然高度，见 page_base 的 _sync_min_height），卡片按内容
        # 自适应，外层滚动壳负责溢出。
        # 早前在这里按常数估高（56 + 行数×行高 + 24）⇒ 卡片被撑出一大片
        # 空白（用户截图：DI 卡下方、DO 标题下方各一条白带）；后来改成按
        # 手算行数算高度 ⇒ 折列那一帧算的是上一版行数，同样留白。
        # **不要在页面里算高度**：格子的最小高度由布局给，页面只管加卡片。
        self._di_card = di_card
        self._do_card = do_card
        # [卡片不吞多余高度] 竖向取 Maximum（= 内容高度）：页面有富余时由
        # 末尾的 stretch 吸收，**不在卡里留白**（用户截图：DI 卡下方、
        # DO 标题下方各一条白带）。横向仍 Preferred。
        for _c in (di_card, do_card):
            _c.setSizePolicy(QSizePolicy.Preferred, QSizePolicy.Maximum)
        self.root.addWidget(do_card)
        self.root.addStretch(1)

        self._sync_device_list()

    # ---- 设备列表 ----
    def _dev_name(self, i):
        """第 i 台数字量模块的显示名（服务端没给名字时的兜底）。

        [2026-11-17 用户定案「就一个数字量模块直接叫数字量吧」]
        单台现场直接叫「数字量」，不编造「数字量1/数字量2」；多台才编号。
        """
        st = self.ctx.model.digital.get(i)
        if st is not None and st.name:
            return st.name
        if self.ctx.model.digital_count() <= 1:
            return "数字量"
        return "数字量%d" % (i + 1)

    def _dev_label(self, i):
        """下拉项文本：**单台不挂序号**（就一台，"1 · " 反而像还有第二台）。"""
        name = self._dev_name(i)
        if self.ctx.model.digital_count() <= 1:
            return name
        return "%d · %s" % (i + 1, name)

    def _sync_device_list(self):
        """按 model 里已出现的模块重建下拉（服务端推几台就几台）。"""
        count = max(self.ctx.model.digital_count(), 0)
        want = max(count, 1)
        if self.dev_combo.count() == want:
            # 名字可能后到，更新文本但保持选中项。
            for i in range(want):
                self.dev_combo.setItemText(i, self._dev_label(i))
            return
        self.dev_combo.blockSignals(True)
        self.dev_combo.clear()
        for i in range(want):
            self.dev_combo.addItem(self._dev_label(i))
        self.dev_combo.blockSignals(False)
        self.dev_combo.setCurrentIndex(min(self._current_dev, want - 1))

    def _on_dev_changed(self, index):
        self._current_dev = max(0, index)
        self.refresh()

    def _request_snapshot(self):
        from . import bson
        def _done(code, dtype, data):
            """快照应答（**网络线程**）：只写 model（纯数据），不碰控件。"""
            try:
                doc = bson.decode(data) if dtype == proto.DATATYPE_BSON else {}
            except ValueError:
                return
            if doc and "name" in doc:
                self.ctx.model.digital_state(
                    int(doc.get("dev", 0) or 0)).apply(doc)
        self.ctx.bridge.request(proto.CMD_DIGITAL_SNAPSHOT,
                                {"dev": self._current_dev}, on_done=_done)

    # ---- DO 操作 ----
    def _on_do_toggle(self, index, want_on):
        reason = self.ctx.control_blocked_reason()
        if reason:
            self.ctx.set_status("禁止操作：%s" % reason)
            # 回滚按钮显示态（不允许的状态不能留在界面上骗人）。
            st = self.ctx.model.digital_state(self._current_dev)
            self.do_grid.set_state(index, st.do_bit(index))
            return
        self.ctx.set_status("正在写 DO%d = %s…" % (index, "通" if want_on else "断"))

        def _done(code, dtype, data):
            """DO 写应答（**网络线程**）：改动一律投递到 UI 线程。"""
            from . import bson
            try:
                doc = bson.decode(data) if dtype == proto.DATATYPE_BSON else {}
            except ValueError:
                doc = {}
            ok = bool(doc.get("ok"))
            dev_i = int(doc.get("dev", 0) or 0)
            do_mask = int(doc.get("do", 0) or 0)
            err = doc.get("err", "未知原因")

            def _apply():
                if ok:
                    dev = self.ctx.model.digital_state(dev_i)
                    dev.do = do_mask
                    self.ctx.bridge.dataUpdated.emit("digital")
                else:
                    self.ctx.set_status("写 DO%d 失败：%s" % (index, err))
            self.ctx.bridge.run_in_ui(_apply)

        def _err(msg):
            self.ctx.bridge.run_in_ui(
                lambda: self.ctx.set_status("写 DO%d 失败：%s" % (index, msg)))

        self.ctx.bridge.send_digital_control(self._current_dev,
                                             on_done=_done, on_error=_err,
                                             channel=index, on=want_on)

    # ---- 刷新 ----
    def _layout_for(self, count):
        """按点数布阵（点数未变则跳过，避免每拍重建控件）。"""
        count = max(0, int(count))
        if count == self._laid_out:
            return
        self.di_lamp.set_count(count)
        self.do_grid.set_count(count)
        # 卡片高度不用在这里算：网格自己声明了最小高度（内容自然高度），
        # 卡片按内容自适应（见 __init__ 里那段说明）。
        self._laid_out = count

    def refresh(self):
        self._sync_device_list()
        st = self.ctx.model.digital.get(self._current_dev)
        # [先布阵再取值] 点数来自服务端快照的 count；首帧未到时 st 可能是
        # None，此时保持占位格数，不把界面清成 0 格。
        total = int(getattr(st, "count", 0) or 0) if st is not None else 0
        if total <= 0:
            total = self.PLACEHOLDER_COUNT
        self._layout_for(total)

        if st is None or not st.is_fresh():
            for i in range(total):
                self.di_lamp.set_state(i, False)
                self.do_grid.set_state(i, False)
            self.state_label.setText("无数据（%s）"
                                     % ("离线" if st is None or not st.valid
                                        else "数据过期"))
            self.do_grid.set_enabled_all(False)
            self.do_hint.setText("设备数据不可用，DO 操作已禁用")
            return
        for i in range(total):
            self.di_lamp.set_state(i, st.di_bit(i))
            self.do_grid.set_state(i, st.do_bit(i))
            # 语义名（服务端下发；没有被占用的口给空串 → 只显示 CH/DO 号）。
            self.di_lamp.set_name(i, st.di_name(i))
            self.do_grid.set_name(i, st.do_name(i))
        # [位宽跟着点数走] 超过 16 点（聚合场景）要用 8 位十六进制，
        # 写成 %04X 会把上半区截掉，让人以为 bit16+ 恒为 0。
        digits = 8 if total > 16 else 4
        self.state_label.setText("DI 0x%0*X · DO 0x%0*X"
                                 % (digits, st.di, digits, st.do))
        reason = self.ctx.control_blocked_reason()
        self.do_grid.set_enabled_all(not reason)
        self.do_hint.setText("" if not reason else "操作已禁用：%s" % reason)


# ============================================================================
#                          监视 - 模拟量
# ============================================================================

class AnalogPage(Page):
    """8 路 4~20mA 模拟量监视。

    [四列：通道 / 名称 / 数值 / 单位]
    通道号与名字**分成两列**而不是拼在一起：通道号是接线/排查口径（现场说
    "第 1 个通道"），名字是工艺口径（"压差计"）。分开后既能按通道号扫视
    全部 8 路，也能一眼看出哪一路是压差计。没有名字的通道留空。

    [换算通道] 服务端配了工程量的通道（现场是通道0 接压差计）在该行内
    同时显示**原始 mA** 与**换算后的物理量**：`11.988 mA  0.499 MPa`。
    两个都留是刻意的 —— 原始值是唯一无歧义的真相（排查时按它判断是否低于
    量程下限，<4mA = **负压**），换算值是给人看的工艺量。量程由服务端配置，
    客户端不参与推导。
    """

    TOPICS = (proto.TOPIC_AI_STATUS,)

    #: 表头（通道号 / 名称 / 数值 / 单位）。
    HEADERS = ("通道", "名称", "数值", "单位")

    def __init__(self, ctx):
        Page.__init__(self, ctx)
        self.add_header("模拟量", "8 路 4~20 mA 输入")
        self._table = DataTable()
        self._table.set_headers(self.HEADERS)
        # 通道/名称/单位窄、数值最宽（要容纳"11.988 mA  0.499 MPa"两段）。
        self._table.set_column_weights((3, 3, 9, 2))
        self._table.set_rows([("通道 %d" % i, "", "--", "mA")
                              for i in range(8)])
        card = Card("通道读数")
        card.add(self._table)
        # 表格高度**交给布局**按内容算（表头 + 8 行实际行高），不钉死：
        # 钉死过 ⇒ 表内字号放大后真实行高变大 ⇒ 表格内部出竖向滚动条、
        # 末行「通道 7」被裁一半（2026-11-17 用户实报）。
        self._table.fit_to_content()
        self.root.addWidget(card)
        self.root.addStretch(1)

        self._raw_caption = QLabel("")
        self._raw_caption.setStyleSheet(theme.caption_label_qss())
        self.root.addWidget(self._raw_caption)

    def refresh(self):
        st = self.ctx.model.analog
        if not st.is_fresh():
            self._table.set_rows([("通道 %d" % i, "", "--", "mA")
                                  for i in range(st.channels)])
            self._raw_caption.setText("无数据（未订阅或设备离线）")
            return
        rows = []
        for i in range(st.channels):
            label = "通道 %d" % i
            # [名字独立取 2026-11-20 实锅] 原来只在"有换算值"时才给名字
            # ⇒ 断线通道（无换算值）名字消失（用户实报）。名字是**通道
            # 属性**，与当前有没有换算值无关。
            name = st.eng_name.get(i, "")
            if not st.channel_valid(i):
                rows.append((label, name, "--", "mA"))
                continue
            if st.has_engineering(i):
                # 换算行：数值列放两段纯数字，单位列放对应的两个单位。
                # [为什么不把单位写进数值文字] 单位列会空着，看起来像漏填；
                # 而数值里再带单位又和单位列重复。分开后一行读起来是
                # "11.988  0.499 | mA / MPa"，两段数字与两个单位一一对应。
                unit = st.eng_unit.get(i, "")
                value = "%.3f    %g" % (st.ma(i), st.eng.get(i, 0) / 1000.0)
                note = st.eng_note.get(i, "")
                if note:
                    value += "  " + note
                rows.append((label, name, value,
                             "mA / %s" % unit if unit else "mA"))
            else:
                # [断线 2026-11-20 用户实报] 没有换算值但**有说明**（服务端
                # engineering() 在 0mA 时返回 None + 「断线」）⇒ 把它显示
                # 出来：只写电流值会让现场以为"通道正常只是没标定"。
                text = "%.3f" % st.ma(i)
                _note = st.eng_note.get(i, "")
                if _note:
                    text += "  " + _note
                rows.append((label, name, text, "mA"))
        self._table.set_rows(rows)
        # [显示渐变 2026-11-24 用户「这些数字不仅在主界面上，其他界面也
        #  支持下」] 换算通道的数值格按各自量程上色（压差/温度/压力1/2
        # 同一条色带）；无换算/无效通道恢复正文色。
        for i in range(st.channels):
            item = self._table.table.item(i, 2)
            if item is None:
                continue
            color = None
            if st.channel_valid(i) and st.has_engineering(i):
                _rng = st.eng_range(i)
                if _rng is not None and st.eng_gradient(i):
                    color = theme.gradient_color(st.eng_value(i),
                                                 _rng[0], _rng[1])
            item.setForeground(QColor(color or theme.text_color()))
        raws = " ".join("CH%d=%dmV" % (i, st.raw[i])
                        for i in range(st.channels))
        self._raw_caption.setText("原始寄存器：" + raws)


# ============================================================================
#                          监视 - 变频器
# ============================================================================

#: [共用出处 2026-12-02] "按哪跳哪"的触摸滑块已上移到 widgets.TouchSlider
#: （智能执行器页同款 0..100 开度滑块共用一份）；这里沿用旧名 `_TouchSlider`，
#: 本文件内既有调用点（拖动调速条）零改动、行为逐字节不变。
_TouchSlider = TouchSlider


# ============================================================================
#                     实时趋势图（变频器 / 水质两页共用）
# ============================================================================

def _trend_num(value):
    """Y 轴刻度文本：按量级选小数位（1440 → "1440"、48.62 → "48.6"）。

    [为什么不用 %.4g] 小量程（浊度 0.04~0.05）会变成 "0.04458" 挤满轴；
    大量程（转速 1440）又要 4 位整数。按 |v| 分档给 0/1/2 位小数，宽度可控。
    """
    v = float(value)
    a = abs(v)
    if a >= 100:
        return "%.0f" % v
    if a >= 10:
        return "%.1f" % v
    return "%.2f" % v


def _trend_thin(points, max_points):
    """把一条序列抽稀到约 `max_points` 个点（保留每桶的首/末/最小/最大）。

    [为什么要抽稀 2026-11-24] 滚动窗从 60 点扩到 18000 点（1 小时 @200ms）
    后，最长范围一条曲线就是 18000 段 drawLine × 2~4 条序列，200ms 刷新
    一次；板端要边采 485 边重绘，纯画线就能吃掉可观 CPU。按像素桶抽稀后
    绘制量只跟控件宽度走（约 2×宽），与数据量无关。

    [为什么不是简单隔 N 取一] 浊度/流量这类曲线上的**尖峰**是现场最关心
    的东西，等距抽样会把尖峰整根丢掉（看起来"图表漏了报警"）。每桶保留
    首点、末点、最小值点、最大值点 ⇒ 包络不丢，形状与极值都还在。
    点按时间升序的输入/输出都保持不变。
    """
    n = len(points)
    if max_points < 4 or n <= max_points:
        return points
    # 每桶 4 个候选 ⇒ 桶数取 max_points/4，正好落在目标点数附近。
    bucket = max(1, n // max(1, max_points // 4))
    out = []
    for start in range(0, n, bucket):
        chunk = points[start:start + bucket]
        if not chunk:
            continue
        lo = min(chunk, key=lambda p: p[1])
        hi = max(chunk, key=lambda p: p[1])
        # 按时间序插入（首/末必留）；用"上一点"去重，同一坐标只画一次。
        for cand in (chunk[0], lo, hi, chunk[-1]):
            if not out or cand[0] != out[-1][0] or cand[1] != out[-1][1]:
                if not out or cand[0] >= out[-1][0]:
                    out.append(cand)
    return out


class TrendChart(QWidget):
    """实时趋势图：**滚动窗 + 视口归属仲裁**（QPainter 自绘，零依赖）。

    [2026-11-24] 滚动窗 60 点 → **18000 点**（最长 1 小时 @200ms），新增
    「范围」下拉与 Y 轴 0~max 等分，见下方常量与 `_visible_scale`。

    [为什么不用 LineChartDialog] 历史页的 LineChartDialog 是**顶层弹窗**，
    视口是"占全程的 0..1 比例"——它假设数据集不再变化。实时趋势的数据
    逐拍增长、窗口不断右移，还需要"用户接管视口后停写 / 一键跟随"的
    仲裁状态机，塞不进那个模型；故按约定在监视页内建轻量控件。表现口径
    （配色 / 悬停 / 滚轮缩放 / 整型收缩）仍与 LineChartDialog 保持同一套：
    SERIES_COLORS 与 _px 直接 import 复用，不复制一份。

    [对齐 C 端] 参照 HsfMonitorVfd.c 区 5（VFD_TREND_POINTS=60 滚动窗、
    vfdTrendFollowWindow 右缘贴最新追点、vfdTrendViewportSlot 视口仲裁、
    VFD_TREND_CATCHUP 右缘容差）与 HsfMonitorFlowMeter.c 趋势图区：
      a) 每序列一个 deque(maxlen=WINDOW_POINTS)：新遥测逐拍追加，超窗自动
         移除最旧（60 点 → 18000 点，2026-11-24 配合「范围」最长 1 小时）；
      b) 多序列独立存点（VFD=输出频率/给定频率/输出电流；
         水质=浊度1/浊度2/水温；流量=瞬时流量/流速/正反向累积），
         量纲不同**不做双 Y 轴**。Y 轴口径按页面数据特性选（2026-11-25）：
         · shared（VFD/水质页）：所有可见序列按真实值共用 0~全局最大值轴，
           Y 刻度是真值、各线高低直接可比（用户口径「Y 轴数值要对得上」）；
         · normalized（流量页）：公共 0~1 相对轴，各线按自身视口 max 满幅
           （四序列 115 m³ vs 0.00 差 4 个量级，真轴会把三条压在底边），
           真实量程由图例逐条标 min/max。气泡显示该时刻全部可见序列真值。
      c) 滚轮缩放 X 轴（指针锚点；纵轴是各序列自适应的，不被滚轮破坏）；
      d) 用户拖动/缩放后视口**接管**（停写：追点继续、窗口不再自动右移）；
         右缘推回实时点（容差 CATCHUP_MS）自动交还；「跟随」按钮/双击恢复。
         [与 C 端的一处口径差] C 端缩放后仍保持跟随（只改窗宽），本控件按
         任务口径缩放也接管——操作员"滚了一下"多半是想停在那一帧看。
      e) 悬停显示最近点的数值与时刻。

    [默认窗宽为何是 1 分钟] 滚动窗已扩到 18000 点（1 小时 @200ms），但
    缺省仍取 1 分钟：现场最常看"最近这一会儿"，窗太长会把曲线压成一条平线；
    要看更长直接选「范围」下拉（1/5/10/30/60 分钟）。缩放上/下限仍取 C 端
    口径的 1s / 1h。

    [重绘纪律] 追点 / 缩放 / 平移只改自身状态后调 update()（仅本控件
    重绘），不增删控件、不动布局——200ms 一拍的刷新不引起整页重排。

    [页面负责"逐拍"] 控件不猜哪一拍是新的：append() 来了就收。页面用
    `st.updated_ms` 判重（同一拍只喂一次），保证 deque 里一个遥测拍一个点。
    """

    #: 滚动窗保留点数（1 小时 @ 200ms = 18000；见 RANGE_CHOICES）。
    #: 用户 2026-11-24「时间范围太少了」⇒ 从 60 点扩到能覆盖最长 1 小时。
    WINDOW_POINTS = 18000

    #: 视口时间窗缺省宽（毫秒；1 分钟）。
    WIN_DEF_MS = 60000

    #: 时间窗上/下限（毫秒；最长 1 小时，与 RANGE_CHOICES 一致）。
    WIN_MIN_MS = 1000
    WIN_MAX_MS = 3600000

    #: 「范围」下拉档位（毫秒, 文案）。与 WINDOW_POINTS 联动：
    #: 200ms 采样 × 18000 点 = 3600s ⇒ 最长 1 小时不丢点。
    RANGE_CHOICES = (
        (60000, "1 分钟"),
        (300000, "5 分钟"),
        (600000, "10 分钟"),
        (1800000, "30 分钟"),
        (3600000, "1 小时"),
    )

    #: 恢复跟随的右缘容差（毫秒；对齐 C 端 VFD_TREND_CATCHUP ≈ 1px）。
    CATCHUP_MS = 50

    #: 可选采样间隔（毫秒）——「实时趋势」卡上的「刷新」下拉。
    #: 200 = 每拍都记（服务端推送 ~5Hz、页面节拍 200ms，等于当前行为）；
    #: 再快没有意义（数据本来就没有更细的分辨率），再慢曲线点变稀。
    SAMPLE_CHOICES = (200, 500, 1000, 2000)

    #: Y 轴口径（2026-11-25 用户定案）——多序列量纲/量程不同，怎么在一张
    #: 图上画由页面按数据特性选：
    #: · "shared" = 所有可见序列按**真实值**共用一条 0~全局最大值轴（水质
    #:   页 12.6 NTU / 4.4 NTU / 14.8℃、变频器页 50Hz/50Hz/几 A 都适用：
    #:   量级相近，共用轴能直接看出高低，Y 刻度标的是真值）；
    #: · "normalized" = 每条按自身视口 max 归一化到公共 0~1 轴（流量页四
    #:   序列 115 m³ vs 0.00 m³/h 差 4 个量级：真实共轴会把三个 0 值线压
    #:   在底边，改成各自满幅、Y 刻度标 0~1 "相对刻度"，真实量程看图例）。
    AXIS_SHARED = "shared"
    AXIS_NORMALIZED = "normalized"

    #: 绘图区边距：上留图例行、下留 X 轴刻度、**左留 Y 轴刻度**。
    #: [2026-11-22 用户「图例高度可以高一点」] 上边距 26 → 34：图例行
    #: 与顶部 Y 刻度/折线之间原来只剩 ~7px，1.5× 缩放后挤在一起；
    #: 加大后图例独享一条完整的顶部带，不再压住绘图区。
    MARGIN_L, MARGIN_T, MARGIN_R, MARGIN_B = 62, 34, 12, 30

    #: 图内文字（轴标签/图例/悬停气泡）的**基准**字号（px）。
    #: [为什么不再写死 11/12] 图表是全客户端**唯一**不跟全局缩放走的字
    #: （其它文字都走 theme.font_px）⇒ 界面缩放放到 150% 时，图例仍是
    #: 11px，看上去比别处小一大截（用户实报「图例文字太小了」）。
    #: ⇒ 字号与相关留白（色块/偏移/标签框）一律按全局比例换算。
    FONT_AXIS = 11
    FONT_LEGEND = 12
    FONT_BUBBLE = 12

    # [网格线颜色跟网页端同值 2026-11-17 用户「整体对齐 web 端的美化
    #  样式」] 网页端 --chart-grid = #D5DBE2（= 软描边色）；本端原
    #  #E3E6EB 更浅 ⇒ 白底上几乎看不见 ⇒ 图看着"没有网格"（两端
    #  结构其实一样：都有横向网格 + X 时刻刻度 + Y 量程刻度）。
    GRID_COLOR = "#D5DBE2"
    TEXT_COLOR = "#5A6572"
    #: 非跟随态角标色（琥珀，区别于序列色与故障红）。
    TAKEOVER_COLOR = "#B26A00"

    #: 悬停吸附的水平容差（像素；同 LineChartDialog.PICK_TOLERANCE 量级）。
    PICK_TOLERANCE = 24

    def __init__(self, series, parent=None, axis_mode=None):
        """:param series: [(key, 显示名), ...]；key 供页面 refresh() 追点。
        :param axis_mode: Y 轴口径（AXIS_SHARED/AXIS_NORMALIZED），缺省 shared。
        """
        QWidget.__init__(self, parent)
        #: Y 轴口径（见 AXIS_SHARED / AXIS_NORMALIZED 常量注释）。
        self.axis_mode = axis_mode or self.AXIS_SHARED
        self.setMouseTracking(True)      # 不按键也收 move（悬停读数）
        self.setMinimumHeight(160)       # 对齐 C 端 VFD_TREND_H
        self.setSizePolicy(QSizePolicy.Expanding, QSizePolicy.Expanding)
        colors = LineChartDialog.SERIES_COLORS
        #: [(key, 显示名, 颜色)]；配色与历史折线图同一套。
        self._series = [(key, name, colors[i % len(colors)])
                        for i, (key, name) in enumerate(series)]
        #: key -> 颜色（悬停标记取色用，免去每次重扫序列表）。
        self._color_of = {key: color for key, _name, color in self._series}
        #: 可见序列 key 集合（「图例」多选）。**只影响绘制/图例/Y 轴**：
        #: 隐藏的序列照常收点（append 不看这里），勾回来历史点仍在。
        self._visible_keys = set(self._color_of)
        #: key -> deque[(t_ms, value)]；maxlen 即滚动窗（超窗自动丢最旧）。
        self._data = {key: deque(maxlen=self.WINDOW_POINTS)
                      for key, _name in series}
        #: 时间轴 0 点（第一个点的时刻；其后窗口左缘钳到这里不空滚）。
        self._origin_ms = None
        #: 视口时间窗宽（毫秒）；用户缩放改写它，跟随/恢复时生效。
        self._win_w = float(self.WIN_DEF_MS)
        #: 当前 X 视口 [lo, hi]（毫秒）；None = 还没有数据、还没写过窗。
        self._win_lo = None
        self._win_hi = None
        #: 视口归属：False=页面跟随最新数据（每拍自动右移）；True=用户接管。
        self._user_view = False
        #: 交互中的临时状态。
        self._drag_origin = None         # (x, win_lo, win_hi)
        self._hover_pos = None           # QPoint 或 None
        #: 采样间隔（毫秒；见 SAMPLE_CHOICES）。0=不节流。
        self.sample_ms = self.SAMPLE_CHOICES[0]
        #: 上一次真正收点的时刻（节拍闸用；**按数据流分开记**，见 accept_sample）。
        self._last_fed_ms = {}

    # ==================================================================
    #                        数据（追点 / 滚动窗）
    # ==================================================================

    def set_sample_ms(self, ms):
        """设采样间隔（「刷新」下拉）：只改**记录密度**，不动视口窗宽。

        [为什么不动窗宽] 第一版让窗宽 = 60×间隔（拉长采样时"窗内始终满屏
        点"），实测副作用更糟：从 200ms 切到 1s 的瞬间，窗宽从 12s 跳到
        60s，已有的点全挤在左边一小块、右边大片空白，看着像"图坏了"。
        C 端趋势窗宽是固定值（30s）、与采样无关；这里同口径——点变稀就是
        "采集慢了"的直观表现，窗宽由用户自己拖/缩决定。
        """
        try:
            ms = int(ms)
        except (TypeError, ValueError):
            return
        if ms <= 0:
            ms = self.SAMPLE_CHOICES[0]
        if ms != self.sample_ms:
            self.sample_ms = ms
            self.update()

    def set_range_ms(self, ms):
        """设 X 轴时间范围（「范围」下拉）：窗宽 + 立即回到跟随态。

        [为什么选范围就恢复跟随] 用户选时间范围是"我要看最近 N 分钟"，
        默认应贴着最新数据；若之前拖动/缩放过，旧视口可能停在历史位置，
        选完范围还看不到最新点会像"没生效"。
        """
        try:
            ms = int(ms)
        except (TypeError, ValueError):
            return
        ms = max(int(self.WIN_MIN_MS), min(int(self.WIN_MAX_MS), ms))
        self._win_w = float(ms)
        self._user_view = False
        self._follow_window(self._newest_ms())
        self.update()

    def accept_sample(self, t_ms, stream=""):
        """节拍闸：距上次收点不足 `sample_ms` 就丢弃（返回 False）。

        [为什么闸在页面这一层而不是 append 里] 一拍会往多条序列各追一个点
        （变频器页一次 3 条、水质页一次 2~3 条），闸放在 append 里会把同一
        拍的第 2、3 条序列一起丢掉（时间戳相同）。页面每拍先问一次，
        整拍一起收或一起丢。

        :param stream: 数据流标识（""=变频器页；水质页用 "flow"/"turb"）。
            不同流有**各自的时钟**（流量计与浊度仪独立推送），共用一个
            "上次收点时刻"会互相把对方压掉（实测：浊度每拍被流量刚收过
            的那一拍挡掉，浊度曲线几乎不长）。
        """
        if self.sample_ms <= 0:
            return True
        try:
            t = int(t_ms)
        except (TypeError, ValueError):
            return False
        last = self._last_fed_ms.get(stream, 0)
        if last and t - last < self.sample_ms:
            return False
        self._last_fed_ms[stream] = t
        return True

    def append(self, key, t_ms, value):
        """追一个遥测点；跟随态顺手把窗口右缘贴上去。

        :return: 是否真的收了点（序列不存在 / 值不可解析返回 False）。
        deque(maxlen) 负责滚动窗：超出 WINDOW_POINTS 的最旧点自动出窗。
        """
        buf = self._data.get(key)
        if buf is None or t_ms is None or value is None:
            return False
        try:
            t_ms = int(t_ms)
            value = float(value)
        except (TypeError, ValueError):
            return False
        buf.append((t_ms, value))
        if self._origin_ms is None:
            self._origin_ms = t_ms
        newest = self._newest_ms()
        if self._user_view:
            # 视口在用户手里：窗口不动（停写）；右缘本来就贴着实时点
            # （接管没带走多少）→ 交还跟随（C 端 CATCHUP 口径）。
            self._maybe_resume_follow(newest)
        if not self._user_view:
            self._follow_window(newest)
        self.update()                    # 只重绘本控件，不动布局
        return True

    def points(self, key):
        """某序列当前窗内全部点（tuple[(t_ms, value)]；测试与调试用）。"""
        buf = self._data.get(key)
        return tuple(buf) if buf is not None else ()

    # ---- 图例可见性（「图例」多选） ----------------------------------
    #
    # [语义] 与历史/日志/报警页的「列」多选同一套交互：勾中的曲线才画、
    # 才进图例；**隐藏不等于停采**——append() 照常入 deque，勾回来历史点
    # 还在（用户口径）。隐藏序列仍参与"最新时刻/窗口右移"的计算（窗口是
    # 时间轴，不该因为某条线被隐藏就停），只过滤绘制/图例/Y 轴。

    def visible_keys(self):
        """当前可见序列 key（按 TREND_SERIES 声明顺序）。"""
        return tuple(key for key, _name, _color in self._visible_series())

    def is_visible(self, key):
        """某序列当前是否可见（未知 key 恒 False）。"""
        return key in self._visible_keys

    def set_series_name(self, key, name):
        """改一条序列的显示名（图例/悬停/轴标题用），key 不存在返回 False。

        [2026-11-24 用户「水质界面的折线图图例名字没跟着改」] 浊度仪名字
        是服务端下发的（进水浊度仪/出水浊度仪），首帧到达才知道；原来
        TREND_SERIES 里写死「浊度1/浊度2」⇒ 图例永远不跟。
        """
        name = str(name or "")
        if not name:
            return False
        for i, (k, old, color) in enumerate(self._series):
            if k == key:
                if old == name:
                    return True
                self._series[i] = (k, name, color)
                combo = getattr(self, "_legend_combo", None)
                if combo is not None:
                    try:
                        combo.set_labels([n for _k, n, _c in self._series])
                    except RuntimeError:               # 控件已析构
                        pass
                self.update()
                return True
        return False

    def set_visible_keys(self, keys):
        """设置可见序列集合（「图例」多选回调）。

        - 未知 key **忽略**（页面传的是 TREND_SERIES 的 key）；
        - **空集按"不隐藏任何"**（与本控件其它筛选口径一致：空 = 不筛选）。
          调用方（图例下拉 min_checked=1）保证至少留一条。
        - 只改绘制/图例/Y 轴，**不动数据缓冲**（见本节头注释）。
        """
        if keys is None:
            want = set(self._color_of)
        else:
            want = set(k for k in keys if k in self._color_of)
            if not want:
                want = set(self._color_of)
        if want != self._visible_keys:
            self._visible_keys = want
            self.update()

    def _visible_series(self):
        """可见的 (key, 名, 色) 列表（保持声明顺序，Y 轴取其中第一条）。"""
        return [item for item in self._series if item[0] in self._visible_keys]

    def _newest_ms(self):
        """所有序列中最新的点时刻（空图返回 None）。"""
        newest = None
        for buf in self._data.values():
            if buf:
                t = buf[-1][0]
                newest = t if newest is None else max(newest, t)
        return newest

    def _follow_window(self, x_now):
        """跟随写窗：右缘贴最新追点，左缘＝右缘−窗宽（钳到 0 点不空滚）。

        对齐 C 端 vfdTrendFollowWindow：数据起点之前不出现空白滚动，
        钳位时保窗宽（hi = lo + win_w 可能领先 x_now）。
        """
        if x_now is None:
            return
        lo = float(x_now) - self._win_w
        if self._origin_ms is not None and lo < self._origin_ms:
            lo = float(self._origin_ms)
        self._win_lo, self._win_hi = lo, max(lo + self._win_w, float(x_now))

    # ==================================================================
    #                     视口归属（跟随 / 接管 / 恢复）
    # ==================================================================

    def is_following(self):
        """True = 跟随态（窗口随每拍右移）；False = 视口在用户手里。"""
        return not self._user_view

    def window_ms(self):
        """当前 X 视口 (lo, hi)（毫秒）；还没有数据时返回 None。"""
        if self._win_lo is None or self._win_hi is None:
            return None
        return (self._win_lo, self._win_hi)

    def follow(self):
        """「跟随」/双击：视口交还页面——**保持用户选的窗宽**、右缘贴最新点。

        [为什么不再把窗宽打回默认] 2026-11-24 加了「范围」下拉后，窗宽是
        用户显式选的（1 分钟~1 小时）；原来照 C 端 Reset 口径打回 12s/30s
        默认值 ⇒ 选完 1 小时、拖一下再点「跟随」，时间范围被悄悄改回默认，
        看着像"范围下拉没生效"。范围只由下拉（或滚轮缩放）改，跟随只管
        右缘跟不跟。
        """
        self._user_view = False
        self._follow_window(self._newest_ms())
        self.update()

    def zoom_at(self, fraction, factor):
        """以时间轴 `fraction`(0..1) 为锚点缩放 `factor` 倍（滚轮/捏合共用）。

        :param factor: <1 放大（窗变窄），>1 缩小。窗宽钳在
        [WIN_MIN_MS, WIN_MAX_MS]；缩放即接管视口（停写，见类 docstring d）。
        :return: 视口是否真的变了（已到缩放极限时不动 = False）。
        """
        if self._win_lo is None or self._win_hi is None:
            return False
        if not (0.0 <= fraction <= 1.0) or factor <= 0:
            return False
        span = self._win_hi - self._win_lo
        new_span = min(float(self.WIN_MAX_MS),
                       max(float(self.WIN_MIN_MS), span * factor))
        if abs(new_span - span) < 1e-6:
            return False
        anchor = self._win_lo + span * fraction
        lo = anchor - new_span * fraction
        hi = lo + new_span
        if self._origin_ms is not None and lo < self._origin_ms:
            # 左缘不越出时间轴 0 点（同跟随态的钳位口径）
            lo, hi = float(self._origin_ms), self._origin_ms + new_span
        self._win_lo, self._win_hi = lo, hi
        self._win_w = new_span     # 窗宽＝用户选的时间分辨率（C Zoom 口径）
        self._user_view = True     # 接管：追点继续、窗口暂停右移
        self.update()
        return True

    def pan_pixels(self, dx_pixels, plot_width):
        """按像素平移视口并接管（正值 = 内容右移 = 看更早的数据）。

        :return: 视口是否真的变了。右缘被推回实时点（容差内）时自动
        恢复跟随——这是"拖回最右 = 回到实时"的直接路径（C 端 CATCHUP）。
        """
        if plot_width <= 0 or self._win_lo is None or self._win_hi is None:
            return False
        return self._pan_from(self._win_lo, self._win_hi, dx_pixels,
                              plot_width)

    def _pan_from(self, origin_lo, origin_hi, dx_pixels, plot_width):
        """从拖动起点重算窗口（不逐帧累加：夹取丢的距离才对得上）。"""
        span = origin_hi - origin_lo
        delta = float(dx_pixels) / float(plot_width) * span
        lo = origin_lo - delta
        hi = lo + span
        if self._origin_ms is not None and lo < self._origin_ms:
            lo, hi = float(self._origin_ms), self._origin_ms + span
        newest = self._newest_ms()
        if newest is not None and hi > newest:
            # 右缘不越过最新点（更右边没有数据，留着就是假空白）
            hi, lo = float(newest), newest - span
            if lo < (self._origin_ms or 0):
                lo = float(self._origin_ms)
        changed = (lo, hi) != (self._win_lo, self._win_hi)
        self._win_lo, self._win_hi = lo, hi
        if changed:
            self._user_view = True            # 拖动即接管（停写）
            self._maybe_resume_follow(newest)  # 拖回实时点 → 自动交还
            self.update()
        return changed

    def _maybe_resume_follow(self, newest):
        """视口右缘已追到实时点（容差内）→ 交还页面自动跟随。"""
        if (self._user_view and newest is not None
                and self._win_hi is not None
                and self._win_hi >= newest - self.CATCHUP_MS):
            self._user_view = False

    # ==================================================================
    #                        几何 / 悬停
    # ==================================================================

    def plot_rect(self):
        """绘图区 (l, t, r, b)。

        [边距随全局缩放走] 图内字号放大后，Y 轴标签/图例行也要更多留白，
        否则会压到绘图区或被裁掉 ⇒ 边距按同一比例换算（不是写死像素）。
        """
        ml = int(round(self.MARGIN_L * theme.ui_scale()))
        mt = int(round(self.MARGIN_T * theme.ui_scale()))
        mr = int(round(self.MARGIN_R * theme.ui_scale()))
        mb = int(round(self.MARGIN_B * theme.ui_scale()))
        return (ml, mt, self.width() - mr, self.height() - mb)

    def _x_at(self, t_ms):
        """时刻 → 屏幕 x（按当前视口线性映射）。"""
        l, _t, r, _b = self.plot_rect()
        window = self.window_ms()
        if window is None or window[1] <= window[0]:
            return (l + r) / 2.0
        lo, hi = window
        return l + (r - l) * (t_ms - lo) / float(hi - lo)

    def _visible_scale(self, points):
        """该序列在当前视口内的 (base, vmax)——单序列自身量程。

        [2026-11-24 用户口径「y 轴间隔太小了，选从 0 到最大值等分」]
        慢变量（浊度 0.045~0.05）按 min~max+8% 的刻度几乎不可分辨 ⇒
        固定 0 基线 + 5 档等分。
        · 视口内没有点 ⇒ None（这条线这一段本来就没有数据）；
        · 全零/负值兜底：上限至少比基线大 1（不产生 0 高度）；
        · 真有负值时下限跟着放到最小值（不把负值切掉）。
        [2026-11-25] 本方法只描述**单序列自身**量程；多序列怎么共用绘图区
        由 `axis_scale()` / `axis_mode` 决定（见下）。
        """
        window = self.window_ms()
        if window is None:
            return None
        lo, hi = window
        vals = [v for t, v in points if lo <= t <= hi]
        if not vals:
            return None
        vmin, vmax = min(vals), max(vals)
        base = min(0.0, vmin)
        if vmax <= base:
            vmax = base + 1.0
        return base, vmax

    def axis_scale(self):
        """整张图的 Y 轴量程 ``(base, vmax)``——按 `axis_mode` 取。

        · "shared"（缺省）：**所有可见序列的真实值**合并取范围，从 0（或
          负值最小值）到全局最大值 ⇒ Y 刻度是真值、每条线按真值画。
          用户 2026-11-25「Y 轴数值要对得上」：正累积 115 时轴就是 0~115。
        · "normalized"：公共 0~1 轴，每条线按自身视口 max 归一化满幅；
          Y 刻度标 0/0.25/…/1（相对刻度），真实量程见图例。流量页四序列
          115 m³ vs 0.00 m³/h 差量级，共用真轴会把三条 0 值线压在底边。
        全部可见序列都无点返回 None（画「等待数据…」由 paintEvent 处理）。
        """
        scales = [self._visible_scale(self._data[key])
                  for key, _name, _color in self._visible_series()]
        scales = [s for s in scales if s is not None]
        if not scales:
            return None
        if self.axis_mode == self.AXIS_NORMALIZED:
            return 0.0, 1.0
        base = min(s[0] for s in scales)
        vmax = max(s[1] for s in scales)
        return base, vmax

    def _y_axis_series(self):
        """Y 轴取**第一条可见**且视口内有数据的序列（隐藏序列不占轴）。

        [为什么逐条试而不是硬取 visible[0]] 第一条可见序列可能恰好没有点
        （例如水质页「水温」在无温度机型上恒无点）；此时跳过它找下一条，
        否则有数据的曲线反而没有 Y 轴刻度。全部可见序列都无点返回 None。
        """
        for key, name, _color in self._visible_series():
            scale = self._visible_scale(self._data[key])
            if scale is not None:
                return key, name, scale
        return None

    def _series_y(self, key, value):
        """一条序列的值 → 绘图区 y（按 axis_mode 取共享轴或自身量程）。"""
        l, t, _r, b = self.plot_rect()
        scale = (self.axis_scale() if self.axis_mode == self.AXIS_SHARED
                 else self._visible_scale(self._data[key]))
        if scale is None:
            return None
        vmin, vmax = scale
        return b - (b - t) * (value - vmin) / ((vmax - vmin) or 1.0)

    def hover_at(self, pos):
        """屏幕坐标 → 最近的数据点 ``(key, 显示名, t_ms, value)`` 或 None。

        只在视口内、横向距离 `PICK_TOLERANCE` 内的点里挑最近（纵向不设限，
        触摸屏上不用瞄得准；纵向距离只作同距时的次序）。返回的是**吸附点**
        （气泡用它的 t_ms 取该时刻全部序列值，见 `hover_values`）。
        """
        l, t, r, b = self.plot_rect()
        if not (l - self.PICK_TOLERANCE <= pos.x() <= r + self.PICK_TOLERANCE
                and t - 16 <= pos.y() <= b + 16):
            return None
        window = self.window_ms()
        if window is None:
            return None
        lo, hi = window
        best = None
        for key, name, _color in self._visible_series():
            scale = (self.axis_scale() if self.axis_mode == self.AXIS_SHARED
                     else self._visible_scale(self._data[key]))
            if scale is None:
                continue
            vmin, vmax = scale
            for t_ms, value in self._data[key]:
                if not (lo <= t_ms <= hi):
                    continue
                px = self._x_at(t_ms)
                dist = abs(px - pos.x())
                if dist > self.PICK_TOLERANCE:
                    continue
                py = b - (b - t) * (value - vmin) / ((vmax - vmin) or 1.0)
                score = (dist, abs(py - pos.y()))
                if best is None or score < best[0]:
                    best = (score, key, name, t_ms, value)
        return None if best is None else (best[1], best[2], best[3], best[4])

    def hover_values(self, t_ms):
        """该时刻**全部可见序列**的 ``[(名, 值), ...]``（无数据不出现）。

        [2026-11-25 用户「悬浮窗显示这个时间上的全部图例数据」] 原气泡只显示
        吸附点那一条序列；页面同一拍把各序列同刻追点（见各页 _feed_trend），
        这里按**精确时刻**逐条取（编造/近似都不要），没有该时刻数据的序列
        不出现。口径同历史折线图 `LineChartDialog.tooltip_lines()`。
        """
        out = []
        for key, name, _color in self._visible_series():
            for t, value in self._data[key]:
                if t == t_ms:
                    out.append((name, value))
                    break
        return out

    def hover_text(self, pos):
        """悬停气泡文本：首行「时刻」，其后每序列一行「名 值」（便于断言）。

        [为什么给文本方法] 离屏平台不绘制文字（画了也是全白），悬停内容
        对不对只能靠这个纯函数断言（同 LineChartDialog.tooltip_lines）。
        """
        hit = self.hover_at(pos)
        if hit is None:
            return ""
        _key, _name, t_ms, _value = hit
        # [单调钟→墙钟 2026-11-16 审计] 点时刻是单调钟（updated_ms），
        # 直接 localtime 是 "1970+开机时长" 的假时刻。
        stamp = "@ %s" % time.strftime(
            "%H:%M:%S", time.localtime(mono_to_epoch_ms(t_ms) / 1000.0))
        lines = [stamp]
        for name, value in self.hover_values(t_ms):
            lines.append("%s %.2f" % (name, value))
        return "\n".join(lines)

    # ==================================================================
    #                            绘制
    # ==================================================================

    def paintEvent(self, _event):
        painter = QPainter(self)
        painter.setRenderHint(QPainter.Antialiasing, True)
        l, t, r, b = self.plot_rect()
        plot_w, plot_h = r - l, b - t
        if plot_w <= 40 or plot_h <= 40:
            return
        window = self.window_ms()

        # ---- 横向网格（4 分）----
        painter.setPen(QPen(QColor(self.GRID_COLOR), 1))
        for i in range(1, 4):
            y = t + plot_h * i / 4.0
            painter.drawLine(_px(l), _px(y), _px(r), _px(y))

        if window is None:
            painter.setPen(QColor(self.TEXT_COLOR))
            painter.drawText(self.rect(), Qt.AlignCenter, "等待数据…")
            return
        lo, hi = window
        span = (hi - lo) or 1.0

        # ---- X 刻度：6 格，标签 = **本地时钟时间**（对齐 C 端 2026-11-10
        # 口径 vfdTrendXLabelText / fmTrendXLabelText：轴值是相对建页时刻的
        # 毫秒，标签按本地时间渲染成 时:分:秒 —— 图上直接读得出几点几分，
        # 不再是 "6 s / 8 s"）。----
        font = painter.font()
        fs = theme.font_px(self.FONT_AXIS)
        font.setPixelSize(fs)
        painter.setFont(font)
        # [长范围省宽度 2026-11-24] 窗宽拉到 10 分钟以上时秒位恒为 00，
        # 6 个 "HH:MM:SS" 标签在窄窗里会互相压住；按跨度切到 "HH:MM"
        # （刻度间隔仍由跨度均分：1h ÷ 5 = 每 12 分钟一格，够读）。
        xfmt = "%H:%M" if span >= 600000 else "%H:%M:%S"
        for i in range(6):
            frac = i / 5.0
            x = l + plot_w * frac
            painter.setPen(QPen(QColor(self.GRID_COLOR), 1))
            painter.drawLine(_px(x), _px(t), _px(x), _px(b))
            painter.setPen(QColor(self.TEXT_COLOR))
            # [单调钟→墙钟 2026-11-16 审计] 轴值是单调毫秒（窗口/追点用
            # 它），渲染成时刻必须先换算回墙钟。
            label = time.strftime(
                xfmt,
                time.localtime(mono_to_epoch_ms(lo + span * frac) / 1000.0))
            painter.drawText(_px(x) - int(fs * 3.2), _px(b) + int(fs * 0.5),
                             int(fs * 6.4), fs + 4,
                             Qt.AlignCenter, label)

        # ---- Y 轴刻度：按 axis_mode 取量程（2026-11-25 用户定案）----
        # · shared（水质/变频器页）：全部可见序列真实值合并 → 0~全局最大，
        #   刻度是真值（正累积 115 ⇒ 轴就是 0~115），各线按真值画；
        # · normalized（流量页）：公共 0~1 相对刻度，各线按自身视口 max 满幅。
        # 隐藏的序列不占轴（否则勾掉主轴后刻度还是它，看着像没生效）。
        axis = self.axis_scale()
        if axis is not None:
            vmin, vmax = axis
            for i in range(5):
                frac = i / 4.0            # 0=底 1=顶
                y = b - plot_h * frac
                painter.setPen(QColor(self.TEXT_COLOR))
                painter.drawText(_px(l) - int(fs * 5.4),
                                 _px(y) - int(fs * 0.7),
                                 int(fs * 4.8), fs + 4,
                                 Qt.AlignRight | Qt.AlignVCenter,
                                 _trend_num(vmin + (vmax - vmin) * frac))
            # [不画 Y 轴标题] 图例行已经写着各序列名与量程
            # （normalized 模式写自身真值 min~max）；再画一次轴标题会重叠。

        # ---- 各序列折线（量程按 axis_mode；只画可见序列）----
        for key, _name, color in self._visible_series():
            self._paint_series(painter, key, color, l, t, r, b)

        # ---- 图例（名 + 视口内 min/max）与接管角标 ----
        fsl = theme.font_px(self.FONT_LEGEND)
        self._paint_legend(painter, l, t - int(fsl * 1.6))
        if not self.is_following():
            painter.setPen(QColor(self.TAKEOVER_COLOR))
            painter.drawText(_px(r) - int(fsl * 20), _px(t) - int(fsl * 1.4),
                             int(fsl * 20), fsl + 4,
                             Qt.AlignRight | Qt.AlignVCenter,
                             "已暂停跟随（双击或点「跟随」恢复）")

        # ---- 悬停气泡 ----
        if self._hover_pos is not None and self._drag_origin is None:
            hit = self.hover_at(self._hover_pos)
            if hit is not None:
                self._paint_hover(painter, hit)

    def _paint_series(self, painter, key, color, l, t, r, b):
        """画一条序列：视口裁剪（两侧各多取一点防断线）+ 只画折线。

        shared 模式按 `axis_scale()` 的全局真值轴画（各线高低可比、Y 刻度
        是真值）；normalized 模式按自身视口量程画满 0~1 绘图区。
        """
        pts = self._data[key]
        scale = (self.axis_scale() if self.axis_mode == self.AXIS_SHARED
                 else self._visible_scale(pts))
        if scale is None:
            return
        vmin, vmax = scale
        span_v = (vmax - vmin) or 1.0
        lo, hi = self.window_ms()
        plot_w, plot_h = r - l, b - t

        def px_of(t_ms):
            return l + plot_w * (t_ms - lo) / float(hi - lo)

        def py_of(value):
            return b - plot_h * (value - vmin) / span_v

        visible = []
        for i, (t_ms, value) in enumerate(pts):
            if lo <= t_ms <= hi:
                visible.append((t_ms, value))
            elif t_ms < lo:
                if i + 1 < len(pts) and pts[i + 1][0] >= lo:
                    visible.append((t_ms, value))
            else:
                if visible:
                    visible.append((t_ms, value))
                break

        # [抽稀 2026-11-24] 最长 1 小时窗 = 18000 点；按绘图区宽度抽到
        # 约 2×宽（保留每桶首/末/极值，尖峰不丢），绘制量不再随窗长膨胀。
        visible = _trend_thin(visible, max(64, int(plot_w) * 2))

        painter.setPen(QPen(QColor(color), 2))
        for i in range(len(visible) - 1):
            painter.drawLine(
                _px(px_of(visible[i][0])), _px(py_of(visible[i][1])),
                _px(px_of(visible[i + 1][0])), _px(py_of(visible[i + 1][1])))
        # [不画数据点圆点 2026-11-24 用户「点不要显示不好看」] 原来点少时
        # 在每点画 6px 圆点；实际曲线（尤其 2s 采样 + 缩放）看着像一串
        # 珠子，取掉只留折线。悬停时的单点标记仍保留（见 _paint_hover）。

    def legend_entries(self):
        """图例条目 ``[(key, 名, 色, 文本)]``（只含**可见**序列）。

        [为什么单独成方法] 离屏平台不绘制文字（画了也是全白），"图例里
        有没有被隐藏的序列"只能靠纯函数断言；绘制与断言同源，不会两套口径。
        视口内有点时文本附带该序列 min/max（量纲不同各标各的）。
        """
        window = self.window_ms()
        out = []
        for key, name, color in self._visible_series():
            label = name
            if window is not None:
                lo, hi = window
                vals = [v for t, v in self._data[key] if lo <= t <= hi]
                if vals:
                    label = "%s %.4g~%.4g" % (name, min(vals), max(vals))
            out.append((key, name, color, label))
        return out

    def legend_labels(self):
        """当前图例文本列表（测试/调试用；与 `_paint_legend` 同源）。"""
        return [entry[3] for entry in self.legend_entries()]

    def _paint_legend(self, painter, x, y):
        """图例：色块 + 名 + 视口内 min/max（量纲不同各标各的，防误读）。

        [字号跟全局缩放] 之前写死 11px ⇒ 界面缩放 150% 时图例仍是最小号的
        字（用户实报「图例文字太小」）⇒ 色块/偏移/行高一律按同一字号推。
        [图例隐藏 2026-11-22] 只画 `_visible_series()` 的条目——隐藏序列
        既不画线也不进图例。
        """
        font = painter.font()
        fs = theme.font_px(self.FONT_LEGEND)
        font.setPixelSize(fs)
        painter.setFont(font)
        _l, _t, r, _b = self.plot_rect()
        sw_w = max(8, int(fs * 1.1))       # 色块宽
        sw_h = max(3, int(fs * 0.36))      # 色块高
        gap = max(4, int(fs * 0.45))       # 色块→文字
        entries = self.legend_entries()
        # [6 序列时去掉 min~max 2026-12-01 用户「实时趋势图中也可以增加」
        # 产水量/清洗量] 加两条后「名 min~max」六段放不下，旧的"放不下就
        # break"会把后两条整段截掉（图例里根本看不到）。口径：先按完整
        # 文本量总宽，超了就退到**只显示序列名**（名短，六条必放得下；
        # 量程在悬停气泡/图例下拉里仍可看）。
        fm_m = painter.fontMetrics()
        avail = r - x
        total = sum(fm_m.width(e[3]) + sw_w + gap + 10 for e in entries)
        use_name_only = total > avail

        cursor = x
        for _key, name, color, label in entries:
            if use_name_only:
                label = name
            width = fm_m.width(label) + sw_w + gap + 10
            if cursor + width > r:
                break                    # 仍放不下（超长设备名）才截断
            painter.setBrush(QColor(color))
            painter.setPen(Qt.NoPen)
            painter.drawRect(_px(cursor), _px(y + fs * 0.35), sw_w, sw_h)
            painter.setPen(QColor(self.TEXT_COLOR))
            painter.drawText(_px(cursor + sw_w + gap), _px(y),
                             width - sw_w - gap, fs + 4,
                             Qt.AlignLeft | Qt.AlignVCenter, label)
            cursor += width
        painter.setBrush(Qt.NoBrush)

    def _paint_hover(self, painter, hit):
        """悬停点：竖虚线 + 吸附序列圆点 + 该时刻**全部可见序列**气泡。

        [2026-11-25 用户「悬浮窗显示这个时间上的全部图例数据」] 气泡首行
        是时刻，其后每条可见序列一行「名 值」（与历史折线图同口径）；
        圆点仍画在吸附点（鼠标最近的那条），竖虚线标时间。
        """
        key, _name, t_ms, value = hit
        l, t, r, b = self.plot_rect()
        x = self._x_at(t_ms)
        y = self._series_y(key, value)
        if y is None:
            return
        color = self._color_of[key]

        painter.setPen(QPen(QColor(color), 1, Qt.DashLine))
        painter.drawLine(_px(x), _px(t), _px(x), _px(b))
        painter.setBrush(QColor(color))
        painter.setPen(Qt.NoPen)
        painter.drawEllipse(_px(x) - 4, _px(y) - 4, 8, 8)

        # 气泡内容：时刻 + 该时刻全部可见序列的真实值（hover_values 同源）。
        lines = [time.strftime("%H:%M:%S",
                               time.localtime(mono_to_epoch_ms(t_ms)
                                              / 1000.0))]
        for name, v in self.hover_values(t_ms):
            lines.append("%s %.2f" % (name, v))
        font = painter.font()
        fs = theme.font_px(self.FONT_BUBBLE)
        font.setPixelSize(fs)
        painter.setFont(font)
        fm = painter.fontMetrics()
        w = max(fm.width(s) for s in lines) + 16
        h = fm.height() * len(lines) + 10
        # 气泡默认在点右上；右边/上边放不下翻另一侧（不出绘图区）
        bx = x + 12
        if bx + w > r:
            bx = x - 12 - w
        by = y - h - 10
        if by < t:
            by = y + 12
        bx = max(l, min(bx, r - w))
        by = max(t, min(by, b - h))
        painter.setBrush(QColor(255, 255, 255, 240))
        painter.setPen(QPen(QColor(self.TEXT_COLOR), 1))
        painter.drawRoundedRect(_px(bx), _px(by), _px(w), _px(h), 5, 5)
        painter.setPen(QColor(theme.text_color()))
        for i, line in enumerate(lines):
            painter.drawText(_px(bx + 8), _px(by + 4 + i * fm.height()),
                             _px(w - 16), fm.height(),
                             Qt.AlignLeft | Qt.AlignVCenter, line)

    # ==================================================================
    #                          鼠标 / 滚轮
    # ==================================================================

    def mousePressEvent(self, event):
        if event.button() == Qt.LeftButton:
            self._drag_origin = (event.pos().x(), self._win_lo, self._win_hi)
            event.accept()
            return
        QWidget.mousePressEvent(self, event)

    def mouseMoveEvent(self, event):
        # [拖动判据同 LineChartDialog] 用"按下时记的起点"而不是 buttons()：
        # QTest/合成事件常不带按键位，按 buttons() 判会让拖动整段失效。
        if self._drag_origin is not None:
            if self._drag_origin[1] is not None:
                l, _t, r, _b = self.plot_rect()
                self._pan_from(self._drag_origin[1], self._drag_origin[2],
                               event.pos().x() - self._drag_origin[0],
                               max(1, r - l))
            event.accept()
            return
        self._hover_pos = event.pos()   # 悬停：记位置，重绘本控件出气泡
        self.update()
        event.accept()

    def mouseReleaseEvent(self, event):
        if event.button() == Qt.LeftButton and self._drag_origin is not None:
            self._drag_origin = None
            event.accept()
            return
        QWidget.mouseReleaseEvent(self, event)

    def mouseDoubleClickEvent(self, event):
        """双击：视口交还页面（恢复跟随），触摸屏上"双击回实时"的手感。"""
        if event.button() == Qt.LeftButton:
            self.follow()
            event.accept()
            return
        QWidget.mouseDoubleClickEvent(self, event)

    def wheelEvent(self, event):
        """滚轮缩放 X 轴：以指针位置为锚点（上滚放大、下滚缩小）。

        1 格 = 1.25 倍（同 LineChartDialog）；纵轴是各序列自适应的，
        滚轮只动时间轴（对齐 C 端 XChartView_setWheelZoomXOnly）。
        """
        l, _t, r, _b = self.plot_rect()
        plot_w = max(1, r - l)
        frac = min(1.0, max(0.0, (event.pos().x() - l) / float(plot_w)))
        steps = event.angleDelta().y() / 120.0
        if abs(steps) < 0.01:
            event.ignore()
            return
        self.zoom_at(frac, 0.8 ** steps)   # 1 格 ≈ 1.25 倍（同 LineChartDialog）
        event.accept()

    def leaveEvent(self, _event):
        """鼠标移出：收气泡（悬停位置已无意义）。"""
        self._hover_pos = None
        self.update()


#: 趋势「刷新」间隔的本地设置键（统一走 settings 模块的 QSettings）。
TREND_SAMPLE_KEY = "trendSampleMs"


def trend_sample_ms_load(default=200):
    """读本机保存的趋势刷新间隔（毫秒）；**没有存档**/非法 ⇒ default。

    [为什么要区分"没存档"与"存了 200"] `settings.trend_ms()` 自己没有键时
    也回 200（历史缺省）⇒ 新页要求"无存档时默认 2s"时不能直接用它：那样
    永远拿到 200。这里先看 INI 里**有没有这个键**，没有才用调用方缺省；
    有存档（哪怕正好是 200）一律以用户保存的值为准。
    """
    from . import settings as _settings
    try:
        if not _settings._store().contains(_settings.K_TREND_MS):
            return default
        # [非法值回调用方缺省] 存档是 0/负数（手改 INI）⇒ 不拿它当档位，
        # 回调用方缺省（水质/流量新页 = 2000，VFD 缺省 = 200）。
        v = int(_settings.get_int(_settings.K_TREND_MS, 0))
    except Exception:                                   # noqa: BLE001
        return default
    return v if v > 0 else default


def trend_sample_ms_save(ms):
    """把趋势刷新间隔写进本机设置（失败静默）。"""
    from . import settings as _settings
    _settings.set_value(_settings.K_TREND_MS, int(ms))


def trend_range_ms_load(default=None):
    """读本机保存的趋势时间范围（毫秒）；**没有存档**/非法 ⇒ default。

    [2026-11-24 用户「图表时间范围太少了添加下拉框」] 与刷新间隔同策：
    所有趋势页共用一份存档（"我要看最近多久"是同一个使用偏好）。
    """
    from . import settings as _settings
    base = int(default or TrendChart.WIN_DEF_MS)
    try:
        if not _settings._store().contains(_settings.K_TREND_RANGE_MS):
            return base
        v = int(_settings.get_int(_settings.K_TREND_RANGE_MS, 0))
    except Exception:                                   # noqa: BLE001
        return base
    return v if v > 0 else base


def trend_range_ms_save(ms):
    """把趋势时间范围写进本机设置（失败静默）。"""
    from . import settings as _settings
    _settings.set_value(_settings.K_TREND_RANGE_MS, int(ms))


def _on_trend_range_changed(combo, chart):
    """「范围」下拉变更：应用窗宽 + 回到跟随 + 写本机设置。"""
    ms = combo.currentData() or TrendChart.WIN_DEF_MS
    chart.set_range_ms(ms)
    trend_range_ms_save(ms)


def _on_trend_sample_changed(combo, chart):
    """「刷新」下拉变更：应用节奏 + 写本机设置（所有趋势页共用一份存档）。

    [为什么各页共用] 变频器页/水质页/流量页各有 TrendChart 实例，但"我想看
    多密的曲线"是同一个使用偏好；共用一个键后，改一页其它页下次建页也跟上。
    """
    ms = combo.currentData() or TrendChart.SAMPLE_CHOICES[0]
    chart.set_sample_ms(ms)
    trend_sample_ms_save(ms)


def _trend_card(series, default_ms=None, axis_mode=None):
    """建「实时趋势」卡：接管提示 + 「图例」多选 + 「范围」/「刷新」下拉 +「跟随」。

    变频器 / 水质 / 流量三页共用同一版式（标题行右侧「图例」多选 +
    「范围」下拉 +「刷新」下拉 +「跟随」按钮）。各页的图实例独立，但下拉
    口径相同（TrendChart.SAMPLE_CHOICES / RANGE_CHOICES）。
    :param default_ms: **本机没有存档**时的缺省刷新间隔（毫秒）。变频器页
        沿用 200（每拍都记），水质/流量新页传 2000（用户 2026-11-22 口径）。
        **有存档时一律以存档为准**（`trend_sample_ms_load`）。
    :param axis_mode: Y 轴口径（TrendChart.AXIS_SHARED/AXIS_NORMALIZED）；
        缺省 shared。流量页四序列量程差 115 vs 0 ⇒ 传 normalized。
    :return: (card, chart, hint_label)
    """
    base = int(default_ms or TrendChart.SAMPLE_CHOICES[0])
    card = Card("实时趋势")
    row = QHBoxLayout()
    row.setSpacing(8)
    hint = QLabel("")
    hint.setStyleSheet(theme.caption_label_qss())
    row.addWidget(hint)
    row.addStretch(1)
    chart = TrendChart(series, axis_mode=axis_mode)
    # [图例多选 2026-11-22 用户口径] 与历史/日志/报警页的「列」多选同一交互：
    # 弹出勾选列表、可多选、点外面收起、至少留一条。勾中的曲线才画、才进
    # 图例，Y 轴让给第一条可见序列；取消勾选**只是隐藏**——数据缓冲照常
    # 累积（勾回来历史点还在）。序列只有一条时不给死控件。
    legend = None
    if len(series) > 1:
        legend = MultiCheckCombo([name for _key, name in series],
                                 all_text="全部图例", initial="all",
                                 min_checked=1)
        # 序列名之后可能被服务端设备名改写（水质浊度仪）⇒ 让图例控件跟着改。
        chart._legend_combo = legend
        legend.setObjectName("comboTrendLegend")   # 测试按名定位
        legend.setToolTip("勾选的曲线才显示（默认全部勾选，至少保留一条）"
                          "\n取消勾选只是隐藏：数据继续累积，勾回来历史点还在")
        legend.selectionChanged.connect(
            lambda: chart.set_visible_keys(
                [series[i][0] for i in legend.checked_indexes()]))
        row.addWidget(QLabel("图例"))
        row.addWidget(legend)
    # [时间范围可调 2026-11-24 用户「图表时间范围太少了添加下拉框可以选择
    #  时间范围」] 原窗宽不可选（建页 60 点 ≈ 12s，水质/流量 2s 采样更短），
    # 现场想回看最近 10 分钟/半小时没有任何入口。这里给 1/5/10/30/60 分钟
    # 五档（TrendChart.RANGE_CHOICES），与滚动窗 18000 点（1h @200ms）联动；
    # 选范围即回到跟随（"我要看最近 N 分钟"应贴着最新数据）。
    rng = QComboBox()
    rng.setObjectName("comboTrendRange")   # 测试按名定位
    for ms, label in TrendChart.RANGE_CHOICES:
        rng.addItem(label, ms)
    saved_rng = trend_range_ms_load()
    ridx = rng.findData(saved_rng)
    if ridx < 0:
        # 存档不在档位里（老版本/手改 INI）⇒ 落到最接近的一档，不留空档。
        ridx = min(range(rng.count()),
                   key=lambda i: abs((rng.itemData(i) or 0) - saved_rng))
    rng.setCurrentIndex(ridx)
    chart.set_range_ms(rng.itemData(ridx) or TrendChart.WIN_DEF_MS)
    rng.setToolTip("X 轴显示的时间范围（选完自动回到跟随最新数据）"
                   "\n设置会保存到本机，重启后沿用")
    rng.currentIndexChanged.connect(
        lambda _i: _on_trend_range_changed(rng, chart))
    row.addWidget(QLabel("范围"))
    row.addWidget(rng)
    # [采样间隔可调 2026-11-10 用户口径] 「采集速度好快，有可以设置的地方吗」：
    # 曲线点密度由**服务端采集周期 × 推送节拍**决定，界面上原来没有任何旋钮。
    # 这里给一个纯客户端的节流（只影响本图记录密度，不改服务端采集/推送）：
    # 历史缺省 200ms（= 每拍都记），可放宽到 2s 把窗口拉长看更长的趋势。
    # [2026-11-22] 水质/流量页缺省改成 2s（这两页看的是慢变量趋势）。
    sample = QComboBox()
    sample.setObjectName("comboTrendSample")   # 测试按名定位
    for ms in TrendChart.SAMPLE_CHOICES:
        sample.addItem("%.1f s" % (ms / 1000.0), ms)
    # [读本地存档 2026-11-10 用户问「刷新时间设置持久化吗」] 原来每次启动都
    # 回 200ms。现在按本机保存的值找档；存的值不在档位里（老版本/手改配置）
    # 就落到最近的档，避免下拉显示空档。
    saved = trend_sample_ms_load(base)
    idx = sample.findData(saved)
    if idx < 0:
        idx = min(range(sample.count()),
                  key=lambda i: abs((sample.itemData(i) or 0) - saved))
    sample.setCurrentIndex(idx)
    chart.set_sample_ms(sample.itemData(idx) or base)
    sample.setToolTip("曲线记录间隔（只影响本图密度；服务端采集/推送不变）"
                      "\n设置会保存到本机，重启后沿用")
    sample.currentIndexChanged.connect(
        lambda _i: _on_trend_sample_changed(sample, chart))
    row.addWidget(QLabel("刷新"))
    row.addWidget(sample)
    btn = QPushButton("跟随")
    btn.setObjectName("btnTrendFollow")   # 测试按名定位（Qt 惯用法）
    btn.setToolTip("拖动/滚轮缩放会接管视口；点此恢复自动跟随最新数据")
    btn.clicked.connect(chart.follow)
    row.addWidget(btn)
    card.body.addLayout(row)
    card.add(chart)
    return card, chart, hint


class VfdPage(Page):
    """变频器监视 + 控制（启停 / 调速 / 点动）。

    [点动手持] 按住按钮期间每 200ms 重发一次点动帧；松手发 JogRelease。
    服务端 600ms 收不到就自动停机——这是安全设计，不是 bug。

    [转速是换算值，不是实测] 变频器本身没有转速寄存器，转速由**输出频率
    按铭牌额定点线性换算**（现场口径：50Hz ≈ 1440rpm）。滑差随负载变化，
    故界面标注"换算"。额定点由服务端配置下发，客户端不写死。

    [调速方式可切换] 频率调速 / 转速调速用下拉框切换：
      · 频率模式：输入 Hz，下发 OP_SET_FREQUENCY
      · 转速模式：输入 rpm，下发 OP_SET_SPEED（服务端按额定点反解成 Hz）
    两种模式的输入框共用一处布局，切换时只改量程/后缀/步进与提示文字。

    [正反转是下拉框，启动/停止是按钮] 现场操作习惯：先选方向再按启动。
    原来两个按钮（正转启动/反转启动）容易误点，且方向与启动两件事挤在
    一个动作里；拆开后"方向"是选择项、"启停"才是动作。
    """

    TOPICS = (proto.TOPIC_VFD_STATUS,)

    #: 点动重发间隔（与 C 端 HSF_JOG_REPEAT_MS 一致）。
    JOG_REPEAT_MS = 200

    #: 拖动调速的**下发去抖窗口**（毫秒）。
    #:
    #: [为什么用去抖而不是"松手才发"] 拖动过滑槽时 Qt 每格都发 valueChanged，
    #: 逐格下发会在总线上刷一串 FC06（泵/阀跟着抖）；所以必须等"手停下来"
    #: 再发。而"松手才发"依赖 sliderReleased —— 单点滑槽（不拖、只戳一下）
    #: 时 Qt **根本不发** released，那种操作就永远下发不出去，现场触摸屏上
    #: "戳一下"恰恰是最常见的手法。
    #:
    #: 去抖同时覆盖两种手法：每次 valueChanged 重置计时，静默 250ms 就发
    #: 一条。拖动中不停变化 ⇒ 一直不发；停手/松手/单点 ⇒ 250ms 后发一条。
    #: 不依赖 isSliderDown()（离屏/某些平台下它不反映真实按下态）。
    SLIDER_SEND_DELAY_MS = 250

    #: 数字框改值的**下发去抖窗口**（毫秒）。
    #:
    #: [为什么需要] 「下发」按钮已去掉（用户 2026-11-06：「去掉频率或转速
    #: 下发，改成在启动状态下实时显示」），改值即生效。但 QSpinBox 每敲一
    #: 个数字、每点一次箭头都发 valueChanged，逐次下发会在总线上刷一串
    #: FC06（泵会跟着抖）。与滑块同策：静默 400ms 才发一条。
    #: 取 400ms 而非 250ms：键盘逐位输入间隔比拖滑块长，窗口太短会在打字
    #: 中途就发出去（打 "1200" 会在 "12" 时就下发一次 12rpm）。
    SPIN_SEND_DELAY_MS = 400

    #: 调速方式缺省值：**转速**（用户 2026-11-06 口径「默认用速度调速」）。
    #:
    #: [为什么缺省是转速而不是频率] 操作员关心的是"泵转多快"，而不是
    #: "变频器输出多少 Hz"。频率只是实现手段，把它摆在前台会让人每次都要
    #: 心算换算。现场铭牌 50Hz≈1440rpm，转速才是可读的量。
    DEFAULT_SPEED_MODE = 1          # = SPEED_MODE_RPM（见下）
    SPEED_MODE_HZ = 0
    SPEED_MODE_RPM = 1

    #: [2026-11-24 渐变取代三档] 拖动调速条改为全长「蓝→绿→橙→红」渐变，
    #: 手柄/读数按当前转速取色（范围来自远端电机转速显示范围，缺省
    #: 0~铭牌额定）。原来的 440/1000 三档阈值已废弃。
    SPEED_GRADIENT_STEPS = 32

    #: 趋势序列（key → refresh() 取数）：输出频率/给定频率/输出电流。
    #: 对齐 C 端区 5 趋势图（HsfMonitorVfd.c m_trendSeries 输出频率；
    #: 这里按任务口径扩成三条数值序列，同一 60 点滚动窗）。
    TREND_SERIES = (
        ("out", "输出频率 Hz"),
        ("set", "给定频率 Hz"),
        ("cur", "输出电流 A"),
    )

    def __init__(self, ctx):
        Page.__init__(self, ctx)
        # [页名＝工艺用途] 设备是变频器，但它驱动的是搅拌泵。操作员找的是
        # "搅拌泵那一页"，所以标题按用途叫；副标题保留型号，维修时有用。
        self.add_header("搅拌泵", "M512/M513 变频器 · Modbus-RTU")
        self._jog_timer = QTimer(self)
        self._jog_timer.setInterval(self.JOG_REPEAT_MS)
        self._jog_timer.timeout.connect(self._jog_repeat)
        self._jog_active = False
        self._jog_reverse = False
        #: 点动按下那一刻的给定（每拍心跳原样捎带，不用每拍重读输入框）。
        self._jog_given = {}
        #: 额定点（服务端下发；未收到时用现场缺省 1440rpm/50Hz）。
        self._rated_rpm = 1440.0
        self._rated_hz = 50.0
        #: 搅拌最高转速限制（服务端下发；缺省=不额外限制）。输入框/滑块
        #: 上限取 min(额定, 限速)，服务端仍会钳位（双保险）。
        self._stir_max_rpm = 1440.0

        # ---- 核心读数 ----
        read_card = Card("运行状态")
        grid = QGridLayout()
        grid.setSpacing(12)
        self._stats = {}
        # [字号 2026-11-14 用户定案「这些数字有点小」] 主读数（频率/转速）
        # 22→28、次级量（设定/母线/电压/电流/功率/转矩）16→24、状态 18→22
        # ⇒ 单位与数值同字号同基线（StatBlock 里合成一段富文本）。
        specs = [
            ("run",     "运行状态", "",      22),
            ("out",     "输出频率", "Hz",    28),
            ("rpm",     "输出转速", "rpm",   28),
            ("set",     "设定频率", "Hz",    24),
            ("bus",     "母线电压", "V",     24),
            ("volt",    "输出电压", "V",     24),
            ("cur",     "输出电流", "A",     24),
            ("power",   "输出功率", "kW",    24),
            ("torque",  "输出转矩", "%",     24),
            ("fault",   "故障",     "",      20),
            # [电机温度 2026-11-24 用户「电机温度显示到红色框的位置上」]
            # 放在「故障」右侧的空位（grid 第 4 行第 2 列）。数值来自模拟量
            # 温度传感器（VFD 快照 motorTempC）；未配置/读不到 ⇒ "--"。
            ("motor_temp", "电机温度", "℃",  24),
        ]
        for i, (key, caption, unit, size) in enumerate(specs):
            from .widgets import StatBlock
            block = StatBlock(caption, unit, "--", value_size=size)
            grid.addWidget(block, i // 3, i % 3)
            self._stats[key] = block
        self._stats_grid = grid          # 诊断/回归锁：查块在几行几列
        read_card.body.addLayout(grid)
        self._rpm_hint = QLabel("输出转速为频率换算值（变频器无转速传感器）")
        self._rpm_hint.setStyleSheet(theme.caption_label_qss())
        read_card.body.addWidget(self._rpm_hint)
        self.root.addWidget(read_card)

        # ---- 控制区 ----
        ctrl_card = Card("控制")
        self._ctrl_hint = QLabel("")
        self._ctrl_hint.setStyleSheet(theme.caption_label_qss())
        ctrl_card.add(self._ctrl_hint)

        # ---- 方向 + 启停 ----
        row1 = QHBoxLayout()
        row1.setSpacing(8)
        row1.addWidget(QLabel("方向"))
        self.dir_combo = QComboBox()
        self.dir_combo.addItem("正转", False)      # userData = reverse?
        self.dir_combo.addItem("反转", True)
        self.dir_combo.setMinimumWidth(90)
        # [运行中换向 2026-11-06] 停机＝预选（随下次启动下发，原口径）；
        # 运行中改选＝立即换向（见 _on_dir_changed）。必须在 addItem 之后
        # 连接——建页的初始预选不发命令。
        self.dir_combo.currentIndexChanged.connect(self._on_dir_changed)
        row1.addWidget(self.dir_combo)
        row1.addSpacing(12)

        # ---- 启停：**一个按钮**，按运行状态切换"启动/停止" ----
        # [为什么合成一个] 现场是"开关"心智：机器在转就想按停、停着就想按起。
        # 两个按钮并排会让人看错位置而误操作。文字与动作由 refresh() 按
        # st.running 同步（见 _sync_run_button）。
        self.btn_run = QPushButton("启动")
        self.btn_run.setMinimumWidth(96)
        self.btn_run.clicked.connect(self._on_run_stop)
        row1.addWidget(self.btn_run)

        self.btn_free = QPushButton("自由停车")
        self.btn_free.clicked.connect(
            lambda: self._send_op(proto.OP_FREE_STOP))
        self.btn_reset = QPushButton("故障复位")
        self.btn_reset.clicked.connect(
            lambda: self._send_op(proto.OP_RESET_FAULT))
        row1.addWidget(self.btn_free)
        row1.addWidget(self.btn_reset)
        row1.addSpacing(20)

        # ---- 点动：**独立一个按钮**（方向跟随上面的下拉框） ----
        # 与启停分开：点动是"按住才动、松手即停"的安全动作，语义与启停
        # 完全不同，混在一个按钮里会让操作员按错。
        row1.addWidget(QLabel("点动"))
        self.btn_jog = QPushButton("按住点动")
        self.btn_jog.setMinimumWidth(110)
        self.btn_jog.pressed.connect(self._jog_start)
        self.btn_jog.released.connect(self._jog_stop)
        row1.addWidget(self.btn_jog)
        row1.addStretch(1)
        # [触屏目标 2026-11-19 用户「控制区的按钮和下拉大点，触摸不方便」]
        # 控制行的按钮/下拉统一抬到 **44px 高**（1.5x 缩放下 ≈ 7mm 手指
        # 目标；原来走 QSS 缺省 ~32px 偏小）。视觉仍走主题 QSS（胶囊/圆角
        # 不变），只改命中区与宽度。
        # [为什么用 setFixedHeight 不是 setMinimumHeight 2026-11-19 实测]
        # 主题 QSS 给 QPushButton/QComboBox 设了 min-height ⇒ QSS 盒子计算
        # 的 32px 会**盖掉**部件的 minimumHeight（实测 setMinimumHeight(44)
        # 后高度仍 32）⇒ 用 setFixedHeight 硬约束（布局必须服从）。
        for _w in (self.dir_combo, self.btn_run, self.btn_free,
                   self.btn_reset, self.btn_jog):
            _w.setFixedHeight(44)
        self.dir_combo.setMinimumWidth(130)
        self.btn_run.setMinimumWidth(130)
        self.btn_free.setMinimumWidth(120)
        self.btn_reset.setMinimumWidth(120)
        self.btn_jog.setMinimumWidth(140)
        ctrl_card.body.addLayout(row1)

        # ---- 给定：调速方式下拉 + 数值 + 下发 ----
        row2 = QHBoxLayout()
        row2.setSpacing(8)
        row2.addWidget(QLabel("调速方式"))
        self.speed_mode = QComboBox()
        self.speed_mode.addItem("频率调速", self.SPEED_MODE_HZ)
        self.speed_mode.addItem("转速调速", self.SPEED_MODE_RPM)
        self.speed_mode.setMinimumWidth(110)
        self.speed_mode.currentIndexChanged.connect(self._on_speed_mode)
        row2.addWidget(self.speed_mode)

        row2.addWidget(QLabel("给定值"))
        self.freq_spin = QSpinBox()
        self.freq_spin.setRange(0, 50)
        self.freq_spin.setSuffix(" Hz")
        # [缺省取中间值] 半速最能体现"转速↔频率"换算是否正确
        # （25Hz → 720rpm 一眼可验），也不会让人误以为满速或近零。
        self.freq_spin.setValue(25)
        self.freq_spin.setMinimumWidth(190)
        # [触屏目标 2026-11-19] 同口径：setFixedHeight 硬约束（见上）。
        self.speed_mode.setFixedHeight(44)
        self.freq_spin.setFixedHeight(44)
        self.speed_mode.setMinimumWidth(150)
        row2.addWidget(self.freq_spin)
        # [已去掉「下发」按钮 2026-11-06] 用户口径：「去掉频率或转速下发，
        # 改成在启动状态下实时显示」。改值即生效，交互更顺：
        #   · 键盘输入/箭头改数字 → 停手即下发（_SPIN_SEND_DELAY_MS 去抖）
        #   · 拖动滑块 → 停手 250ms 去抖下发（见 _on_slider_settled）
        # 停机时仍只预置（不发帧），启动时随命令带走。
        self._spin_send_timer = QTimer(self)
        self._spin_send_timer.setSingleShot(True)
        self._spin_send_timer.setInterval(self.SPIN_SEND_DELAY_MS)
        self._spin_send_timer.timeout.connect(self._on_spin_settled)
        self.freq_spin.valueChanged.connect(self._on_spin_value_changed)
        row2.addStretch(1)
        ctrl_card.body.addLayout(row2)

        # ---- 手动加速度（2026-11-26 用户「搅拌机界面 手动也支持下加速度」）
        # 启动/点动/调速时随命令捎带 accelRpmS：服务端先写满量程加速时间
        # （额定转速 ÷ 加速度）再发命令字，与自动模式同一条数学；
        # 0 = 跟随变频器当前加速时间（不发键，不碰参数）。
        row_acc = QHBoxLayout()
        row_acc.setSpacing(8)
        row_acc.addWidget(QLabel("加速度"))
        self.accel_spin = QSpinBox()
        self.accel_spin.setRange(proto.AUTO_STIR_ACCEL_RPM_S_MIN,
                                 proto.AUTO_STIR_ACCEL_RPM_S_MAX)
        self.accel_spin.setSingleStep(10)
        self.accel_spin.setSuffix(" rpm/s")
        self.accel_spin.setSpecialValueText("跟随变频器")
        self.accel_spin.setValue(proto.AUTO_STIR_ACCEL_RPM_S_DEF)
        self.accel_spin.setFixedHeight(44)
        self.accel_spin.setMinimumWidth(190)
        self.accel_spin.setToolTip(
            "手动加转速速率（rpm/s）：从 0 加到给定转速的时间＝转速÷该值。\n"
            "0 = 跟随变频器当前加速时间（不写参数）。启动/点动/调速时生效。")
        row_acc.addWidget(self.accel_spin)
        self._accel_hint = QLabel("")
        self._accel_hint.setStyleSheet(theme.caption_label_qss())
        row_acc.addWidget(self._accel_hint)

        def _sync_accel_hint(val):
            rated = float(getattr(self, "_rated_rpm", 1440.0) or 1440.0)
            self._accel_hint.setText(
                "满量程 ≈ %.1f s（额定 %.0f rpm）" % (rated / val, rated)
                if val > 0 else "0 = 跟随变频器（不改参数）")
        self.accel_spin.valueChanged.connect(_sync_accel_hint)
        _sync_accel_hint(self.accel_spin.value())
        row_acc.addStretch(1)
        ctrl_card.body.addLayout(row_acc)

        # ---- 拖动调速条（触摸屏主用；无键盘也能调速）----
        # [为什么还要滑块] 现场是触摸屏，没有外接键盘。点 HSpinBox 的小箭头
        # 一下一下点太慢，点数字区又会弹软键盘占掉半屏 —— 用户 2026-11-06
        # 明确要求"一个按住滑动调速"。
        #
        # [拖动期不下发，松手才发] 滑块的 valueChanged 在拖动过程中每格都
        # 触发；逐格下发会在总线上打出一串 FC06（现场阀/泵都会跟着抖）。
        # 故：拖动/点击过程中只同步数字框显示，`sliderReleased` 时才下发
        # 一条。键盘/箭头改数字框仍然走「下发」按钮，语义不变。
        row3 = QHBoxLayout()
        row3.setSpacing(8)
        row3.addWidget(QLabel("拖动调速"))
        self.freq_slider = _TouchSlider(Qt.Horizontal)
        # [触摸目标] 手指接触面约 8~10mm，1280x800 屏上约 30~40px。
        # 控件给到 56px 高：轨道 10px + 34px 圆形手柄（见 theme 的 QSlider
        # QSS）之后，上下仍有富余的**可点区域**，按偏一点也能拖动。
        self.freq_slider.setMinimumHeight(56)
        self.freq_slider.setTracking(True)
        self.freq_slider.setMinimumWidth(320)
        self.freq_slider.valueChanged.connect(self._on_slider_moved)
        self.freq_slider.sliderReleased.connect(self._on_slider_released)
        row3.addWidget(self.freq_slider, 1)
        #: 拖动中的实时读数（数字框在拖动时只有 0~50 的整数量级，
        #: 现场还需要看到"松手会下发多少"，故给一个醒目的大字标签）。
        self._slider_value = QLabel("--")
        self._slider_value.setMinimumWidth(96)
        self._slider_value.setAlignment(Qt.AlignRight | Qt.AlignVCenter)
        # [读数随档位变色 2026-11-18] 颜色由 `_sync_speed_band` 按档位下发；
        # 这里的初值＝蓝档（theme.CLR_INFO = #1A66D0，与原写死色同值）。
        self._slider_value.setStyleSheet(
            theme.value_label_qss(color=theme.CLR_INFO, size=30))
        row3.addWidget(self._slider_value)
        ctrl_card.body.addLayout(row3)
        self._slider_syncing = False        # 防止 数字框↔滑块 互踢
        #: 当前着色档位（None/"green"/"blue"/"red"）：**只在跨档时**才改样式
        #: （每移动一格就 setStyleSheet ⇒ Qt 反复 polish ⇒ 拖动卡顿）。
        self._speed_band_now = None
        #: 停机时拖动过滑块 ⇒ 给定是"预置"值，等启动时生效。
        #: [为什么需要这个标记] 停机时变频器回报的 setFreqHz 是**上次**的
        #: 旧值；refresh() 每 200ms 采纳一次，若不挡住，用户刚拖好的预置值
        #: 会被立刻改回去（看起来就是"拖不动/自己跳回来"）。
        self._preset_dirty = False
        #: 拖动去抖定时器：见 _on_slider_moved。
        self._slider_send_timer = QTimer(self)
        self._slider_send_timer.setSingleShot(True)
        self._slider_send_timer.setInterval(self.SLIDER_SEND_DELAY_MS)
        self._slider_send_timer.timeout.connect(self._on_slider_settled)

        self.root.addWidget(ctrl_card)

        # ---- 区 5：实时趋势（60 点滚动窗；对齐 C 端 HsfMonitorVfd.c）----
        # [竖向多余空间只给趋势图] 对齐 C 端 2026-11-08 口径：页面尾部不再
        # 放 addStretch，趋势卡吃 stretch=1（图表纵向 Expanding），多出来
        # 的高度全归图表，其余行按自身高度排布。
        trend_card, self._trend, self._trend_hint = \
            _trend_card(self.TREND_SERIES)
        # [趋势图高度加倍 2026-11-24 用户「搅拌泵的图高度增加一倍」]
        # TrendChart 缺省最小高 160（对齐 C 端 VFD_TREND_H），本页给两倍；
        # 页面本来就有滚动壳，放不下是滚动，不压其它行。
        self._trend.setMinimumHeight(320)
        self.root.addWidget(trend_card, 1)

        #: 上一拍遥测时刻（毫秒）：同一拍只追一次点（refresh() 200ms 一拍，
        #: 遥测可能慢于它——重复喂会把 60 点窗灌满同值重复点）。
        self._trend_last_ms = 0

        self._control_buttons = [self.btn_run, self.btn_free,
                                 self.btn_reset, self.btn_jog]
        #: 设备是否就绪（服务端回过 ok=true 的快照 / 收到过遥测）。
        self._device_ready = None      # None = 还没探测过
        self._not_ready_reason = ""
        # [缺省转速] 用户 2026-11-06 口径「默认用速度调速」。必须放在
        # freq_spin / freq_slider 都建好之后：`_on_speed_mode` 会改它们的
        # 量程/后缀/值（早设会 AttributeError，构造期实测踩过）。
        self.speed_mode.setCurrentIndex(self.DEFAULT_SPEED_MODE)
        # 初始化时把输入框/滑块调到当前调速方式的口径。
        self._on_speed_mode()

    # ---- 调速方式切换 ----
    def _speed_mode_now(self):
        return self.speed_mode.currentData()

    def _on_speed_mode(self, *_args):
        """切换频率/转速调速：改输入框量程、后缀、步进与初值。

        [为什么切换时要重置值] 15Hz 直接当成 15rpm 下发是荒谬的（几乎不转）。
        切换方式后按当前`设定频率`换算给初值（而非固定值），保证切过去
        显示的就是"当前给定"的等价量，不产生意外跳变。
        无数据时退回**中间值**（半速）。
        """
        st = self.ctx.model.vfd
        # 优先沿用当前给定（Hz），它能同时表达两个口径；无数据时取中值。
        if st.is_fresh() and st.has("setFreqHz"):
            base_hz = float(st.set_freq_hz)
        else:
            base_hz = self._rated_hz / 2.0
        if self._speed_mode_now() == self.SPEED_MODE_RPM:
            max_rpm = int(round(min(self._rated_rpm, self._stir_max_rpm)))
            self.freq_spin.setRange(0, max_rpm)
            self.freq_spin.setSuffix(" rpm")
            self.freq_spin.setSingleStep(10)
            self.freq_spin.setValue(int(round(base_hz / self._rated_hz
                                              * self._rated_rpm)))
        else:
            # [限速 2026-11-25] 频率模式的最大 Hz 也按最高转速折算，
            # 不能仍给满额定 50Hz（否则界面能填到被服务端钳位的值）。
            _max_hz = (min(self._rated_rpm, self._stir_max_rpm)
                       / self._rated_rpm * self._rated_hz
                       if self._rated_rpm > 0 else self._rated_hz)
            self.freq_spin.setRange(0, int(round(_max_hz)))
            self.freq_spin.setSuffix(" Hz")
            self.freq_spin.setSingleStep(1)
            self.freq_spin.setValue(int(round(base_hz)))
        # 滑块与数字框同量程（两种模式都跟：Hz 0~50 / rpm 0~1440）。
        self._sync_slider_range()

    # ---- 拖动调速 ----
    def _sync_slider_range(self):
        """滑块量程/取值跟随数字框（频率/转速两种模式通用）。

        [为什么不固定 0~50] 转速模式下给定是 rpm（0~1440），滑块若还停在
        50 会把"拖动"变成微调；反之频率模式下用 1440 档位则一格跨 1Hz，
        手指根本停不到想要的数。量程必须与当前口径一致。
        """
        lo, hi = self.freq_spin.minimum(), self.freq_spin.maximum()
        self._slider_syncing = True
        try:
            self.freq_slider.setRange(lo, hi)
            self.freq_slider.setValue(self.freq_spin.value())
        finally:
            self._slider_syncing = False
        # 量程/口径变了 ⇒ 档位要重算（Hz↔rpm 切换时同一个数值不同档）。
        self._sync_speed_band(self.freq_slider.value())

    # ---- 拖动调速：按转速分段着色（用户口径 2026-11-18）----

    def _speed_band_rpm(self, value):
        """把当前口径的滑块值换算成 rpm（分段阈值的唯一口径）。

        [为什么要换算] 分段阈值是**转速**口径，但频率模式下滑块是 Hz ⇒
        需按额定点比例换算（1440rpm @ 50Hz ⇒ 440rpm≈15.3Hz、
        1000rpm≈34.7Hz）。换算依据取服务端下发的额定参数（ratedRpm /
        ratedHz），**不在这里再写死一份 1440/50**。
        """
        if self._speed_mode_now() == self.SPEED_MODE_RPM:
            return float(value)
        if self._rated_hz <= 0 or self._rated_rpm <= 0:
            return None                 # 拿不到额定点 ⇒ 不判档
        return float(value) / self._rated_hz * self._rated_rpm

    def _speed_range_rpm(self):
        """转速着色范围 (lo, hi)：优先远端「显示渐变范围·电机转速」，
        缺键回落 0~铭牌额定（与 VfdState.speed_range 同口径）。"""
        try:
            rng = self.ctx.model.vfd.speed_range()
        except Exception:                              # noqa: BLE001
            rng = None
        if rng is not None and rng[1] > rng[0]:
            return rng
        hi = float(self._rated_rpm) if self._rated_rpm > 0 else 1440.0
        return 0.0, hi

    def _speed_color(self, rpm):
        """当前转速 → 渐变色（量化到 32 档，避免拖动时每格重下 QSS）。

        轨道本身是固定渐变；手柄/读数只按 32 个色阶切换 ⇒ 全程最多 ~33 次
        setStyleSheet（既有 3 档实现是 3 次；这里换来连续观感，仍远低于
        每格 145 次）。
        """
        if rpm is None:
            return theme.CLR_INFO
        try:
            if not bool(getattr(self.ctx.model.vfd, "speed_gradient", True)):
                return theme.CLR_INFO       # 该股项关了渐变 ⇒ 恢复固定蓝
        except Exception:                              # noqa: BLE001
            pass
        lo, hi = self._speed_range_rpm()
        if hi <= lo:
            return theme.CLR_INFO
        t = (float(rpm) - lo) / (hi - lo)
        t = 0.0 if t < 0.0 else (1.0 if t > 1.0 else t)
        t = round(t * self.SPEED_GRADIENT_STEPS) / self.SPEED_GRADIENT_STEPS
        return theme.gradient_color(lo + t * (hi - lo), lo, hi) \
            or theme.CLR_INFO

    def _speed_band_qss(self, color, tokens=None, hover_color=None):
        """滑条 own-QSS：**整条轨道 + 手柄同一个当前值色**（用户口径）。

        [2026-11-24 用户「我要的是整体一个颜色改变不是这种」] 先试过
        「轨道全长渐变」，用户明确否定：要的是**整条拖条一个颜色**，拖动
        时这个颜色按蓝→绿→红连续变化（原来三档是 3 个固定色，现在用
        theme.gradient_color 取连续色，仍只给整条一个色）。
        手柄与轨道同色 ⇒ 与 2026-11-18「中间蓝色条怎么没有只有文字变了」
        的口径一致：条本身必须有颜色，不能只染手柄。

        [几何照抄主题] 轨道 10px/圆角 5px、手柄 34px/圆角 17px；:disabled
        仍压成灰轨灰柄。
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

    def _sync_speed_band(self, value):
        """按当前转速取渐变色，**整条轨道 + 手柄 + 读数**一起换色。

        [2026-11-24 用户「整体一个颜色改变」] 轨道不是全长渐变，而是
        **整条同色**；颜色随当前值在蓝→绿→红里连续变化（32 档量化缓存，
        拖动全程最多 ~33 次 setStyleSheet，不逐格重刷）。
        """
        rpm = self._speed_band_rpm(value)
        color = self._speed_color(rpm)
        if color == self._speed_band_now:
            return
        self._speed_band_now = color
        tok = theme.theme_tokens()
        self.freq_slider.setStyleSheet(
            self._speed_band_qss(color, tok, color))
        self._slider_value.setStyleSheet(
            theme.value_label_qss(color=color, size=30))

    def _reapply_speed_band(self):
        """强制重下一遍档位配色（**只**在换主题后用）。

        [为什么需要] 蓝档的条色取**主题** accent_fill（随主题变）⇒ 换主题
        后滑条 own-QSS 里还是旧色；而「只在跨档才 setStyleSheet」的纪律
        又不会因为换主题而触发 ⇒ 这里把缓存档位清掉，逼着再刷一次。

        [为什么不动 _sync_speed_band 的签名] 回归用例会把
        `_sync_speed_band` 换成一个**单参**计数桩 ⇒ 保持单参调用。
        """
        self._speed_band_now = None
        self._sync_speed_band(self.freq_slider.value())

    def _on_slider_moved(self, value):
        """拖动/点按中：只同步显示，并重置下发去抖。

        [为什么不在拖动中直接下发] 见 SLIDER_SEND_DELAY_MS 的说明：逐格
        下发会在总线上刷一串 FC06。这里只更新界面 + 重置 250ms 计时器，
        真正下发在 `_on_slider_settled`。

        [必须同时停掉数字框的去抖]** 同一动作会途经两个控件：滑块改值 →
        我们调 `freq_spin.setValue()` → 触发 `_on_spin_value_changed` →
        它启动**数字框**的去抖计时器。两个计时器都到点就下发两条。
        `_slider_syncing` 只能挡住"值回写循环"，挡不住定时器 —— 实测
        「松手立即下发 1 条 + 数字框去抖补 1 条 = 2 条」（C2 失败）。
        故这里显式 stop。
        """
        if self._slider_syncing:
            return
        unit = "rpm" if self._speed_mode_now() == self.SPEED_MODE_RPM else "Hz"
        self._slider_value.setText("%d %s" % (value, unit))
        self._sync_speed_band(value)      # 分档着色（跨档才改样式）
        # 数字框跟着走：让操作员拖动时就看见"会下发多少"，
        # 也保证 _given_payload() 读到的是滑块位置（它只读数字框）。
        self._slider_syncing = True
        try:
            self.freq_spin.setValue(value)
        finally:
            self._slider_syncing = False
        self._spin_send_timer.stop()           # 见 docstring：防双发
        self._slider_send_timer.start()        # 重置：手不停就一直不发

    def _on_slider_released(self):
        """松手：不等去抖窗口，立即**提交**（手已经离开，意图明确）。

        [停机时只预置、不发帧 —— 2026-11-18 实锅] 原先这条路径**没判停机**
        ⇒ 停机时拖一下滑块就真发一条给定帧 ⇒ 服务端按「给定是运行参数」拒了
        ⇒ 状态栏弹一条吓人的「命令被拒：变频器处于停机状态，不能下发给定」，
        而页面提示又写着「停机只预置给定」⇒ 自相矛盾（用户原话：「这个提示
        应该改下，没启动不是可以预设速度」）。
        修法不是「给这条路径单独加个 if」，而是把判定收到**唯一收口**
        `_send_set_speed` 里（见其 docstring）⇒ 松手/去抖/数字框三条路径
        口径天然一致。
        """
        if self._slider_syncing:
            return
        self._slider_send_timer.stop()
        self._on_set_speed()

    def _on_slider_settled(self):
        """停手 250ms：提交一条给定（拖动彻底停下 / 单点滑槽走这里）。

        [停机时只预置，不发] 判定统一在 `_send_set_speed`（唯一收口）里做。
        预置时置 `_preset_dirty` 标记，让 `_on_run_stop` 启动时捎带；
        同时**挡住遥测对采纳**，否则用户刚预置的值会被变频器回报的旧值改回去。
        """
        if self._slider_syncing:
            return
        self._send_set_speed(silent=True)

    # ---- 数字框调速（无「下发」按钮，改值即生效）----
    def _on_spin_value_changed(self, value):
        """数字框改值：同步滑块 + 重置下发去抖。

        [为什么先同步滑块] 键盘输入 900 后滑块还停在原位，视觉上"没生效"。
        同步过去用户立刻看到手柄跟着走。（滑块自己改值时用 _slider_syncing
        防互踢，这里必须同样置位。）
        """
        if self._slider_syncing:
            return
        self._slider_syncing = True
        try:
            if self.freq_slider.value() != value:
                self.freq_slider.setValue(value)
            unit = ("rpm" if self._speed_mode_now() == self.SPEED_MODE_RPM
                    else "Hz")
            self._slider_value.setText("%d %s" % (value, unit))
            self._sync_speed_band(value)  # 分档着色（跨档才改样式）
        finally:
            self._slider_syncing = False
        # [停掉滑块去抖]** 与 _on_slider_moved 同理：改数字框会回写滑块，
        # 滑块 valueChanged 可能已启动它的去抖计时器。两个都到点就双发。
        self._slider_send_timer.stop()
        self._spin_send_timer.start()      # 静默 400ms 才下发

    def _on_spin_settled(self):
        """数字框停手 400ms：提交一条给定（停机时只预置）。

        [停机判定统一在 `_send_set_speed`] 与滑块两条路径同一收口 ⇒
        「拖动」与「敲数字」在停机时的表现完全一致（都只预置、不发帧）。
        """
        if self._slider_syncing:
            return
        self._send_set_speed(silent=True)

    # ---- 启停（同一按钮按状态切换） ----
    def _is_running(self):
        """当前是否判定为运行中。

        [判据] 只看遥测的 running 位；数据不新鲜时按"未运行"处理
        （界面上按钮显示"启动"是安全的默认——不会因为数据过期而让人以为
        还在转、去按一个"停止"）。
        """
        st = self.ctx.model.vfd
        return bool(st.is_fresh() and st.running)

    def _on_run_stop(self):
        """一个按钮：运行中→停止；停止→按界面给定值 + 下拉框方向启动。

        [给定必须捎带在启动命令里，不能先单独发] 服务端为安全起见**拒绝
        停机状态下的独立给定**（`_VFD_SETPOINT_OPS`）——只发一条 SET 再发
        START，SET 会被拒，启动按变频器里残留的旧给定跑（现场实测：界面
        设 3Hz，实际跑 25Hz）。修法是把给定绑在 OP_START 上，服务端先写
        给定再发命令字。见 server_py/hsfsrv/devices.py::apply_control。
        """
        # 按"点击那一刻"的状态决定动作，而不是按按钮文字——
        # 文字可能因遥测间隔滞后一拍。
        if self._is_running():
            self._send_op(proto.OP_STOP)
            return
        reverse = bool(self.dir_combo.currentData())
        payload = self._given_payload()
        # [预置值在此刻兑现] 停机时拖动的给定通过启动命令捎带下去；发完就
        # 清标记，之后的遥测采纳恢复正常（变频器里已经是这个值了）。
        self._preset_dirty = False
        self._send_op(proto.OP_START, rev=reverse, **payload)

    def _on_dir_changed(self, _index):
        """方向下拉切换：停机＝仅预选；运行中＝立即换向。

        [2026-11-06 运行中换向] 服务端虚拟变频器已支持"运行中收到反向命令
        字＝先按减速时间降到 0、过零翻向、再按加速时间反向加速"（C/Python
        模型同口径），故运行中改选立即发 OP_START(新方向，捎带当前给定)，
        不再等下次启动；横幅随遥测显示"减速中 → 加速中 → 反转运行"。
        [同向且稳态才跳过] 快照方向在新方向过零前不变（状态字那时才翻），
        故换向途中翻回原方向（方向==快照但处于加/减速过渡态）也必须下发
        ——服务端按"同向命令"取消待决换向、拉回原方向。稳态同向才是真冗
        余，跳过（对齐 C 客户端 vfdDirChangeSlot 口径）。
        """
        if not self._is_running():
            return
        reverse = bool(self.dir_combo.currentData())
        st = self.ctx.model.vfd
        steady_same = (reverse == bool(st.reverse)) and st.run_state in (
            proto.RUN_RUNNING_FORWARD, proto.RUN_RUNNING_REVERSE)
        if steady_same:
            return
        payload = self._given_payload()
        # [预置值在此刻兑现] 与启动同款：捎带后清标记，遥测采纳恢复正常。
        self._preset_dirty = False
        self._send_op(proto.OP_START, rev=reverse, **payload)

    def _given_payload(self):
        """当前界面给定值 → 捎带给启动/点动的 {hz, rpm?}。

        频率模式只带 hz；转速模式同时带 rpm 与换算出来的 hz（服务端按
        rpm 优先换算，hz 作为已算好的结果一并给出，避免两边换算口径漂移）。
        """
        value = float(self.freq_spin.value())
        if self._speed_mode_now() == self.SPEED_MODE_RPM:
            hz = (value / self._rated_rpm * self._rated_hz
                  if self._rated_rpm > 0 else 0.0)
            return {"rpm": value, "hz": hz}
        return {"hz": value}

    def _sync_run_button(self, running, releasable=True):
        """按运行状态同步启停按钮的文字与配色。

        :param releasable: 控制闸是否放行（False 时按钮置灰由别处统一处理）
        """
        if running:
            self.btn_run.setText("停止")
            self.btn_run.setStyleSheet(
                "QPushButton { color: #FFFFFF; background-color: #C62828;"
                " font-weight: bold; }")
        else:
            self.btn_run.setText("启动")
            self.btn_run.setStyleSheet(
                "QPushButton { color: #FFFFFF; background-color: #2E7D32;"
                " font-weight: bold; }")

    def _given_unit(self):
        """当前给定值的单位（rpm / Hz）——提示文案与换算共用一处。"""
        return "rpm" if self._speed_mode_now() == self.SPEED_MODE_RPM else "Hz"

    def _preset_given_text(self):
        """停机预置的提示文案（**唯一事实源**）。

        [为什么单独抽一个] refresh() 每 200ms 跑一次并**重刷**提示行 ⇒
        预置文案必须能从「当前给定值」随时重新生成（否则刚拖出来的预置值
        会被通用文案冲掉，操作员看不到自己预置了多少）。

        [0 的特例] 服务端把捎带给定里的 **0 当「未指定」**（两端同口径：
        Python `devices.py::_resolve_given_hz` 返回 0 = 未指定、
        `apply_control` 里 `if given_hz > 0` 才写频率；C 端
        `HsfServerApp.c` 同款注释）⇒ 预置 0 之后启动，设备是**沿用变频器
        里已有的给定**，不是"按 0 运行" ⇒ 文案不能说"启动时按此值运行"
        （那是假的）⇒ 0 单独一句话。
        """
        value = int(self.freq_spin.value())
        unit = self._given_unit()
        if value <= 0:
            return ("已预置给定 0 %s（0 表示不指定给定，启动时沿用变频器"
                    "当前值）" % unit)
        return ("已预置给定 %d %s，启动时按此值运行（停机时不下发设备）"
                % (value, unit))

    def _send_set_speed(self, silent=False, preset_only=False):
        """按当前调速方式**提交**给定：运行中＝在线下发；停机＝只预置。

        :param silent: True 时不覆盖状态栏（去抖那条紧跟别的命令时用）
        :param preset_only: True = **强制**只预置、不发帧（停机时自动预置，
                       此参数保留给显式调用方）

        [**唯一收口** 2026-11-18] 给定的**所有**交互路径（滑块松手 / 拖动
        去抖 / 数字框去抖 / 历史上的「下发」按钮）都走这里 ⇒ 停机时的行为
        天然一致：**只预置、不发帧**。

        [为什么停机不能发帧] 服务端把给定当**运行参数**：停机时单独下发给定
        会被拒（`变频器处于停机状态，不能下发给定（请先启动后再调速）`）⇒
        发了就是状态栏一条吓人的「命令被拒」——可这恰恰是**预期行为**
        （页面提示本来就写着"停机只预置给定"）⇒ 不能把预期行为说成错误。
        预置值由 `_given_payload()` 在启动/点动帧里捎带下去 ⇒
        **启动时确实按这个预置值运行**。
        """
        value = float(self.freq_spin.value())
        if preset_only or not self._is_running():
            # [预置] 不发帧，只记标记 + 刷提示（提示行由 refresh 持续维持）。
            self._preset_dirty = True
            msg = self._preset_given_text()
            self._ctrl_hint.setText(msg)
            if not silent:
                self.ctx.set_status(msg)
            return
        self._preset_dirty = False
        if self._speed_mode_now() == self.SPEED_MODE_RPM:
            hz = value / self._rated_rpm * self._rated_hz if \
                self._rated_rpm > 0 else 0.0
            self._send_op(proto.OP_SET_SPEED, rpm=value, hz=hz, silent=silent)
        else:
            self._send_op(proto.OP_SET_FREQUENCY, hz=value, silent=silent)

    def _on_set_speed(self):
        """立即提交给定（滑块松手走这条：手已离开，意图明确，不等去抖）。

        [没有「下发」按钮了] 见构造处说明：用户 2026-11-06 要求去掉按钮、
        改值即生效。本方法现在只被 `_on_slider_released` 调用。
        [停机时只预置] 判定在 `_send_set_speed`（唯一收口）里。
        """
        self._send_set_speed()

    def on_enter(self):
        """入页时拉一次快照：顺便探测「设备是否装配」。

        [为什么用快照探测而不是看健康] 健康条目里 kind=0 的那台可能是
        别的侧；快照请求的应答直接用「ok=false + 原因」告诉我们这台能不能用，
        比解析健康表更直接。
        """
        # [换主题后补刷档位色] 蓝档条色取主题 accent_fill ⇒ 换主题后
        # own-QSS 里还是旧色；本页按代数补刷一次（隐藏页切入时才刷 ⇒
        # 换主题当下看不见的页不花这个钱）。
        if getattr(self, "_speed_band_theme_gen", -1) != theme.generation():
            self._speed_band_theme_gen = theme.generation()
            self._reapply_speed_band()
        def _done(code, dtype, data):
            """快照应答（**网络线程**）：解析后投递到 UI 线程再改控件。

            [为什么必须投递] 这里要 `_rpm_hint.setText()` 和
            `_on_speed_mode()`（后者改 QSpinBox 的量程/后缀/值）——
            都是 QWidget 操作，从网络线程直接调会让 Qt 崩进程。
            """
            from . import bson as _bson
            try:
                doc = _bson.decode(data) if dtype == proto.DATATYPE_BSON else {}
            except ValueError:
                return
            ok_flag = doc.get("ok") is not False
            err_text = doc.get("err", "设备未就绪")
            rpm = doc.get("ratedRpm")
            hz = doc.get("ratedHz")
            smax = doc.get("stirMaxRpm")
            has_rated = (isinstance(rpm, (int, float)) and rpm > 0) or \
                        (isinstance(hz, (int, float)) and hz > 0)
            has_limit = isinstance(smax, (int, float)) and smax > 0

            def _apply():
                if not ok_flag:
                    self._device_ready = False
                    self._not_ready_reason = err_text
                else:
                    self._device_ready = True
                    self._not_ready_reason = ""
                # 额定点由服务端下发（Hz ↔ rpm 换算依据）。
                if isinstance(rpm, (int, float)) and rpm > 0:
                    self._rated_rpm = float(rpm)
                if isinstance(hz, (int, float)) and hz > 0:
                    self._rated_hz = float(hz)
                # [2026-11-25] 搅拌最高转速：输入框/滑块上限取 min。
                if has_limit:
                    self._stir_max_rpm = float(smax)
                if has_rated or has_limit:
                    _lim = min(self._rated_rpm, self._stir_max_rpm)
                    _base = ("输出转速为频率换算值（额定点 %.0f rpm @ "
                             "%.0f Hz" % (self._rated_rpm, self._rated_hz))
                    if _lim < self._rated_rpm:
                        _base += "，最高限速 %.0f rpm" % _lim
                    self._rpm_hint.setText(_base + "）")
                    self._on_speed_mode()
            self.ctx.bridge.run_in_ui(_apply)

        def _err(msg):
            self._device_ready = False
            self._not_ready_reason = msg
        self.ctx.bridge.request(proto.CMD_VFD_SNAPSHOT, None, on_done=_done,
                                on_error=_err)

    # ---- 控制 ----
    def _send_op(self, op, rev=False, hz=None, rpm=None, silent=False):
        reason = self.ctx.control_blocked_reason()
        if reason:
            self.ctx.set_status("禁止操作：%s" % reason)
            return
        doc = {"op": int(op)}
        if op in (proto.OP_START, proto.OP_JOG):
            doc["rev"] = bool(rev)
        if hz is not None:
            doc["hz"] = float(hz)
        if rpm is not None:
            doc["rpm"] = float(rpm)
        # [手动加速度 2026-11-26] 运动类命令捎带加速度（0 = 不发键，不碰参数）；
        # 服务端先写加速时间再发命令字（_VFD_ACCEL_OPS 同款闸）。
        if op in (proto.OP_START, proto.OP_JOG,
                  proto.OP_SET_FREQUENCY, proto.OP_SET_SPEED):
            _accel = float(self.accel_spin.value())
            if _accel > 0.0:
                doc[proto.VFD_ACCEL_RPM_S] = _accel
        if not silent:
            self.ctx.set_status("下发命令 op=%d…" % op)
        self.ctx.bridge.send_vfd_control(doc, on_done=self._on_ctrl_done,
                                         on_error=self._on_ctrl_err)

    def _on_ctrl_done(self, code, dtype, data):
        """控制应答（**网络线程**）：解析后投递到 UI 线程再改界面。"""
        from . import bson
        try:
            doc = bson.decode(data) if dtype == proto.DATATYPE_BSON else {}
        except ValueError:
            doc = {}
        ok = bool(doc.get("ok"))
        err = doc.get("err", "未知原因")

        def _apply():
            if ok:
                self.ctx.set_status("命令已受理")
            else:
                self.ctx.set_status("命令被拒：%s" % err)
        self.ctx.bridge.run_in_ui(_apply)

    def _on_ctrl_err(self, msg):
        self.ctx.bridge.run_in_ui(
            lambda: self.ctx.set_status("命令失败：%s" % msg))

    def _on_set_freq(self):
        """（历史遗留的「下发频率」入口）：走**统一收口**。

        [为什么改 2026-11-18] 原先这里直接 `_send_op(OP_SET_FREQUENCY)` ⇒
        **绕过了停机判定**（停机也发帧 ⇒ 服务端拒 ⇒ 状态栏「命令被拒」）。
        现统一走 `_send_set_speed` ⇒ 停机只预置、运行中才在线下发。
        （本方法当前没有调用方——「下发」按钮 2026-11-06 已去掉——留着是为了
        以后再接线时不会漏掉停机判定。）
        """
        self._send_set_speed()

    # ---- 点动手持 ----
    def _jog_start(self, *_args):
        """按下点动：方向取**方向下拉框**（与启动同一口径）。

        [为什么方向跟随下拉框而不是两个按钮] 现场只有"点动"这一个动作，
        方向是参数。两个按钮（正转点动/反转点动）会让操作员在急停时刻
        还要先找对按钮，容易按错方向。
        """
        reason = self.ctx.control_blocked_reason()
        if reason:
            self.ctx.set_status("禁止点动：%s" % reason)
            return
        reverse = bool(self.dir_combo.currentData())
        # [点动给定同样捎带在每拍心跳里] 服务端拒绝停机时的独立给定，
        # 所以不能在按下时先发一条 SET_SPEED；且服务端点动看门狗 600ms
        # 需要每 200ms 重发，每拍都得带上给定（服务端每拍先写给定再发
        # 点动命令字）。给定在按下那一刻取一次，按住期间不随输入框变动。
        self._jog_given = self._given_payload()
        self._jog_active = True
        self._jog_reverse = reverse
        self._jog_repeat()
        self._jog_timer.start()
        self.ctx.set_status("点动中（%s，给定 %s）——松手即停"
                            % ("反转" if reverse else "正转",
                               self.freq_spin.text()))

    def _jog_repeat(self):
        """按住期间重发点动帧（服务端靠它刷新 600ms 看门狗）。"""
        if not self._jog_active:
            return
        doc = {"op": proto.OP_JOG, "rev": self._jog_reverse}
        doc.update(getattr(self, "_jog_given", None) or {})
        self.ctx.bridge.send_vfd_control(doc)

    def on_leave(self):
        """离页：**停点动与两个下发定时器**。

        [为什么必须停 2026-11-18 审计] 点动是「按住期间每 200ms 重发
        一帧点动」，服务端 600ms 收不到就自动停机。VfdPage 原先没有
        on_leave ⇒ 按住点动时切页（导航/菜单），点动定时器继续跑 ⇒
        **无人按下电机仍在点动**（安全相关）。松手事件也可能因指针移出
        按钮而不送达 ⇒ 只能靠 on_leave 兜底。
        """
        try:
            self._jog_stop()
        except Exception:                              # noqa: BLE001
            pass
        for name in ("_spin_send_timer", "_slider_send_timer"):
            timer = getattr(self, name, None)
            if timer is not None:
                try:
                    timer.stop()
                except Exception:                      # noqa: BLE001
                    pass

    def _jog_stop(self):
        if not self._jog_active:
            return
        self._jog_active = False
        self._jog_timer.stop()
        # 松手立刻发释放（不等看门狗），这是安全动作。
        self.ctx.bridge.send_vfd_control({"op": proto.OP_JOG_RELEASE})
        self.ctx.set_status("点动释放")

    # ---- 刷新 ----
    # ---- 趋势采集（前台 refresh 与后台常驻共用） ----
    def refresh_trend(self):
        """后台趋势采集：**不在本页**时也继续追点（用户口径「不在这个
        界面的时候不要暂停数据采集」）。只碰趋势缓冲，不动任何控件/按钮。

        由 MainWindow 的刷新拍调用（当前页走 refresh()，本页被跳过），见
        `_refresh_background_trends`。
        """
        st = self.ctx.model.vfd
        self._feed_trend(st, bool(st is not None and st.is_fresh()))

    def _feed_trend(self, st, fresh):
        """把最新遥测喂给趋势图（refresh 与 refresh_trend 共用一份判重）。

        [只在数据新鲜时追] 过期数据画进趋势图会伪造"设备还在报数"。
        [同一拍只追一次] updated_ms 判重：refresh() 200ms 一拍，遥测拍
        之间可能隔着多次刷新，重复喂会把窗灌满同值重复点。
        [getattr 兜底] updated_ms 是 VfdState 的固定字段；取不到的桩
        （离屏测试的轻量替身）视为"没有拍"，不追点。
        """
        t_ms = int(getattr(st, "updated_ms", 0) or 0)
        if (fresh and t_ms and t_ms != self._trend_last_ms
                and self._trend.accept_sample(t_ms)):
            self._trend_last_ms = t_ms
            if st.has("outputFreqHz"):
                self._trend.append("out", t_ms, st.output_freq_hz)
            if st.has("setFreqHz"):
                self._trend.append("set", t_ms, st.set_freq_hz)
            if st.has("outputCurrentA"):
                self._trend.append("cur", t_ms, st.output_current_a)

    def refresh(self):
        st = self.ctx.model.vfd
        fresh = st.is_fresh()

        def show(key, text, color=None):
            self._stats[key].set_value(text, color)

        if not fresh:
            for key in self._stats:
                show(key, "--")
            self._stats["run"].set_value("无数据", theme.CLR_OFFLINE)
        else:
            # ---- 运行状态显示（含过渡态）----
            #
            # [为什么不只看 running 位] 用户 2026-11-06：「点击停止后变频器是
            # 慢慢停机的，希望正在停机这个过程状态显示出来，还有正在加速、
            # 正在减速都显示下」。这三个过渡态由**服务端**按频率差推导后
            # 写进 run_state（M512 状态字只有 1/2/3，硬件不报细分，见
            # server_py/hsfsrv/devices.py::_derive_phase）。
            #
            # 配色：过渡态用**强调蓝**（在"动"，但不是故障也不是稳定运行），
            # 稳定运行用绿、故障用红、停机用黑 —— 一眼能分出四类。
            phase = st.run_state
            transition = phase in (proto.RUN_ACCELERATING,
                                   proto.RUN_DECELERATING)
            if st.faulted:
                color = theme.CLR_FAULT
            elif transition:
                color = "#1A66D0"
            elif st.running:
                color = theme.CLR_OK
            else:
                color = theme.text_color()
            show("run", st.run_state_text(), color)
            # 未提供的字段显示 "--"（掩码里没有 = 品牌没给这个量）。
            show("out", "%.2f" % st.output_freq_hz
                 if st.has("outputFreqHz") else "--")
            # 转速：与主页搅拌泵卡**同一口径**（model.vfd_display_rpm）：
            # 服务端按额定点由输出频率换算后下发（变频器无转速寄存器）；
            # 运行中且已在给定附近时按给定换算值显示（消除 0.1Hz 量化误差，
            # 「设 600 显示 599」），加速/减速/停机仍显示实际换算值。
            # [2026-11-27] 此前本页直接用原始 speedRpm ⇒ 主页 600、详情 599
            # 两处不一致；现两页都走同一个共用函数，缺省系数取铭牌 28.8
            # （与主页/网页一致；不传 _rated_rpm/_rated_hz，避免服务端改过
            # 额定点时两页口径又漂移）。
            _rpm_val = vfd_display_rpm(st, VFD_RPM_PER_HZ)
            # [显示渐变 2026-11-24 用户「电机转速也支持下，其他界面也支持
            #  下」] 按服务端下发的转速范围上色；缺范围键保持单色。
            _rpm_rng = None
            try:
                _rpm_rng = st.speed_range()
            except Exception:                          # noqa: BLE001
                _rpm_rng = None
            _rpm_color = (theme.gradient_color(_rpm_val, _rpm_rng[0],
                                               _rpm_rng[1])
                          if (_rpm_rng is not None and _rpm_val is not None
                              and getattr(st, "speed_gradient", True))
                          else None)
            if _rpm_val is not None:
                show("rpm", "%.0f" % _rpm_val, _rpm_color)
            else:
                show("rpm", "--")
            show("set", "%.2f" % st.set_freq_hz
                 if st.has("setFreqHz") else "--")
            show("bus", "%.1f" % st.bus_voltage_v
                 if st.has("busVoltageV") else "--")
            show("volt", "%.0f" % st.output_voltage_v
                 if st.has("outputVoltageV") else "--")
            show("cur", "%.2f" % st.output_current_a
                 if st.has("outputCurrentA") else "--")
            show("power", "%.2f" % st.output_power_kw
                 if st.has("outputPowerKw") else "--")
            show("torque", "%.1f" % st.torque_percent
                 if st.has("torquePercent") else "--")
            show("fault", st.fault_text(),
                 theme.CLR_FAULT if st.faulted else theme.CLR_OK)
            # [电机温度 2026-11-24] 与首页搅拌泵卡同口径：缺键显示 "--"；
            # 有值按远端「显示渐变范围·电机温度」上色（缺范围=正文色）。
            _mt_fn = getattr(st, "motor_temp_range", None)
            _mt_rng = _mt_fn() if callable(_mt_fn) else None
            _mt_val = (st.motor_temp_c
                       if (st.has("motorTempC")
                           and getattr(st, "motor_temp_c", None) is not None)
                       else None)
            _mt_color = (theme.gradient_color(_mt_val,
                                              _mt_rng[0], _mt_rng[1])
                         if (_mt_val is not None and _mt_rng is not None
                             and getattr(st, "motor_temp_gradient", True))
                         else theme.text_color())
            show("motor_temp",
                 "%.1f" % _mt_val if _mt_val is not None else "--",
                 _mt_color)

        # ---- 趋势追点（60 点滚动窗；缩放/平移不打断追点，对齐 C 端）----
        self._feed_trend(st, fresh)
        # 视口归属提示：接管后追点继续、窗口暂停右移，必须说清楚。
        self._trend_hint.setText(
            "" if self._trend.is_following()
            else "视口已接管：追点继续、窗口暂停右移")

        # 启停按钮跟随运行状态（运行中显示"停止"、停止时显示"启动"）。
        self._sync_run_button(fresh and st.running)

        reason = self.ctx.control_blocked_reason()
        if not reason and self._device_ready is False:
            reason = getattr(self, "_not_ready_reason", "") or "设备未就绪"
        for btn in self._control_buttons:
            btn.setEnabled(not reason)
        # [方向下拉随闸置灰 2026-11-19 用户「自动模式下下拉还能操作」实锅]
        # dir_combo 原先不在 _control_buttons 里 ⇒ 自动模式/无权限时仍能
        # 拉下来改选，运行中改选走 _on_dir_changed **真的发换向命令**（服务
        # 端会拒，但界面看着能操作、状态栏还蹦一条拒绝文案）。与 C 端
        # HsfMonitorVfd.c 的 m_dirCombo 随 gate 置灰同口径。
        self.dir_combo.setEnabled(not reason)
        # 调速方式下拉只切 Hz/rpm 本地单位（不发命令），但给定框在闸下已
        # 禁 ⇒ 单位切换无意义；整组控制区一起置灰，不留"还能动"的错觉。
        # [三端同款缺口] C 端 m_speedMode、网页端 speedModeSel 同批补齐。
        self.speed_mode.setEnabled(not reason)
        # [自由停车只在运行中可点 2026-11-08 用户口径] 停机态没有输出可断，
        # 按钮应置灰；与 C 客户端 HsfMonitorVfd.c 同口径（两端一致）。
        self.btn_free.setEnabled(not reason and bool(fresh and st.running))

        # ---- 调速输入：滑块与数字框都可改（停机=预置，运行=实时下发）----
        #
        # [为什么不再有「下发」按钮] 用户 2026-11-06：「去掉频率或转速下发，
        # 改成在启动状态下实时显示」。改值即生效，少一次点击。
        # 服务端仍拒绝**停机**时的在线给定（给定是运行参数）——所以停机时
        # 改值只预置、不发帧，启动时随命令带走（见 _on_slider_settled /
        # _on_spin_settled 的 running 分支）。
        running = bool(fresh and st.running)
        self.freq_slider.setEnabled(not reason)
        self.freq_spin.setEnabled(not reason)
        # [运行中禁点动 2026-11-06] 电机运行中点动会瞬间换向，物理上不成立
        # ⇒ 点动只在停机态可用（与服务端闸同口径双保险，C 客户端同批对齐）。
        # 例外：点动按住中（_jog_active）不更新——Qt 在禁用按下态按钮时会
        # 清按下态并发 released ⇒ 心跳停 + op101 ⇒ 点动一按就被掐。
        self.btn_jog.setEnabled(not reason and
                                (not running or self._jog_active))

        # ---- 滑块跟随变频器实际设定值 ----
        # [只在用户没在动它时同步] 正在拖/刚拖完（去抖计时器还在跑）时若被
        # 200ms 的遥测覆盖，手指还按着、滑块却跳回旧值 —— 体验是"拖不动"。
        # 判据用去抖计时器而不是 isSliderDown()：后者在离屏/部分平台不反映
        # 真实按下态（实测离屏恒 False）。
        # [停机不采纳] 停机时变频器回报的是**上次的**设定值；若拿它对冲，
        # 用户刚预置的给定会被立刻改回去（下面 _on_slider_settled 已按
        # running 决定发不发，这里同样只在运行中采纳）。
        if (fresh and running and st.has("setFreqHz")
                and not self._slider_send_timer.isActive()
                and not self._preset_dirty):
            self._adopt_set_freq(st.set_freq_hz)

        if reason:
            self._ctrl_hint.setText("控制已禁用：%s" % reason)
        elif not running:
            # [预置值优先 2026-11-18] 停机时刚拖/刚敲出来的给定是**预置值**
            # ⇒ 提示行要一直显示它（refresh 每 200ms 重刷 ⇒ 不能被通用文案
            # 冲掉，否则操作员看不到自己预置了多少）。
            if self._preset_dirty:
                self._ctrl_hint.setText(self._preset_given_text())
            else:
                self._ctrl_hint.setText(
                    "已停机：拖动/改值只预置给定，启动时按此值运行"
                    "（在线调速需先启动）")
        else:
            self._ctrl_hint.setText("")

    def _adopt_set_freq(self, hz):
        """把变频器回报的设定频率对到滑块/数字框上（保持当前调速口径）。

        :param hz: 变频器的设定频率（Hz）。转速模式下按额定点换算成 rpm。

        [编辑态守卫 2026-12-01 用户实机] 数字框持有焦点（操作员正在敲值）
        或滑块正被按住拖动 ⇒ 跳过本拍遥测回写——refresh 约 200ms 一拍，
        没有守卫时刚敲进去的字符立刻被回报值覆盖，"改值一直操作失败"。
        焦点离开（点到别处/提交）或松手后恢复回显。
        """
        if self.freq_spin.hasFocus() or self.freq_slider.isSliderDown():
            return
        if self._speed_mode_now() == self.SPEED_MODE_RPM:
            if self._rated_hz <= 0:
                return
            value = int(round(hz / self._rated_hz * self._rated_rpm))
        else:
            value = int(round(hz))
        lo, hi = self.freq_spin.minimum(), self.freq_spin.maximum()
        value = max(lo, min(hi, value))
        self._slider_syncing = True
        try:
            if self.freq_spin.value() != value:
                self.freq_spin.setValue(value)
            if self.freq_slider.value() != value:
                self.freq_slider.setValue(value)
            unit = ("rpm" if self._speed_mode_now() == self.SPEED_MODE_RPM
                    else "Hz")
            self._slider_value.setText("%d %s" % (value, unit))
            self._sync_speed_band(value)  # 分档着色（跨档才改样式）
        finally:
            self._slider_syncing = False


# ============================================================================
#                          监视 - 水质（浊度）
# ============================================================================

def _turb_trend_short_name(server_name):
    """浊度仪设备名 → 趋势图例短名（2026-11-24 用户「图例没必要写进水
    浊度仪，直接进水就可以了，出水也是」）。

    「进水浊度仪 / 出水浊度仪」→「进水 / 出水」；其余名字原样返回（不猜、
    不硬截——C 栈缺省名是「浊度仪1/2」，截了会只剩数字）。
    """
    name = str(server_name or "").strip()
    for short in ("进水", "出水"):
        if name.startswith(short):
            return short
    return name


class WaterPage(Page):
    """水质页（两台浊度仪 + 水温 + 浊度趋势）。

    [2026-11-22 用户定案「水质与流量拆成两页」] 原「水质监测」页同时放
    电磁流量计 + 浊度×2 + 进水泵，信息密度过高；现拆成：
      · **页 6 水质**（本页）= 两台浊度仪（含水温）+ 浊度趋势；
      · **页 18 流量** = 电磁流量计 + 进水泵 + 瞬时流量趋势。
    页号追加末尾、不重排既有页；**C 端未拆**（仍是一页 HsfMonitorFlowMeter）。

    ============================================================================
                                  版式
    ============================================================================

        ┌──────────────────────────────────────────────────────┐
        │ 浊度监测                                              │
        │  进水浊度仪        出水浊度仪                          │
        │  12.43 NTU  水温 19.3℃    3.22 NTU                   │
        │  与电磁流量计共用一路 485…                            │
        ├──────────────────────────────────────────────────────┤
        │ 实时趋势（浊度1 / 浊度2 / 水温）                      │
        └──────────────────────────────────────────────────────┘
    """

    TOPICS = (proto.TOPIC_TURBIDITY_STATUS,)

    #: 浊度视觉告警阈值（NTU）。
    #:
    #: [为什么阈值放客户端] 这只是**显示口径**（数字标不标红），不是报警判据：
    #: 真要进报警列表/推送事件，必须挪到服务端（客户端各自算阈值必然漂移，
    #: 而且断线时客户端看到的是旧值）。这里仅做低风险的视觉提示。
    TURBIDITY_WARN_NTU = 20.0

    #: 趋势序列：两路浊度 + 水温（流量趋势已随流量计挪到 FlowPage）。
    #: [水温 2026-11-22] 只有带温度的机型（站3 ZHEYI-5100ZDY）才有点；
    #: 无温度机型该曲线恒无点（图例仍可勾选，不画线），不编 0℃。
    TREND_SERIES = (
        ("turb1", "浊度1 NTU"),
        ("turb2", "浊度2 NTU"),
        ("temp", "水温 ℃"),
    )

    def __init__(self, ctx):
        Page.__init__(self, ctx)
        self.add_header("水质", "浊度仪 ×2")

        turb_card = Card("浊度监测")
        # [每台一个横向行布局，不能把数值与单位塞进同一网格单元]
        # 塞同一格会让两个控件**重叠绘制**（实测 12.15 和 NTU 叠在一起），
        # 因为 QGridLayout 允许同格多控件，后加的画在上层且不自动错开。
        # 用 QHBoxLayout 让单位紧跟数值右侧，基线对齐更自然。
        self._turb_rows = []          # [(name_label, value_label)]
        self._turb_units = []         # [unit_label]（单独留一份，便于自测查重叠）
        self._turb_temps = []         # [temp_label]（水温；只有带温度的机型有）
        for idx in range(2):
            row = QHBoxLayout()
            row.setSpacing(6)
            name = QLabel("浊度仪%d" % (idx + 1))
            name.setStyleSheet(
                "QLabel { color: palette(mid); font-size: 20px;"
                " background: transparent; }")
            value = QLabel("--")
            value.setStyleSheet(
                "QLabel { color: palette(text); font-size: 45px; font-weight: bold;"
                " background: transparent; }")
            value.setAlignment(Qt.AlignBottom | Qt.AlignLeft)
            unit = QLabel("NTU")
            unit.setStyleSheet(
                "QLabel { color: palette(mid); font-size: 20px;"
                " background: transparent; padding-bottom: 8px; }")
            unit.setAlignment(Qt.AlignBottom | Qt.AlignLeft)
            # [水温 2026-11-10] 带温度的机型（站3 ZHEYI-5100ZDY）一帧
            # 0x0000×4 同刻读出浊度+温度，温度跟浊度并列显示；站1
            # WZT-701A 无温度 ⇒ 该标签不显示（不是显示 0℃）。
            temp = QLabel("")
            temp.setStyleSheet(
                "QLabel { color: palette(mid); font-size: 20px;"
                " background: transparent; padding-bottom: 8px; }")
            temp.setAlignment(Qt.AlignBottom | Qt.AlignLeft)
            temp.setVisible(False)
            row.addWidget(name)
            row.addSpacing(6)
            row.addWidget(value)
            row.addWidget(unit)
            row.addSpacing(14)
            row.addWidget(temp)
            row.addStretch(1)
            turb_card.body.addLayout(row)
            self._turb_rows.append((name, value))
            self._turb_units.append(unit)
            self._turb_temps.append(temp)

        self._turb_note = QLabel("")
        self._turb_note.setWordWrap(True)
        self._turb_note.setStyleSheet(theme.caption_label_qss())
        self._turb_note.setVisible(False)
        turb_card.add(self._turb_note)

        # [用说明行填掉下方留白] 两行读数之外的空白用"共用 485 口、站号
        # 1/3（站号在服务端 config 可改）"填上——现场查线最常问的就是这个。
        turb_hint = QLabel("与电磁流量计共用一路 485（站号 1 / 站号 3）；"
                           "超过 %.0f NTU 标红。"
                           % self.TURBIDITY_WARN_NTU)
        turb_hint.setWordWrap(True)
        turb_hint.setStyleSheet(theme.caption_label_qss())
        turb_card.add(turb_hint)
        turb_card.body.addStretch(1)
        self.root.addWidget(turb_card)

        # ---- 实时趋势（浊度×2 + 水温；缺省刷新 2s）----
        # [吃尾部余量] 对齐 C 端 2026-11-07 口径：不再尾部 addStretch 把
        # 余量沉到图下方留白，趋势卡吃 stretch=1 把多余高度全归图表。
        trend_card, self._trend, self._trend_hint = \
            _trend_card(self.TREND_SERIES, default_ms=2000)
        self.root.addWidget(trend_card, 1)
        #: 浊度上一拍时刻（单路推送判重，见 _trend_feed）。
        self._trend_last_turb_ms = 0

    # ==================================================================
    #                            刷新
    # ==================================================================
    def refresh_trend(self):
        """后台趋势采集：不在本页时也继续追点（只喂缓冲，不动界面）。"""
        self._trend_feed()

    def refresh(self):
        self._render_turbidity()
        self._trend_feed()
        self._trend_hint.setText(
            "" if self._trend.is_following()
            else "视口已接管：追点继续、窗口暂停右移")

    def _trend_feed(self):
        """把本拍浊度喂给趋势图（单路推送，按 updated_ms 判重追点）。

        [无数据不追] 浊度离线（ntu=None）时不追点：趋势图是"实测曲线"，
        编造平点比缺口更危险。
        [同一拍只追一次] refresh() 200ms 一拍、遥测可能慢于它；按
        updated_ms 判重，同一拍重复喂会把 60 点窗灌满同值重复点。
        [按侧择优] 取「优先侧 + 兜底侧」挑中的那一侧快照（model.pick()），
        另一侧的空帧（没装设备）既不顶替读数、也不当成新点喂趋势。
        [两序列同一拍] 两路浊度在同一次推送里到达 ⇒ 共用一次节拍闸
        （stream="turb"），不能各自算节拍（否则点会错位）。
        [水温 2026-11-22] 带温度的机型（站3）随帧下发 v{i}_temp；遍历
        0/1 取**第一个**非 None 的值追一条 "temp"（两台表在同一侧）。
        **没有温度机型 ⇒ 不 append**（该曲线无点，不编 0℃）。
        """
        tb = self.ctx.model.turbidity.pick()
        if tb is not None:
            tb_ms = int(tb.updated_ms or 0)
            if (tb_ms and tb_ms != self._trend_last_turb_ms
                    and self._trend.accept_sample(tb_ms, "turb")):
                self._trend_last_turb_ms = tb_ms
                for key, idx in (("turb1", 0), ("turb2", 1)):
                    ntu = tb.ntu_of(idx)
                    if ntu is not None:
                        self._trend.append(key, tb_ms, ntu)
                for idx in (0, 1):
                    temp = tb.temp_of(idx)
                    if temp is not None:
                        self._trend.append("temp", tb_ms, temp)
                        break

    def _render_turbidity(self):
        # [按侧择优] 两台浊度仪在同一侧；另一侧的"两台都离线"帧不能顶替
        # 真读数（model.pick()）。
        st = self.ctx.model.turbidity.pick()
        # [水温渐变 2026-12-09 用户「这边的颜色你忘记接了」] 与首页浊度卡
        # 同款：水温数值按**水温自己的渐变档**（随帧 tempRangeMin/Max；
        # 缺配置回落 0~50 ℃）上色，前后缀保持灰。
        _temp_rng = (st.temp_range() if st is not None else None) or (0.0, 50.0)
        for idx, (name_lbl, value_lbl) in enumerate(self._turb_rows):
            temp_lbl = self._turb_temps[idx]
            if st is None:
                value_lbl.setText("--")
                value_lbl.setStyleSheet(
                    "QLabel { color: #9E9E9E; font-size: 45px;"
                    " font-weight: bold; background: transparent; }")
                temp_lbl.setVisible(False)
                continue
            # 名字由服务端给（客户端不猜"原水/出水"）
            server_name = st.name_of(idx)
            if server_name:
                name_lbl.setText(server_name)
                # [图例跟随设备名 2026-11-24 用户「水质界面的折线图图例名字
                #  没跟着改」] TREND_SERIES 里写死「浊度1/浊度2」，服务端
                # 改名（进水浊度仪/出水浊度仪）后趋势图例不跟 ⇒ 这里把下发
                # 名字同步进图（set_series_name 幂等，同名早退不重绘）。
                # [图例再缩短 2026-11-24 用户「图例没必要写进水浊度仪，直接
                #  进水就可以了」] 图例只留位置短名；卡片上的设备名照旧。
                # [单位保留 同轮追加「NTU 单位还是要带上的」] 短名后仍补 NTU。
                _short = _turb_trend_short_name(server_name)
                self._trend.set_series_name(
                    "turb1" if idx == 0 else "turb2",
                    _short if "NTU" in _short.upper() else _short + " NTU")
            ntu = st.ntu_of(idx)
            if ntu is None:
                value_lbl.setText("--")
                value_lbl.setStyleSheet(
                    "QLabel { color: #9E9E9E; font-size: 45px;"
                    " font-weight: bold; background: transparent; }")
                temp_lbl.setVisible(False)
                continue
            value_lbl.setText("%.2f" % ntu)
            # [显示渐变 2026-11-24 用户「这些数字不仅在主界面上，其他界面
            #  也支持下」] 与首页同一色带（逐台范围随帧下发）；缺范围键
            # （老服务端）退回旧的「到 20 NTU 标红」口径。
            _rng = st.range_of(idx)
            _grad = (theme.gradient_color(ntu, _rng[0], _rng[1])
                     if (_rng is not None and st.gradient_of(idx))
                     else None)
            color = _grad or (theme.CLR_FAULT
                              if ntu >= self.TURBIDITY_WARN_NTU
                              else theme.text_color())
            value_lbl.setStyleSheet(
                "QLabel { color: %s; font-size: 45px; font-weight: bold;"
                " background: transparent; }" % color)
            # 水温：缺值 = 这台表没有温度 ⇒ 不显示（不写 0℃）
            temp = st.temp_of(idx)
            if temp is None:
                temp_lbl.setVisible(False)
            else:
                _tc = (theme.gradient_color(temp, _temp_rng[0], _temp_rng[1])
                       or theme.text_color())
                temp_lbl.setText('水温 <span style="color:%s">%.2f</span> ℃'
                                 % (_tc, temp))
                temp_lbl.setVisible(True)
        if st is None:
            self._turb_note.setText(
                "未收到浊度仪数据（服务端未装配 / 从站失联）")
            self._turb_note.setVisible(True)
        elif st.count == 0:
            self._turb_note.setText("服务端未装配浊度仪")
            self._turb_note.setVisible(True)
        else:
            self._turb_note.setVisible(False)


# ============================================================================
#                        监视 - 流量（流量计 + 进水泵）
# ============================================================================

class FlowPage(Page):
    """流量页（电磁流量计 + 进水泵控制 + 瞬时流量趋势）。

    [2026-11-22 用户定案「水质与流量拆成两页」] 原「水质监测」页的三块
    内容按工艺链拆开：浊度留页 6（水质），流量计/进水泵/流量趋势落到本页
    （页 18，**页号追加末尾、不重排既有页**）。页号追加而非插在水质旁：
    页号是操作手册契约，既有页号一律不动。**C 端未拆**（仍是一页
    HsfMonitorFlowMeter）⇒ 本页仅 Python 客户端 + web 有。

    ============================================================================
                                  版式
    ============================================================================

        ┌───────────────────────────────────────┬──────────────┐
        │ 电磁流量计 · LD 系列                  │ 进水泵        │
        │  瞬时流量 瞬时流速 正向累积 反向累积   │ [启动][停止]  │
        │  正常                                 │ 运行/停止状态 │
        │                                       │ 无运行反馈说明│
        ├───────────────────────────────────────┴──────────────┤
        │ 实时趋势（流量/流速/正反向累积；吃剩余高度 ⇒ 图更大）        │
        └──────────────────────────────────────────────────────┘
    """

    TOPICS = (proto.TOPIC_FLOWMETER_STATUS,
              proto.TOPIC_PUMP_STATUS,
              proto.TOPIC_DOSING_FLOW_STATUS)

    #: 趋势序列：流量计读数（浊度两路留在 WaterPage）。
    #: [2026-11-22 用户口径] 同一拍把四个值都喂进去——累积量是慢变量，
    #: 但在同一张图上能看出"跑了多少水"，比只看瞬时流量直观。
    #: [产水量/清洗量 2026-12-01 用户「实时趋势图中也可以增加」] 追加两条
    #: 长期累计曲线（服务端按实例统计归属累加，与首页/历史同源）。
    TREND_SERIES = (
        ("flow", "瞬时流量"),
        ("speed", "瞬时流速"),
        ("fwd", "正向累积"),
        ("rev", "反向累积"),
        ("prod", "产水量"),
        ("clean", "清洗量"),
    )

    def __init__(self, ctx):
        Page.__init__(self, ctx)
        self.add_header("流量", "电磁流量计 · 进水泵")
        #: 当前选中的泵（0x0114 的 index）。缺省 0 = 进水泵（单台时唯一
        #: 选择，界面与旧版逐位一致）；两台时由下拉切换。
        self._pump_index = 0

        # ---- 流量计卡（一行多块，主读数最大）----
        flow_card = Card("电磁流量计 · LD 系列")
        from .widgets import StatBlock
        fgrid = QHBoxLayout()
        fgrid.setSpacing(26)
        self._flow_blocks = {}
        for key, caption, unit, size in (
                ("flow", "瞬时流量", "m³/h", 28),
                ("speed", "瞬时流速", "m/s", 24),
                ("fwd", "正向累积", "m³", 24),
                ("rev", "反向累积", "m³", 22)):
            block = StatBlock(caption, unit, "--", value_size=size)
            fgrid.addWidget(block)
            self._flow_blocks[key] = block
        fgrid.addStretch(1)
        self._flow_alarm = QLabel("--")
        self._flow_alarm.setAlignment(Qt.AlignBottom | Qt.AlignRight)
        fgrid.addWidget(self._flow_alarm)
        flow_card.body.addLayout(fgrid)

        # [产水量/清洗量 2026-12-01 用户「电磁流量计卡片中增加显示」]
        # 第二行两个数值块（与首页流量计卡同口径；4 个读数已占满第一行，
        # 再并排会把卡片挤断行）。数据来自服务端统计引擎（与首页/历史同源）。
        fgrid2 = QHBoxLayout()
        fgrid2.setSpacing(26)
        for key, caption, unit, size in (
                ("prod", "产水量", "m³", 24),
                ("clean", "清洗量", "m³", 24)):
            block = StatBlock(caption, unit, "--", value_size=size)
            fgrid2.addWidget(block)
            self._flow_blocks[key] = block
        fgrid2.addStretch(1)
        flow_card.body.addLayout(fgrid2)

        self._flow_note = QLabel("")
        self._flow_note.setWordWrap(True)
        self._flow_note.setStyleSheet(theme.caption_label_qss())
        self._flow_note.setVisible(False)
        flow_card.add(self._flow_note)
        # [同排等高 2026-11-22] 泵卡带说明文字比流量卡高 ⇒ 流量卡被拉高时
        # 多余高度会均摊到标题上方（截图：页头与卡标题之间空一行）⇒ 沉底。
        flow_card.add_bottom_stretch()

        # ---- 流量计 + 进水泵同排（2026-11-22 用户口径）----
        # [为什么同排] 泵卡只有两个按钮 + 状态/说明，单占一整行会白吃
        # ~150px 高度；与流量计卡并排后腾出的高度全给下方趋势图（图更大）。
        # 比例 3:2：流量卡要放 4 个数值块 + 报警文案，泵卡只放按钮。
        bottom = QHBoxLayout()
        bottom.setSpacing(10)
        bottom.addWidget(flow_card, 3)
        pump_card = Card("进水泵")
        # [名字写到卡标题上，不在正文里重复一遍] 正文再放一个"进水泵"
        # 就是同一句话连说两次。服务端给了名字就地更新标题（见 _render_pump）。
        self._pump_card = pump_card

        # [两台泵 2026-12-07] 加药搅拌泵（pump_items[1]，DO10）也要能从
        # 这里开关——0x0114 本来就带 index（服务端按 index 路由到对应
        # PumpItem），只有客户端把 index 写死成了 0。加一台下拉：列出
        # model 里的泵（count 驱动），改选即切控制目标；老服务端只有
        # 1 台时下拉不出现（界面与旧版逐位一致）。
        prows = QHBoxLayout()
        prows.setSpacing(8)
        self.pump_combo = QComboBox()
        self.pump_combo.setMinimumWidth(120)
        self.pump_combo.currentIndexChanged.connect(self._on_pump_changed)
        self.pump_combo.setVisible(False)     # 收到 count>=2 才出现
        prows.addWidget(self.pump_combo, 0)
        self.btn_pump_on = QPushButton("启动")
        self.btn_pump_on.setMinimumHeight(38)
        self.btn_pump_on.clicked.connect(lambda: self._request_pump(True))
        self.btn_pump_off = QPushButton("停止")
        self.btn_pump_off.setMinimumHeight(38)
        self.btn_pump_off.clicked.connect(lambda: self._request_pump(False))
        prows.addWidget(self.btn_pump_on, 1)
        prows.addWidget(self.btn_pump_off, 1)
        pump_card.body.addLayout(prows)

        self._pump_state = QLabel("--")
        self._pump_state.setStyleSheet(
            "QLabel { font-size: 21px; font-weight: bold; color: palette(mid);"
            " background: transparent; }")
        pump_card.add(self._pump_state)

        # [必须写明"无反馈"] 现场泵只有接触器输出，没有任何运行反馈点。
        # 不说清楚会让人把"输出已开"当成"泵确已在转"，那是两回事。
        # [不写 Markdown] QLabel 不解析标记，写成 **xx** 会原样显示星号。
        self._pump_note = QLabel(
            "现场仅有接触器输出、无运行反馈点：此处显示的是"
            "输出命令状态，不代表泵确实在转。")
        self._pump_note.setWordWrap(True)
        self._pump_note.setStyleSheet(theme.caption_label_qss())
        pump_card.add(self._pump_note)
        pump_card.body.addStretch(1)
        bottom.addWidget(pump_card, 2)
        self.root.addLayout(bottom)

        # ---- 加药流量计 · K24 卡（2026-12-03；电磁流量计卡之后、趋势之前）----
        # [同一页不新开页] 规格 §5：流量页在现有电磁流量计卡之后新增
        # 「加药流量计 · K24」卡。趋势仍吃剩余高度（本卡不加 stretch、
        # 趋势卡 stretch=1 不动 ⇒ 卡不抢趋势高度）。
        self._build_dosing_flow_card()

        # ---- 实时趋势（流量/流速/正反向累积；缺省刷新 2s）----
        # [吃尾部余量] 对齐 C 端 2026-11-07 口径：不再尾部 addStretch 把
        # 余量沉到图下方留白，趋势卡吃 stretch=1 把多余高度全归图表。
        # [2026-11-25 Y 轴] 四序列量程差 115 m³ vs 0.00 m³/h（4 个量级）⇒
        # 用公共 0~1 相对轴（各线按自身视口 max 满幅），真实量程见图例。
        trend_card, self._trend, self._trend_hint = \
            _trend_card(self.TREND_SERIES, default_ms=2000,
                        axis_mode=TrendChart.AXIS_NORMALIZED)
        # [趋势高度不许被压 2026-12-05 用户「下面的实时趋势图表高度是不是
        # 又被压缩了」] K24 卡 + 顶部两张卡在 720 高窗口里把 stretch 分完
        # ⇒ 绘图区只剩 ~100px。给趋势卡最小高 420（控制条/图例约占 140，
        # 绘图区仍有 ~280）；窗口不够高时整页滚动，不拿绘图区去挤。
        trend_card.setMinimumHeight(420)
        self.root.addWidget(trend_card, 1)
        #: 流量计上一拍时刻（单路推送判重，见 _trend_feed）。
        self._trend_last_flow_ms = 0

    # ==================================================================
    #                  加药流量计 · K24（2026-12-03）
    # ==================================================================
    def _build_dosing_flow_card(self):
        """K24 加药流量计卡：主读数行 + 参数行 + 设备信息行 + 占位提示行。"""
        from .widgets import StatBlock
        card = Card("加药流量计 · K24")
        self._dosing_card = card

        # ---- 主读数行：瞬时流量 / 平均流速 / 计量值 / 班累 / 总累 ----
        # [单位随服务端] 单位文案由服务端按单位码下发（unitText）⇒ 建卡
        # 时先空着，渲染时 set_suffix 跟值一起换。
        self._dosing_blocks = {}
        grid = QHBoxLayout()
        grid.setSpacing(26)
        for key, caption, size in (
                ("instant", "瞬时流量", 28),
                ("avg", "平均流速", 24),
                ("dose", "计量值", 24),
                ("shift", "班累", 22),
                ("total", "总累", 22)):
            block = StatBlock(caption, "", "--", value_size=size)
            grid.addWidget(block)
            self._dosing_blocks[key] = block
        grid.addStretch(1)
        card.body.addLayout(grid)

        # ---- 参数行：单价 / 单位 / 系数 / 校正脉冲 / 时间戳 / 时间单位 ----
        grid2 = QHBoxLayout()
        grid2.setSpacing(26)
        for key, caption, size in (
                ("price", "单价", 20),
                ("unit", "单位", 20),
                ("coefficient", "系数", 20),
                ("pulse", "校正脉冲", 20),
                ("timestamp", "时间戳", 20),
                ("timeunit", "时间单位", 20)):
            block = StatBlock(caption, "", "--", value_size=size)
            grid2.addWidget(block)
            self._dosing_blocks[key] = block
        grid2.addStretch(1)
        card.body.addLayout(grid2)

        # ---- 设备信息行（产品/硬件/软件；小字）----
        # [tooltip 兜底 2026-12-03] 窄窗（640@1.5×）下这一行可能放不下 ⇒
        # 全文挂 tooltip（§38 文字裁剪扫描的"信息可达"口径：省略号/提示
        # 兜底不算硬裁）。
        self._dosing_info = QLabel("--")
        self._dosing_info.setStyleSheet(theme.caption_label_qss())
        self._dosing_info.setWordWrap(False)
        self._dosing_info.setToolTip("--")
        card.add(self._dosing_info)

        # ---- 离线/停用提示行（恒占位：固定高、无文案只清字）----
        # [尺寸铁律] 内容可变但几何不可变 ⇒ 不用 setVisible，按行高给
        # 固定高（AGENTS「提示行恒占位」口径，阀卡/智能执行器卡同款）。
        from PyQt5.QtGui import QFontMetrics
        self._dosing_note = QLabel("")
        self._dosing_note.setWordWrap(False)
        self._dosing_note.setStyleSheet(theme.caption_label_qss())
        self._dosing_note.setFixedHeight(
            QFontMetrics(self._dosing_note.font()).lineSpacing() + 2)
        self._dosing_note.setSizePolicy(QSizePolicy.Ignored, QSizePolicy.Fixed)
        card.add(self._dosing_note)
        card.add_bottom_stretch()
        self.root.addWidget(card)

    def _render_dosing_flow(self):
        """K24 卡从 model.dosing_flow 取最新一帧落地（推送/快照同一源）。

        [防御式取 model] 本页的单卡测试壳（m_trendch_Ctx）只给 flowmeter/
        pump 最小 model ⇒ 缺 dosing_flow 时按"无数据"渲染，不抛。
        """
        st = getattr(self.ctx.model, "dosing_flow", None)
        # [2026-12-14 用户「禁用的时候不显示这个卡片」] 停用/未装配
        # （服务端 disabled=true）⇒ 整卡隐藏（重新启用自动回来）；
        # 其余状态照常。未收到过帧（老服务端）不隐藏（维持 "--" 现状）。
        if st is not None:
            self._dosing_card.setVisible(not bool(st.disabled))
        blocks = self._dosing_blocks
        if st is None or not st.updated_ms:
            # 一帧都没收到过（老服务端/未装配）：全部 "--" + 提示。
            for block in blocks.values():
                block.set_value("--")
                block.set_suffix("")
            self._dosing_info.setText("--")
            self._dosing_note.setText("")
            self._dosing_note.setToolTip("")
            return
        if not st.online:
            for block in blocks.values():
                block.set_value("--")
                block.set_suffix("")
            self._dosing_info.setText("--")
            note = "离线：从站失联" if not st.text else st.text
            self._dosing_note.setText(note)
            self._dosing_note.setToolTip(note)
            return
        self._dosing_note.setText("")
        self._dosing_note.setToolTip("")
        # [2026-12-15 对外展示统一 L/h] 瞬时/平均按 K24 timeUnit 折算到
        # L/h（分钟档 ×60，小时档原值），后缀固定 " L/h"；累计量（体积
        # L）与参数行不动。
        _flow_mul = 60.0 if st.time_unit == 0 else 1.0
        vol_unit = st.unit_text_or("L")
        blocks["instant"].set_value(
            "%.2f" % (float(st.instant) * _flow_mul)
            if st.instant is not None else "--")
        blocks["instant"].set_suffix(" L/h")
        blocks["avg"].set_value(
            "%.2f" % (float(st.avg) * _flow_mul) if st.avg is not None else "--")
        blocks["avg"].set_suffix(" L/h")
        # 计量值/班累/总累：低 3 位小数口径（寄存器 /1000 ⇒ 3 位小数）。
        for key, value in (("dose", st.dose), ("shift", st.shift),
                           ("total", st.total)):
            blocks[key].set_value(
                "%.3f" % value if value is not None else "--")
            blocks[key].set_suffix(vol_unit)
        # 参数行：单价 /100、系数 /1000 已由服务端换算；脉冲原值；时间戳
        # 本地格式化；单位直接显示文案；时间单位按 0/1 落中文。
        blocks["price"].set_value(
            "%.2f" % st.price if st.price is not None else "--")
        blocks["price"].set_suffix("")
        blocks["unit"].set_value(st.unit_text or "--")
        blocks["unit"].set_suffix("")
        blocks["coefficient"].set_value(
            "%.3f" % st.coefficient if st.coefficient is not None else "--")
        blocks["coefficient"].set_suffix("")
        blocks["pulse"].set_value(
            str(st.pulse) if st.pulse is not None else "--")
        blocks["pulse"].set_suffix("")
        blocks["timestamp"].set_value(st.timestamp_text())
        blocks["timestamp"].set_suffix("")
        blocks["timeunit"].set_value(
            "小时" if st.time_unit == 1 else "分钟")
        blocks["timeunit"].set_suffix("")
        # 设备信息行：产品/硬件/软件（服务端缺发保持 "--"）。
        _info = ("产品 %s · 硬件 %s · 软件 %s"
                 % (st.product or "--", st.hardware or "--",
                    st.software or "--"))
        self._dosing_info.setText(_info)
        self._dosing_info.setToolTip(_info)

    def _request_dosing_snapshot(self):
        """入页拉一次 K24 快照（应答落 model.dosing_flow，与推送同源）。

        [防御式取 bridge/model] 单卡测试壳可能不带 bridge/dosing_flow
        （见 _render_dosing_flow 的同款说明）：缺了就安静跳过，不抛。
        """
        bridge = getattr(self.ctx, "bridge", None)
        st = getattr(self.ctx.model, "dosing_flow", None)
        if bridge is None or st is None:
            return

        def _done(code, dtype, data):
            """快照应答（**网络线程**）：写回 model 后投递 UI 刷新。"""
            from . import bson
            try:
                doc = bson.decode(data) if dtype == proto.DATATYPE_BSON \
                    else {}
            except ValueError:
                return
            if doc.get(proto.KEY_DF_ONLINE) is None \
                    and doc.get(proto.KEY_DF_INSTANT) is None:
                return
            st.apply(doc)
            bridge.run_in_ui(self._render_dosing_flow)

        bridge.request(proto.CMD_DOSING_FLOW_SNAPSHOT, None,
                       on_done=_done, timeout=5.0)

    def on_enter(self):
        """切到本页：拉一次加药流量计快照（不依赖周期推送的首帧时机）。"""
        self._request_dosing_snapshot()

    # ==================================================================
    #                          进水泵控制
    # ==================================================================
    def _request_pump(self, want_on):
        """下发泵开关。

        [逻辑全在服务端] 幂等、门禁、回显确认都由服务端判定；客户端只发
        意图并按应答更新界面（服务端在应答里带了命令之后的回显）。

        [两台泵 2026-12-07] 状态栏文案按**当前选中的泵名**说（加药搅拌泵
        也从这里开关，文案再说"进水泵"就是在撒谎）；单台时名字就是
        "进水泵"，与旧版逐字一致。
        """
        reason = self.ctx.control_blocked_reason()
        if reason:
            self.ctx.set_status("禁止操作：%s" % reason)
            return
        _pname = self._pump_label(self._pump_index)
        self.ctx.set_status("%s → 正在%s…"
                            % (_pname, "启动" if want_on else "停止"))

        def _done(code, dtype, data):
            """泵控制应答（**网络线程**）：碰控件必须投递到 UI 线程。"""
            from . import bson
            try:
                doc = bson.decode(data) if dtype == proto.DATATYPE_BSON else {}
            except ValueError:
                doc = {}
            ok = bool(doc.get("ok"))
            err = doc.get("err", "未知原因")

            def _apply():
                if ok:
                    # 应答里带命令之后的回显，直接落地（不必等下一拍推送）
                    self.ctx.model.pump.apply(doc)
                    self.ctx.set_status("%s：%s"
                                        % (self._pump_label(self._pump_index),
                                           "已启动" if want_on else "已停止"))
                    self._render_pump()
                else:
                    self.ctx.set_status("%s操作失败：%s"
                                        % (self._pump_label(self._pump_index),
                                           err))
            self.ctx.bridge.run_in_ui(_apply)

        def _err(msg):
            self.ctx.bridge.run_in_ui(
                lambda: self.ctx.set_status("%s操作失败：%s"
                                            % (self._pump_label(self._pump_index),
                                               msg)))

        self.ctx.bridge.send_pump_control(self._pump_index, want_on,
                                          on_done=_done, on_error=_err)

    # ==================================================================
    #                            刷新
    # ==================================================================
    def refresh_trend(self):
        """后台趋势采集：不在本页时也继续追点（只喂缓冲，不动界面）。"""
        self._trend_feed()

    def refresh(self):
        self._render_flow()
        self._render_pump()
        # 加药流量计卡（2026-12-03）：从 model.dosing_flow 取最新推送。
        self._render_dosing_flow()
        self._trend_feed()
        self._trend_hint.setText(
            "" if self._trend.is_following()
            else "视口已接管：追点继续、窗口暂停右移")

    def _trend_feed(self):
        """把本拍流量计读数喂给趋势图（单路推送，按 updated_ms 判重追点）。

        [无数据不追] 流量计没有有效快照时不追点：趋势图是"实测曲线"，
        编造平点比缺口更危险。
        [同一拍只追一次] refresh() 200ms 一拍、遥测可能慢于它；按
        updated_ms 判重，同一拍重复喂会把 60 点窗灌满同值重复点。
        [四序列同一拍] 瞬时流量/流速/正反向累积都在同一帧里 ⇒ 共用一次
        节拍闸（stream="flow"），四条曲线同刻各追一点（点不会错位）。
        [按侧择优] 取「优先侧 + 兜底侧」挑中的那一侧快照（model.pick()），
        另一侧的空帧（没装设备）既不顶替读数、也不当成新点喂趋势。
        """
        fm = self.ctx.model.flowmeter.pick()
        if fm is not None:
            fm_ms = int(fm.updated_ms or 0)
            if (fm_ms and fm_ms != self._trend_last_flow_ms
                    and self._trend.accept_sample(fm_ms, "flow")):
                self._trend_last_flow_ms = fm_ms
                for key, value in (("flow", fm.flow), ("speed", fm.speed),
                                   ("fwd", fm.forward_total),
                                   ("rev", fm.reverse_total),
                                   ("prod", fm.produce_total),
                                   ("clean", fm.clean_total)):
                    self._trend.append(key, fm_ms, value)

    def _render_flow(self):
        # [按侧择优] 服务端按两条侧轮流推同一主题；没装流量计的那一侧推的
        # 是 valid=false 的空帧 ⇒ 只留最后一帧时整页恒"无数据"。口径对齐
        # C 端 hsfHomePickFlowMeter（优先 B 侧）。
        st = self.ctx.model.flowmeter.pick()
        if st is None:
            for block in self._flow_blocks.values():
                block.set_value("--")
            self._flow_alarm.setText("--")
            self._flow_alarm.setStyleSheet(
                "QLabel { font-size: 21px; font-weight: bold; color: palette(mid);"
                " background: transparent; }")
            self._flow_note.setText(
                "未收到流量计数据（服务端未装配 / 从站失联）")
            self._flow_note.setVisible(True)
            return
        self._flow_note.setVisible(False)
        self._flow_blocks["flow"].set_value("%.2f" % st.flow)
        self._flow_blocks["flow"].set_suffix(st.flow_unit_text())
        self._flow_blocks["speed"].set_value("%.3f" % st.speed)
        # [累计量 3 位小数 2026-12-02 用户口径] 流量计积算单位已改
        # 0.001m³ ⇒ 正/反累计与产水量/清洗量默认按 3 位显示。
        # [累计小数位 = 客户端本地设置 2026-12-02] 位数取**本机设置**
        # （0~3，缺省 3），每次渲染现读 ⇒ 改了设置下一拍即生效；服务端
        # 不参与（原始浮点照存）。
        _cum_dec = settings.cum_decimals()
        self._flow_blocks["fwd"].set_value("%.*f" % (_cum_dec,
                                                    st.forward_total))
        self._flow_blocks["fwd"].set_suffix(st.total_unit_text())
        self._flow_blocks["rev"].set_value("%.*f" % (_cum_dec,
                                                    st.reverse_total))
        self._flow_blocks["rev"].set_suffix(st.total_unit_text())
        # [产水量/清洗量 2026-12-01] 缺键（老服务端/该侧无数据）⇒ "--"，
        # 不拿 0 冒充（与首页流量计卡同一口径）。
        self._flow_blocks["prod"].set_value(
            "%.*f" % (_cum_dec, float(st.produce_total))
            if st.produce_total is not None else "--")
        self._flow_blocks["prod"].set_suffix(st.total_unit_text())
        self._flow_blocks["clean"].set_value(
            "%.*f" % (_cum_dec, float(st.clean_total))
            if st.clean_total is not None else "--")
        self._flow_blocks["clean"].set_suffix(st.total_unit_text())
        ok = (st.alarms == 0)
        # [报警码直接说中文 2026-11-10] 操作员看不懂 "0x0004"；说明书里写
        # 的是「空管报警」。口径照 C 端 fmAlarmText：文案 + "报警: " 前缀。
        self._flow_alarm.setText("正常" if ok
                                 else "报警: %s" % flow_alarm_text(st.alarms))
        self._flow_alarm.setStyleSheet(
            "QLabel { font-size: 21px; font-weight: bold; color: %s;"
            " background: transparent; }"
            % (theme.CLR_OK if ok else theme.CLR_FAULT))

    def _on_pump_changed(self, index):
        """泵下拉改选：切控制目标并按新泵重铺状态（程序化回显不走这）。"""
        if index < 0:
            return
        self._pump_index = int(index)
        self.ctx.set_status("已选泵：%s" % self._pump_label(self._pump_index))
        self._render_pump()

    def _pump_count(self):
        """model 里已见过的泵台数（0 = 一帧未收）。"""
        return int(getattr(self.ctx.model.pump, "count", 0) or 0)

    def _pump_label(self, index):
        """第 index 台泵的显示名（服务端没给时按「泵 N」兜底）。"""
        st = self.ctx.model.pump
        name = st.name_of(index) if st.count else ""
        return str(name) if name else "泵 %d" % (index + 1)

    def _sync_pump_combo(self):
        """按 model.pump.count 重建泵下拉（count>=2 才出现）。

        [单台不出现] 老服务端只有 1 台 → 界面与旧版逐位一致（没有选择
        的余地就不给选择）；两台 → 列出服务端下发的名字，加药搅拌泵
        也能从这里开关。名字后到时更新文本、保持选中项。
        """
        count = self._pump_count()
        if count < 2:
            self.pump_combo.blockSignals(True)
            self.pump_combo.clear()
            self.pump_combo.blockSignals(False)
            self.pump_combo.setVisible(False)
            self._pump_index = min(max(0, self._pump_index), max(count - 1, 0))
            return
        if self.pump_combo.count() == count:
            for i in range(count):
                self.pump_combo.setItemText(i, self._pump_label(i))
            return
        self.pump_combo.blockSignals(True)
        self.pump_combo.clear()
        for i in range(count):
            self.pump_combo.addItem(self._pump_label(i))
        self.pump_combo.blockSignals(False)
        self.pump_combo.setCurrentIndex(min(self._pump_index, count - 1))
        self.pump_combo.setVisible(True)

    def _render_pump(self):
        st = self.ctx.model.pump
        reason = self.ctx.control_blocked_reason()
        has = st.count > 0
        self._sync_pump_combo()
        pi = self._pump_index
        # [卡标题 2026-12-08 用户「下拉有两个泵可选，卡片名字是不是也
        # 要修改下」] 两台起改中性名「水泵」：下拉可切到加药搅拌泵，
        # 标题再写死某台名就在撒谎（各泵名已列在下拉里）；单台保持
        # 服务端下发的泵名（旧版逐字一致，G2 断言锁的就是这个）。
        # 同值 setText 不触发重绘，不会引起整排抖动。
        _title = "水泵" if st.count >= 2 else (st.name_of(0) or "")
        if _title and self._pump_card.title_label is not None:
            self._pump_card.title_label.setText(_title)
        if not has or not st.is_fresh() or pi >= st.count:
            self._pump_state.setText("--")
            self._pump_state.setStyleSheet(
                "QLabel { font-size: 21px; font-weight: bold; color: palette(mid);"
                " background: transparent; }")
            self.btn_pump_on.setEnabled(False)
            self.btn_pump_off.setEnabled(False)
            return
        on = st.is_on(pi)
        ready = st.is_ready(pi)
        if not ready:
            self._pump_state.setText("未就绪")
            color = "#9E9E9E"
        elif on:
            self._pump_state.setText("运行（输出已开）")
            color = theme.CLR_OK
        else:
            self._pump_state.setText("停止（输出已关）")
            color = "#37474F"
        self._pump_state.setStyleSheet(
            "QLabel { font-size: 21px; font-weight: bold; color: %s;"
            " background: transparent; }" % color)

        can = ready and not reason
        self.btn_pump_on.setEnabled(can)
        self.btn_pump_off.setEnabled(can)
        # 已是该状态的那一侧置灰（服务端也幂等，但界面不该给可点的假象）
        if can:
            if on:
                self.btn_pump_on.setEnabled(False)
            else:
                self.btn_pump_off.setEnabled(False)
