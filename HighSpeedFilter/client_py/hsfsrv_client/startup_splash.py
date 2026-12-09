# -*- coding: utf-8 -*-
"""启动品牌页（2026-12-07 用户口径「加载时显示进度，结束自己消失；
不要触发系统任务栏」）。

[静态化原因（2026-12-08 200x35 带框残影，用户拍板）] 板端截图实锤：启动
1~3 秒有个 200x35、带 xfwm4 标题栏「HsfClientPy ▲ _ □ ×」的小窗盖在
logo 下半部（内容与大 logo 相同），且 logo 动画卡住。xwininfo 抓到
WM_CLASS=HsfClientPy、_NET_WM_WINDOW_TYPE=NORMAL、_NET_WM_PID=客户端
PID、200x35+540+394、IsUnMapped 的窗反复 create/destroy。此前逐项试过
置顶 flags / map 前预设全屏 / tooltip 禁用 / 屏保代码层禁用 / splash
整体禁用（--auto 下 200x35 仍在！）/ 透明度特效删除 / 不建原生祖先
——全部无效。用户拍板改为**静态品牌页**：本模块不再有任何图形特效、
不再有任何贴图 QLabel、不再有任何动画定时器（原帧率/呼吸/缩放/透明度/
流光帧常量与状态全套作废），logo 改在 paintEvent 里自绘——画在窗口
**自己的 surface** 上，不产生任何子原生窗。

[形态] ``parent=win`` 的普通子 QWidget 覆盖层（照 screensaver.py 的
ScreenSaverOverlay 套路）——子控件不参与窗口管理器的 map，任务栏永远
只有主窗一条记录；独立顶层窗在板端 xfwm4 上会被补装饰/抬面板（AGENTS
铁律：不要新建顶层 QWindow）。

[视觉] 底色整片白（screensaver.BG_COLOR 口径）；logo 用
``assets/screensaver_logo.png``（screensaver.logo_path() 同一事实源）；
布局：logo 居中靠上 → APP_TITLE（深色字）→ 进度条 → 阶段文案（深灰）。
logo 由 paintEvent 按「上 stretch 2 : 下 stretch 3」重心一次 drawPixmap，
只在 show_splash 首次加载缓存一次（self._logo_pm），不逐帧加载。

[进度] 150ms QTimer 轮询宿主预热状态：预热是「一拍一页」（1.5s），进度
按**已耗步数**算而不是队列瞬时值（瞬时值在 1.5s 窗口里恒定，观感是
"卡住"）；total = PREWARM_ORDER + 页 0（随窗构造即建）；预热禁用（离屏/
HSF_PREWARM_PAGES=0）视为完成，不停在 0%；文案轮换「正在准备界面 x/N」。

[收条件] ``finish_ready()`` = 预热完成 且 登录落定
（``note_login_settled()`` 由 __main__ 接线方在登录 code==0 时标记）。
收条件未齐且 3 秒进度没动 → 「即将完成…」+ busy 进度条（range(0,0)
无限滚动，临时态，一有推进即恢复分段）。收到 finish_ready 后**延迟隐藏**
（QTimer.singleShot(0, splash.stop)）——最后一帧（100%）先进渲染再消失，
避免"到 100% 与消失同帧"的闪变。

[headless 绕开] --auto/--offline/--shot/--seconds 不创建本弹窗（__main__.py
现算 headless）——--shot 截图要纯净，CI 不需要启动观感。
"""

import os

from PyQt5.QtCore import QEvent, Qt, QTimer
from PyQt5.QtGui import QColor, QPainter, QPixmap
from PyQt5.QtWidgets import (QLabel, QProgressBar, QSizePolicy,
                             QVBoxLayout, QWidget)

try:
    from . import theme
except ImportError:                                       # pragma: no cover
    theme = None

try:
    from . import screensaver as _ss
except ImportError:                                       # pragma: no cover
    _ss = None

if _ss is not None:
    LOGO_FILE = _ss.LOGO_FILE             # 屏保同一事实源（路径基准）
    BG_COLOR = _ss.BG_COLOR               # 屏保同款白底
else:                                                     # pragma: no cover
    # screensaver.py 缺失时的兜底值（与 screensaver.py 当前值逐字同步）。
    LOGO_FILE = "screensaver_logo.png"
    BG_COLOR = QColor(255, 255, 255)

#: 进度轮询周期（毫秒）：进度条步进 + 文案轮换 + 3s 无推进判定的粒度。
POLL_MS = 150

#: 完成判定前"无推进"多久切 busy（毫秒）。预热步长 1.5s → 3s = 连续两个
#: 预热拍没动静才算"卡住感"要兜。
STALL_MS = 3000

#: [收口 2026-12-09 用户「所有界面都在启动画面加载完」] 登录落定后
#: 由 __main__ 同步建完**全部**页才收 splash，进度条逐页推进；不再
#: 提前收口——进主界面后切页零构建。

#: [静态版 2026-12-09 用户拍板] logo 静态一次 blit，无定时器/动画——
#: 避免与 200x35 残影复核风险沾边（真凶是 WrapRow 无 parent，已根修）。

#: logo 显示宽（px）：弹窗里 logo 是「居中靠上」的一行，不能吃满覆盖层；
#: 480 ≈ 原生量级（655×659 位图）。一次平滑缩放定尺寸后 paintEvent 只
#: blit，不重采样。
LOGO_BASE_W = 480


def logo_path():
    """logo 位图绝对路径（**复用 screensaver.logo_path()** 同一事实源；
    screensaver 不可用时退回包目录 assets/<LOGO_FILE> 同基准）。"""
    if _ss is not None:
        return _ss.logo_path()
    return os.path.join(os.path.dirname(os.path.abspath(__file__)),
                        "assets", LOGO_FILE)                # pragma: no cover


class StartupSplash(QWidget):
    """主窗中央启动品牌页：paintEvent 自绘 logo + APP_TITLE + 进度条
    + 阶段文案（静态，无任何动画）。

    [用法] ``__main__.py`` 在 win.show() 之后::

        splash = StartupSplash(win)
        splash.set_stage("正在连接服务端…")
        splash.show_splash(); splash.raise_(); app.processEvents()
        ...  # 登录等阻塞段期间 splash 已是可见首帧
        if code == 0:
            splash.note_login_settled()   # 登录落定
        # 之后事件循环里 _poll 在 finish_ready() 时延迟 stop()

    [登录窗路径] _prompt_login 弹的是独立顶层 QDialog（永远盖过主窗
    子控件）→ 接线方在弹窗前先 splash.stop()，观感上不让登录窗
    "浮在 splash 上"。
    """

    def __init__(self, win):
        QWidget.__init__(self, win)
        self._host = win
        self._finished = False
        self._login_settled = False
        self._active = False
        # 进度状态（_poll 维护；stall 判定用它）
        self._last_progress = -1
        self._last_change_ms = 0.0
        self._busy = False
        self._stage_text = ""
        # logo 位图缓存：show_splash 首次可见时加载一次（None=未尝试），
        # paintEvent 只 drawPixmap（blit 级），不逐帧解码。
        self._logo_pm = None

        # ---- 覆盖层三件套（照 screensaver.ScreenSaverOverlay）----
        self.setAutoFillBackground(True)
        pal = self.palette()
        pal.setColor(self.backgroundRole(), BG_COLOR)
        self.setPalette(pal)
        self.setFocusPolicy(Qt.NoFocus)

        # ---- 中央内容（logo 占位 → 标题 → 进度条 → 阶段）----
        # [logo 区] 透明占位 QWidget 占住 logo 显示尺寸（不设 pixmap、
        # 不是 native 窗），位图由 paintEvent 按占位区位置画——从根上
        # 杜绝 200x35 带框残影那类子窗提升。
        root = QVBoxLayout(self)
        root.setContentsMargins(24, 24, 24, 24)
        # 「居中靠上」：上弹性 2 : 下弹性 3（弹窗下面还有进度信息，重心
        # 略上移；屏保本体是正居中）。
        root.addStretch(2)

        self._logo_slot = QWidget(self)
        self._logo_slot.setStyleSheet("QWidget { background: transparent; }")
        self._logo_slot.setFocusPolicy(Qt.NoFocus)
        pm = self._load_logo_pixmap()
        if pm is not None:
            self._logo_slot.setFixedSize(pm.width(), pm.height())
        else:                                             # pragma: no cover
            # logo 缺文件：占位仍保留同一量级空位（布局重心不塌），
            # paintEvent 对 None 不画——观感增强不阻断启动。
            self._logo_slot.setFixedSize(LOGO_BASE_W, LOGO_BASE_W)
        root.addWidget(self._logo_slot, 0, Qt.AlignHCenter)

        self._title = QLabel(self)
        self._title.setAlignment(Qt.AlignHCenter | Qt.AlignVCenter)
        self._title.setStyleSheet(
            "QLabel { background: transparent; color: #1A1A1A; "
            "font-size: %dpx; font-weight: bold; padding: 6px 0 14px 0; }"
            % (theme.font_px(20) if theme is not None else 23))
        try:
            self._title.setText(theme.APP_TITLE)
        except Exception:                                 # noqa: BLE001
            self._title.setText("")
        root.addWidget(self._title)

        # 进度条：宽 520 / 高 34 / 条内文字 20px（theme 缩放联动，2026-12-08
        # 用户口径「进度条还可以再大点」，保留现状）。splash 不在 MainWindow
        # stack 子树 → 继承不到大 QSS，样式渲染到自身（_progress_qss）。
        self._bar = QProgressBar(self)
        self._bar.setRange(0, 100)
        self._bar.setValue(0)
        _bar_font_px = theme.font_px(20) if theme is not None else 22
        self._bar.setFixedWidth(520)
        self._bar.setFixedHeight(34)
        self._bar.setStyleSheet(_progress_qss(font_px=_bar_font_px))
        self._bar.setSizePolicy(QSizePolicy.Fixed, QSizePolicy.Fixed)
        self._bar.setAlignment(Qt.AlignCenter)
        root.addWidget(self._bar, 0, Qt.AlignHCenter)

        self._stage = QLabel(self)
        self._stage.setAlignment(Qt.AlignHCenter | Qt.AlignVCenter)
        self._stage.setStyleSheet(
            "QLabel { background: transparent; color: #5A6572; "
            "font-size: %dpx; padding-top: 8px; }"
            % (theme.font_px(13) if theme is not None else 15))
        root.addWidget(self._stage)

        root.addStretch(3)

        # ---- 轮询定时器（150ms；只在 active 时跑）----
        self._timer = QTimer(self)
        self._timer.setInterval(POLL_MS)
        self._timer.timeout.connect(self._poll)

        # ---- 宿主 resize 跟随（照 _FullscreenPlayer/ScreenSaver 套路）----
        if win is not None:
            win.installEventFilter(self)

        self._resize_to_host()

    def _load_logo_pixmap(self):
        """加载屏保 logo 并按 LOGO_BASE_W 定显示尺寸（只解码文件一次）。

        失败返回 None（logo 缺文件静默留空，paintEvent 对 None 不画）。
        """
        if self._logo_pm is None:
            try:
                pm = QPixmap(logo_path())
                if pm.isNull():
                    return None
                ratio = LOGO_BASE_W / float(pm.width())
                self._logo_pm = pm.scaled(
                    max(1, int(pm.width() * ratio)),
                    max(1, int(pm.height() * ratio)),
                    Qt.KeepAspectRatio,
                    Qt.SmoothTransformation)
            except Exception:                             # noqa: BLE001
                self._logo_pm = None
                return None
        return self._logo_pm

    # ---- 公共 API ----
    def _repaint(self):
        """静态 logo 无需重绘循环；保留给外部显式刷新用。"""
        self.update()

    def show_splash(self):
        """显示品牌页（幂等）：铺满 + 置顶 + 首次加载 logo + 开轮询。"""
        if self._active:
            return
        self._active = True
        self._finished = False
        self._resize_to_host()
        self.show()
        self.raise_()
        self._load_logo_pixmap()          # 位图只在此处加载一次（缓存复用）
        self._poll()                        # 立刻推一帧进度（不等 150ms）
        self._timer.start()
        # [静态版 2026-12-09 用户拍板] 不跑呼吸动画（避免定时器/重绘引发
        # 200x35 残影复核风险），logo 静态一次 blit。

    def stop(self):
        """停止并隐藏（幂等）：轮询停、busy 复位、品牌页隐藏。

        _logo_pm 保留（重 show 复用不重新解码）；QTimer 是 self 子件，
        stop 只停不删，无泄漏（K 切页泄漏门会扫活跃 QTimer）。
        """
        self._timer.stop()
        self._active = False
        self._busy = False
        # 留 _finished=True：接线方收口后不希望下一拍又被拉起
        # （show_splash 会复位它，重复 show 是新会话语义）。
        self._finished = True
        self._set_bar_busy(False)
        self.hide()

    def is_active(self):
        return self._active

    def set_stage(self, text):
        """设置阶段文案（登录段「正在连接服务端…」等）。"""
        self._stage_text = str(text or "")
        self._stage.setText(self._stage_text)

    def note_building(self, page_name):
        """宿主即将**同步**构建某页（事件循环即将阻塞数秒）——先把
        反馈打上屏，再由宿主 processEvents 强制重绘。

        [为什么需要 2026-12-09 用户「3/19 一整页加载完才动进度条」]
        远端设置页等大页 _build_page 是秒级同步阻塞：期间 150ms 轮询
        一次都不跑，**3 秒无变化兜底也在 _poll 里**——同样跑不了 ⇒
        进度条/文案整页加载期间完全冻结，建完才跳格。由宿主在建页
        前调用本方法：值先推到「正在做这步」的整格 + busy 滚动外观
        + 带页名的阶段文案；建页结束 poll 恢复后既有逻辑接手
        （清 busy / 文案轮换回 x/N）。
        """
        # [二次收口 2026-12-09 用户「进度条咋搞了两个，一会儿高一会儿低」]
        # 进度条的**唯一值源是 _poll**（单调推进）：这里不再写条值/不再切
        # busy——首版推半格+busy，poll 恢复后按自己口径整格回写、最后页
        # 又被 total-1 夹回 ⇒ 条值来回跳；busy 滚动块与值条交替 ⇒ 观感
        # 「两个进度条」。只刷新页名文案（宿主随后 processEvents 上屏）。
        name = str(page_name or "")
        if name:
            self._stage.setText("正在构建：%s" % name)

    def note_login_settled(self):
        """标记「登录落定」（_run_initial_login code==0 后由接线方调用）。

        同时复位阶段文案闸（_stage_text）：登录前接线方设的
        「正在连接服务端…」使命已完成，此后 150ms 轮询恢复
        「正在准备界面 x/N」轮换，直到预热完成收弹窗。
        """
        self._login_settled = True
        self._stage_text = ""

    def set_prewarm_total(self, total):
        """同步预热开始时设总步数（建页数）。进度条 range 重置到 0..total。

        同步预热期间停掉 150ms 轮询——进度由 set_progress 单调推，不让
        _poll 的「已耗步数」口径覆盖造成倒走/双进度条。
        """
        self._timer.stop()
        self._prewarm_total_override = max(1, int(total))
        self._prewarm_total_count = self._prewarm_total_override
        self._last_progress = -1
        self._bar.setRange(0, self._prewarm_total_override
                           * self.SUBSTEPS_PER_PAGE)
        self._bar.setValue(0)

    #: 每页占进度条多少小格：range = total * SUBSTEPS_PER_PAGE。重页（远端
    #: 设置 ~14.6s）的页内细分靠这些小格推进，避免条停在 100% 干等。
    SUBSTEPS_PER_PAGE = 100

    def set_progress(self, value, total, stage=None):
        """同步预热逐页推进：value/total + 可选阶段文案（单调，不回退）。

        进度条 range 放大到 total*SUBSTEPS_PER_PAGE：每页占 100 小格，
        页内细分（set_substage）在当前页区间里继续推条。注意最后一页
        （value==total）也只推到 (total-1)*100+页内格，真正 100% 留到
        _finish_prewarm_sync 收尾 set_progress(total, total) 才给。
        """
        t = max(1, int(total))
        v = max(0, min(t, int(value)))
        self._prewarm_total_count = t
        self._bar.setRange(0, t * self.SUBSTEPS_PER_PAGE)
        self._bar.setValue(v * self.SUBSTEPS_PER_PAGE)
        self._last_progress = v * self.SUBSTEPS_PER_PAGE
        if stage:
            self._stage.setText("正在构建：%s" % stage)
        else:
            self._stage.setText("正在准备界面 %d/%d" % (v, t))

    def set_substage(self, label, substep=0, subtotal=0):
        """页内细分阶段：推进度条小格 + 刷文案 + processEvents 上屏。

        用户 2026-12-09「进度直接到100等很久、内部没细分」：根因是
        (a) 最后一页构造前条已到 100%；(b) 构造期同步占满 UI 线程，
        文案改了没 processEvents 上屏。这里在每段之间既推进小格又强制
        事件循环，让用户在启动画面看到条持续走 + 段名持续变。
        """
        name = str(label or "").strip()
        t = getattr(self, "_prewarm_total_count", 0)
        if t > 0 and subtotal > 0:
            # 当前页 = _last_progress 所在页（向下取整到整页）
            page = self._last_progress // self.SUBSTEPS_PER_PAGE
            # 分母 +1：最后一段也不顶满（留最后一点给收尾的 100%），
            # 避免最重的 TOC 段（~6.6s）显示 100% 干等。
            frac = max(0.0, min(1.0,
                                float(substep) / float(subtotal + 1)))
            val = int(page * self.SUBSTEPS_PER_PAGE
                      + frac * self.SUBSTEPS_PER_PAGE)
            self._bar.setValue(val)
            self._last_progress = val
        if name:
            self._stage.setText("正在构建：%s" % name)
        # 构造期同步占满 UI 线程 ⇒ 必须强制泵事件，段名/条值才能上屏。
        try:
            from PyQt5.QtWidgets import QApplication as _QA
            _QA.processEvents()
        except Exception:                             # noqa: BLE001
            pass

    def prewarm_total(self):
        """总步数：PREWARM_ORDER 全部 + 页 0 主界面（随窗构造即建）。"""
        return len(self._host_prewarm_order()) + 1

    def finish_ready(self):
        """收条件（与）：预热完成 且 登录落定。

        预热完成三种都算：队列已清空（正常跑完）、预热定时器不在跑
        （从未启动/已停）、预热被禁用（离屏缺省/HSF_PREWARM_PAGES=0）
        ——禁用视为完成，直接可收。
        """
        if not self._login_settled:
            return False
        if self._prewarm_done():
            return True
        return False

    # ---- 绘制：logo 由 paintEvent 自绘（静态一次 blit）----
    def paintEvent(self, event):
        """把 logo 画在覆盖层自己的 surface 上（一次 drawPixmap）。

        位置 = _logo_slot 占位区矩形内居中（占位尺寸即位图尺寸，实际
        1:1 blit，无重采样）。只画位图，不建任何子原生窗——200x35 带
        框残影的根治点。
        """
        QWidget.paintEvent(self, event)
        pm = self._load_logo_pixmap()
        if pm is None:
            return
        slot = self._logo_slot.geometry()
        x = slot.x() + (slot.width() - pm.width()) // 2
        y = slot.y() + (slot.height() - pm.height()) // 2
        painter = QPainter(self)
        painter.drawPixmap(x, y, pm)
        painter.end()

    # ---- 事件：跟随宿主 resize ----
    def eventFilter(self, obj, event):
        if obj is self._host and event.type() == QEvent.Resize:
            self._resize_to_host()
        return QWidget.eventFilter(self, obj, event)

    def resizeEvent(self, event):
        """宿主/自身尺寸变化后重排一次 logo（跟随宿主，update 一次）。"""
        QWidget.resizeEvent(self, event)
        self.update()

    # ---- 内部 ----
    def _resize_to_host(self):
        if self._host is not None:
            self.setGeometry(self._host.rect())
        else:                                             # pragma: no cover
            self.setGeometry(0, 0, self.width(), self.height())

    def _host_prewarm_order(self):
        """宿主的预热清单（getattr 兜底：宿主没有预热机制时不崩）。"""
        order = getattr(self._host, "PREWARM_ORDER", ())
        return tuple(order)

    def _prewarm_done(self):
        """预热是否已完成（queue 空 / timer 不活跃 / 禁用）。"""
        win = self._host
        if win is None:
            return True
        # 禁用：MainWindow._prewarm_enabled 是静态方法，环境变量/离屏
        # 平台都会落到 False；getattr 兜底（无该方法=无预热机制=完成）。
        try:
            fn = getattr(win, "_prewarm_enabled", None)
            if fn is not None and not fn():
                return True
        except Exception:                                 # noqa: BLE001
            pass
        queue = getattr(win, "_prewarm_queue", None)
        if queue is None:
            return True
        timer = getattr(win, "_prewarm_timer", None)
        timer_on = bool(timer is not None and timer.isActive())
        # 队列空 = 跑完（或从未开始）；定时器停 = 不再有预热步要付。
        return (len(queue) == 0) and not timer_on

    def _prewarm_done_count(self):
        """已完成的预热步数（含页 0 主界面那一步）。"""
        win = self._host
        order = self._host_prewarm_order()
        queue = getattr(win, "_prewarm_queue", None) if win else None
        remaining = len(queue) if queue is not None else 0
        return len(order) - remaining

    def _poll(self):
        """150ms 一拍：推进进度条 + 轮换文案 + 卡住兜底 + 收条件。"""
        if not self._active or self._finished:
            return

        total = self.prewarm_total()
        done = self._prewarm_done_count()
        # [每步 1.5s 走一格] 按已耗步数算：page0(随窗建) + 已清空的队列项。
        # [禁用/无队列] queue 为空 → done == len(order) → 且 _prewarm_done()
        # 判"完成"→ 直接拉满，不停在 0%（离屏 CI 观感是死表）。
        if self._prewarm_done():
            progress = total
        else:
            # 未完成时停在"已完成步 + 1"（正在做的这一步也计 1 格），
            # 不超过 total - 1：最后一格留给完成判定那一拍。
            progress = min(total - 1, max(0, done + 1))
        now_ms = _monotonic_ms()
        if progress != self._last_progress:
            self._last_progress = progress
            self._last_change_ms = now_ms
            if self._busy:
                self._set_bar_busy(False)
                self._busy = False
            self._bar.setRange(0, total)
            self._bar.setValue(progress)
            # [接线方先设的阶段文案不抢] main() 在 show_splash 前设了
            # 「正在连接服务端…」（登录阻塞段要看到的是这句）→ 只在
            # "当前是进度轮换文案或空"时才覆写成 x/N；登录落定后
            # note_login_settled 复位 _stage_text，后续拍自然轮换。
            if not self._stage_text:
                self._stage.setText("正在准备界面 %d/%d" % (progress, total))
        elif (now_ms - self._last_change_ms) >= STALL_MS \
                and self._last_change_ms > 0.0:
            # [3 秒无变化兜底] 收条件未齐且进度不动 → busy 模式防卡住感。
            if not self._busy:
                # [去 busy 视觉 2026-12-09 用户「还是有第二个进度条，
                # 出现一瞬间，进度倒走一下」] 原来这里切 range(0,0)
                # 无限滚动：条被**清空**出滚动块——从半格/满格切过去
                # 观感就是「第二个进度条 + 进度倒走」（登录阻塞段 3s+
                # 必触发）。条保持值模式恒单调，只换文案提示仍在进行。
                self._busy = True
                self._stage.setText(self._stage_text or "即将完成…")

        # ---- 收条件齐 → 延迟隐藏（最后一帧先进渲染再消失）----
        if self.finish_ready():
            self._finished = True
            self._timer.stop()
            self._set_bar_busy(False)
            self._busy = False
            self._bar.setRange(0, self.prewarm_total())
            self._bar.setValue(self.prewarm_total())
            if not self._stage_text:
                self._stage.setText("正在准备界面 %d/%d"
                                    % (self.prewarm_total(),
                                       self.prewarm_total()))
            QTimer.singleShot(0, self.stop)

    def _set_bar_busy(self, on):
        """进度条 busy（无限滚动）模式切换：Qt 约定 range(0,0)。"""
        if on:
            self._bar.setRange(0, 0)
        else:
            self._bar.setRange(0, 100)


def _monotonic_ms():
    """单调时钟毫秒（进度 stall 判定用的小工具）。"""
    import time as _time
    return _time.monotonic() * 1000.0


def _progress_qss(font_px=16):
    """进度条样式（白底适配：槽白 + 深灰描边 + 主题主色 chunk）。

    splash 不在 MainWindow stack 子树 → 继承不到大 QSS 的 QProgressBar
    规则，这里把同一条规则渲染到自身（取当前主题令牌，换主题口径一致）。
    """
    if theme is None:                                     # pragma: no cover
        return ""
    try:
        return """
QProgressBar {
    background-color: %(white)s;
    border: 1px solid %(border_soft)s;
    border-radius: %(radius_ctrl)dpx;
    text-align: center;
    color: %(text)s;
    font-size: %(font_px)dpx;
    font-weight: bold;
    min-height: %(min_h)dpx;
}
QProgressBar::chunk {
    background-color: %(accent_fill)s;
    border-radius: 3px;
}
QProgressBar:disabled {
    background-color: %(disabled_bg)s;
    border: 1px solid %(border_soft)s;
}
""" % {"white": theme._tok("white"), "border_soft": theme._tok("border_soft"),
       "radius_ctrl": theme.RADIUS_CTRL,
       "accent_fill": theme._tok("accent_fill"),
       "disabled_bg": theme._tok("disabled_bg"),
       "text": theme._tok("text"),
       "font_px": int(font_px), "min_h": int(font_px) + 12}
    except Exception:                                     # noqa: BLE001
        return ""
