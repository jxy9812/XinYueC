# -*- coding: utf-8 -*-
"""主窗：三段式 chrome + 页面堆栈 + 切页/订阅协调。

[C 端对应] HsfUi.c —— 装配标题栏/堆栈/状态栏，维护页序与订阅联动。

[订阅联动] 切页时把订阅集合收敛成「本页需要的主题」：
  只订阅当前页要显示的东西。这样 16 个页面不会同时把 5 个主题全订上，
  链路流量只与「当前页」有关（C 端同款策略：切页才订阅、隐藏即退订）。
"""

from PyQt5.QtCore import Qt, QTimer, pyqtSignal
from PyQt5.QtWidgets import (QApplication, QMainWindow, QMessageBox,
                             QStackedWidget, QWidget)

from . import pages_registry as reg
from . import permissions, proto, theme
from .page_base import DataTable, PageContext
from .pages_camera import CameraPage
from .pages_monitor import (AnalogPage, DigitalPage, FlowPage, VfdPage,
                            WaterPage)
from .pages_valve import ValvePage
from .pages_other import (AlarmPage, HistoryPage, HomePage, LocalSettingsPage,
                          LogPage, MainMenuPage, NetworkPage,
                          RemoteSettingsAccountPage, RemoteSettingsCollectPage,
                          RemoteSettingsDevicePage, RemoteSettingsPage,
                          RemoteSettingsProtectPage,
                          RemoteSettingsRunPage, RemoteSettingsStoragePage,
                          SubMenuPage)
from .pages_web import WebSettingsPage
from .widgets import ChromeFrame, NavPanel


def _is_x11_platform():
    """是否 X11 平台（电源确认弹窗据此加 X11BypassWindowManagerHint）。"""
    app = QApplication.instance()
    if app is None:
        return False
    try:
        return str(app.platformName()).lower().startswith("xcb")
    except Exception:                                  # noqa: BLE001
        return False


def _build_page(page_index, ctx):
    """页索引 → 页面实例（与 C 端 kHsfBuilders 表同序）。"""
    if page_index == reg.PAGE_HOME:
        return HomePage(ctx)
    if page_index == reg.PAGE_MENU:
        return MainMenuPage(ctx)
    if page_index in reg.SUBMENU_ENTRIES:
        title = reg.page_name(page_index)
        return SubMenuPage(ctx, title, reg.SUBMENU_ENTRIES[page_index])
    if page_index == reg.PAGE_MONITOR_DIGITAL:
        return DigitalPage(ctx)
    if page_index == reg.PAGE_MONITOR_ANALOG:
        return AnalogPage(ctx)
    if page_index == reg.PAGE_MONITOR_VFD:
        return VfdPage(ctx)
    # [2026-11-22 水质/流量拆分] 页 6 = 水质（浊度×2），页 18 = 流量
    # （流量计 + 进水泵 + 流量趋势）。页号追加末尾、不重排既有页。
    if page_index == reg.PAGE_MONITOR_WATER:
        return WaterPage(ctx)
    if page_index == reg.PAGE_MONITOR_FLOW:
        return FlowPage(ctx)
    if page_index == reg.PAGE_MONITOR_VALVE:
        return ValvePage(ctx)
    # [2026-11-19] 相机页（设备组下；页号 17，追加末尾）。
    if page_index == reg.PAGE_MONITOR_CAMERA:
        return CameraPage(ctx)
    if page_index == reg.PAGE_DATA_HISTORY:
        return HistoryPage(ctx)
    if page_index == reg.PAGE_DATA_LOG:
        return LogPage(ctx)
    if page_index == reg.PAGE_DATA_ALARM:
        return AlarmPage(ctx)
    if page_index == reg.PAGE_SETTINGS_LOCAL:
        return LocalSettingsPage(ctx)
    # [2026-12-10 远端设置拆 6 页] 页 14 改为「选择子项」菜单页（与
    # PAGE_SETTINGS_MENU(12) 同款 SubMenuPage，由上面 SUBMENU_ENTRIES 的
    # 通用分支建）；6 个拆出来的子页在 19~24 各自建。
    # [注意分支顺序] 14 已在 SUBMENU_ENTRIES 里 ⇒ 那条通用分支先命中，
    # 这里**不能再**返回 RemoteSettingsPage(ctx)（整页 12 张卡）。
    if page_index == reg.PAGE_SETTINGS_REMOTE_RUN:
        return RemoteSettingsRunPage(ctx)
    if page_index == reg.PAGE_SETTINGS_REMOTE_COLLECT:
        return RemoteSettingsCollectPage(ctx)
    if page_index == reg.PAGE_SETTINGS_REMOTE_PROTECT:
        return RemoteSettingsProtectPage(ctx)
    if page_index == reg.PAGE_SETTINGS_REMOTE_DEVICE:
        return RemoteSettingsDevicePage(ctx)
    if page_index == reg.PAGE_SETTINGS_REMOTE_STORAGE:
        return RemoteSettingsStoragePage(ctx)
    if page_index == reg.PAGE_SETTINGS_REMOTE_ACCOUNT:
        return RemoteSettingsAccountPage(ctx)
    if page_index == reg.PAGE_SETTINGS_NETWORK:
        return NetworkPage(ctx)
    # [2026-11-16] 网页服务独立页（仅 Python 客户端；C 端无此页）。
    if page_index == reg.PAGE_SETTINGS_WEB:
        return WebSettingsPage(ctx)
    # [2026-11-13 三页合并] 悬浮窗设置(16) / 窗口设置(17) 的内容已并入
    # 本地设置页(13)，两页号从注册表删除 ⇒ 建页表里不再有它们。
    # 兜底：不该有未知页，但绝不抛异常把界面搞崩。
    return SubMenuPage(ctx, reg.page_name(page_index), [])


class MainWindow(QMainWindow):
    """主窗。"""

    #: 账户菜单动作（MainWindow 只发信号，实际"断开/重弹登录窗"由
    #: __main__ 的统一登录状态机执行——进程不退出，绝不走 _teardown）。
    switchUserRequested = pyqtSignal()
    logoutRequested = pyqtSignal()

    #: **全局常驻订阅**的主题（不管当前在哪一页都要）。
    #:
    #: [实锅] 顶栏的温湿度/设备健康是 chrome，任何页面都要显示。
    #: 早先切页时把订阅集合收敛成 "只本页需要的主题"，数字量页不订阅
    #: 温湿度 ⇒ 顶栏温湿度立刻变成 `--`（用户一眼看出来不对劲）。
    #: 故这两类必须无条件常驻订阅。
    GLOBAL_TOPICS = (
        proto.TOPIC_TEMPHUM_STATUS,
        proto.TOPIC_DEVICE_HEALTH,
    )

    #: **后台持续采集的趋势页**（2026-11-24 用户「不在这个界面的时候不要
    #: 暂停数据采集」）。
    #:
    #: [为什么] 切页时订阅收敛成「只本页需要的主题」，且刷新也只刷当前页
    #: ⇒ 离开搅拌泵/水质/流量页后，它们的趋势图不再收点，切回来曲线从
    #: 空白重新开始（看起来像"离开就暂停采集"）。这三页的遥测主题改为常驻
    #: 订阅，并每拍调用页面的 `refresh_trend()`（只喂趋势缓冲，不动界面）。
    #: 页面尚未预热建好时跳过（建好后的下一拍自动接上）。
    TREND_PAGE_IDS = (5, 6, 18)

    #: 趋势页需要的遥测主题（VFD 状态 / 浊度 / 流量计）——常驻上游订阅。
    TREND_TOPICS = (
        proto.TOPIC_VFD_STATUS,
        proto.TOPIC_TURBIDITY_STATUS,
        proto.TOPIC_FLOWMETER_STATUS,
    )

    def __init__(self, bridge):
        QMainWindow.__init__(self)
        self.bridge = bridge
        # [固定产品名 2026-11-12 用户定案] 标题栏居中文字不再随页面变
        # （原来显示页名「主界面/数字量/…」）；窗口标题同步用同一串。
        self.setWindowTitle(theme.APP_TITLE)
        self.resize(theme.WIN_DEFAULT_W, theme.WIN_DEFAULT_H)

        # [2026-12-10 远端设置拆 6 页] 左侧导航只渲染**可见**节点：
        # 6 个远端子页不显示（层级不对——它们会与网络设置/Web 设置并排）；
        # 进入路径唯一：设置 → 远端设置 → 六个大卡。全量 NAV_TREE 仍供
        # menu_page_for/category_of/面包屑使用。
        self.chrome = ChromeFrame(theme.APP_TITLE, reg.nav_tree_visible())
        self.setCentralWidget(self.chrome)
        # [大 QSS 挂"页面"而不是整窗/QApplication] 2026-11-17 板端实测：
        # app 级 setStyleSheet = 9.7s、整窗 = 1.7s、单页 = 0.2~0.4s
        # （1445 控件 / 17 页）。换主题时只重刷**当前页** + chrome，
        # 其它页面按代数懒刷新（见 goto_page / refresh_theme）。

        self.title_bar = self.chrome.title_bar
        self.status_bar = self.chrome.status_bar
        self.nav = self.chrome.nav

        self.stack = QStackedWidget()
        # [大 QSS 挂页面**容器**，页面继承 —— 2026-11-18 板端实锅]
        # 原来每建一页就单独挂一遍大 QSS（板端实测每页 26~378ms，17 页
        # 建页总耗时 5.3s ⇒ 现场「切页卡顿一会儿才打开」）。页面本就是
        # stack 的子孙 ⇒ 挂一次到 stack，页面**继承**即可（Qt 的样式表
        # 沿父链继承，新子件入栈时按继承来的 QSS 兑现一次 polish）。
        # [为什么不是挂主窗] 大 QSS 里有 `QMainWindow, QDialog` 规则
        # （背景/调色板），挂主窗会连带改 chrome（标题栏/导航/状态栏）的
        # 观感；挂 stack 只覆盖页面子树 ⇒ chrome 不受影响。
        # [等价性已验] 改前（每页单独挂）/ 改后（页面继承）逐像素比对：
        # 17 页**差异 0 像素**（板端离屏渲染 + 真实 CJK 字体）。
        theme.apply_window(self.stack)
        self.chrome.set_page_widget(self.stack)

        # [状态栏必须走信号，不能直连] 页面里的控制回调（如变频器启停应答）
        # 跑在**网络线程**上，直接调 status_bar.set_message 就是从非 UI 线程
        # 碰 QWidget —— Qt 会直接崩进程（实测：点"自由停车"界面立刻消失，
        # 无任何 Python traceback，服务端会话也跟着断）。
        # bridge.statusMessage 是 Qt 信号：跨线程 emit 时自动排队到 UI 线程。
        self.ctx = PageContext(bridge,
                               navigate=self.goto_page,
                               set_status=bridge.statusMessage.emit)
        self.pages = {}             # page_index -> Page
        self.current = -1
        self._compact = False
        #: 紧凑模式**强制覆盖**（None=按窗宽自动判；True/False=本机设置指定）。
        self._compact_force = None

        # ---- 接线 ----
        self.nav.navigate.connect(self.goto_page)
        self.title_bar.menuClicked.connect(self._on_menu_clicked)
        self.title_bar.modeClicked.connect(self._on_mode_clicked)
        # [标题栏二维码徽章] 点击 → 弹「网页访问地址」卡（局域网/远程
        # 两个二维码可切换；复用 Web 设置页的同一份地址口径）。懒建：
        # 不点不建（首屏少一个非模态窗口）。
        self._qr_card = None
        self.title_bar.qrClicked.connect(self._on_qr_clicked)
        # [标题栏相机徽章 2026-11-22] 点开/再点关闭**悬浮相机画面卡**。
        # 卡片只在打开期间存在 ⇒ 相机主题只在其存在期间订阅，关闭即退订
        # （用户口径「免得后台一直传输大量相机数据」）。每次打开重新建。
        self._camera_card = None
        self.title_bar.cameraClicked.connect(self._on_camera_clicked)
        # [标题栏电源徽章 2026-12-04] 点开「关机 / 重启」卡。只影响本机；
        # 真正执行在本窗（native 失败/状态栏提示都在这一层收口）。
        self._power_card = None
        self.title_bar.powerClicked.connect(self._on_power_clicked)
        # [设备健康详情卡 2026-11-25 用户口径「点击故障弹出卡片显示具体
        #  故障信息，点卡片外部关闭」] 懒建；Qt.Popup 自带点外部关闭。
        self._health_card = None
        self.title_bar.healthClicked.connect(self._on_health_clicked)
        bridge.connected.connect(self._on_connected)
        bridge.disconnected.connect(self._on_disconnected)
        bridge.authFailed.connect(lambda err: self.status_bar.set_message(
            "登录失败：%s" % err))
        bridge.statusMessage.connect(self.status_bar.set_message)
        # [账户菜单] StatusBar 只发"点了哪一项"，MainWindow 再转成自己的
        # 信号交给 __main__ 的登录状态机（断开 + 重弹登录窗，进程不退出）。
        self.status_bar.switchUserRequested.connect(
            self.switchUserRequested.emit)
        self.status_bar.logoutRequested.connect(self.logoutRequested.emit)

        # ---- 全屏看门狗（500ms 低频巡检）----
        # [xfce4-panel 瞬时抬起 2026-12-07] 项目先例：相机悬浮卡
        # （camera_popup.py:78-83）与软键盘（softkeyboard.py:472-482）都记着
        # 同一件事——xfwm4 在 Tool 窗 map/重新排层时会把 xfce4-panel 抬到
        # 全屏主窗之上；且面板的"全屏让位"是按**活动窗口**判的，焦点一离开
        # 全屏主窗面板就露头。那些卡靠 X11BypassWindowManagerHint +
        # WindowDoesNotAcceptFocus 从源头避免抢焦点，但仍有瞬时堆叠/焦点
        # 被其它窗口短暂夺走（<1s）的窗口，本看门狗就是那道兜底。
        # [手法沿用启动两拍] __main__.py:577-583 的 showFullScreen 之后用
        # raise_ + activateWindow 抢前台（0ms/300ms 两拍）已验证有效；这里
        # 把同三件套做成低频巡检：只在偏离全屏/前台时补一次，常态零动作。
        # [sticky 武装] 进过全屏态才武装（_fs_guard_armed）：武装后全屏位
        # 被 WM 清掉也照样恢复（否则位一清第一个判断就早退，永远救不回）。
        # 解除武装只认**主动**退全屏的 showNormal() 调用（覆写见下）——
        # 设置页「全屏开关」/「窗口尺寸应用」都走 win.showNormal()；
        # WM 偷偷清位不经过它 → 照救。非全屏会话从没武装过 → 每拍第一个
        # 判断就早退，零改 __main__.py。
        # 不进 _refresh_current() 的 page.refresh() 链：那是 200ms 数据刷新，
        # 看门狗与数据无关，独立定时器避免把窗口管理掺进页面刷新。
        self._fs_guard_timer = QTimer(self)
        self._fs_guard_timer.setInterval(500)
        self._fs_guard_timer.timeout.connect(self._check_fullscreen_guard)
        #: 本会话进过全屏态（sticky 武装位）；
        #: 上次真正修复的时刻（单调毫秒）——日志只在修复发生时打、且限频。
        self._fs_guard_armed = False
        self._fs_guard_last_fix_ms = 0
        self._fs_guard_timer.start()

        # ---- 周期刷新（200ms，驱动各页 refresh）----
        self._refresh_timer = QTimer(self)
        self._refresh_timer.setInterval(200)
        self._refresh_timer.timeout.connect(self._refresh_current)
        self._refresh_timer.start()
        #: 后台趋势采集失败过的页号（每页只打一次 stdout，不刷状态栏）。
        self._trend_bg_failed = set()

        # [否决过的"推送立即刷新" 2026-11-19 —— 别再加回来]
        # 曾试过「收到 dataUpdated("camera") 就立刻刷当前页」，想消掉
        # 200ms 定时器带来的量化误差。**实测更糟**（板端真机，25s）：
        #     纯 200ms 定时器：中位 607ms / p95 816 / max 1019 / σ=198
        #     推送立即刷新  ：中位 459ms / p95 1862 / max 2236 / σ=516
        # ⇒ 平均是快了，但**尖峰翻倍、抖动失控**（网络突发时多帧挤进来
        # 逐帧重绘，把主线程打出一串 44/62/71ms 的连刷，随后补一个 2s 的
        # 空档）。定时器那条虽然慢一点，但**节拍稳定** —— 看画面时
        # "稳定地慢"远好于"忽快忽慢"。
        # ⇒ 若要再优化上屏节拍，方向是**让帧产出本身更匀**（服务端/采集
        # 侧），不是把刷新绑到推送事件上。

        # ---- 顶栏数据（1s 一次，避免每 200ms 重排文本）----
        self._chrome_timer = QTimer(self)
        self._chrome_timer.setInterval(1000)
        self._chrome_timer.timeout.connect(self._refresh_chrome)
        self._chrome_timer.start()

        self.goto_page(reg.PAGE_HOME)

        # ---- 页面预热（切页即时；真实会话缺省开 2026-11-19）----
        # [为什么] 板端实测：页面**懒建** ⇒ 首次进入某页要付 0.03~0.85s
        # 的建页成本（构树 + 首显 polish），二次进入只要 2~3ms ⇒ 现场
        # 「切页卡顿一会儿」几乎全是**第一次**进某页。预热把建页挪到
        # 后台（**不显示**）⇒ 点击时只剩「真正显形」那点成本。
        # [缺省改开 2026-11-19] 现场（触摸屏）反馈「有些界面触摸明显卡顿」
        # —— 离屏归因：首次切入 = 构树 + 整页 QSS polish（最重的远端设置
        # 页 501 控件 ≈ 100ms，现场机上还要放大数倍），**每次会话每页都要
        # 付一次**。预热 1.5s 一页、全部 17 页约 25s 内建完，之后切页恒
        # 2~15ms；预热步之间事件循环完好（实时刷新不受影响）。
        # [口径订正 2026-11-21] 预热清单原先是 16 项（**漏相机页 17**），
        # 注释说的「17 页」是含主界面的 18 页里的**其余**；现已补齐为
        # 17 项预热（页 0 主界面随窗构造即建，不入队列）。
        # [口径] 环境变量 HSF_PREWARM_PAGES=1/0 强制；本机设置
        # `prewarmPages=true/false` 显式指定；两者都没写 ⇒ **真实交互会话
        # 缺省开、离屏（offscreen，自动化/回归/探针）缺省关** —— 离屏上下文
        # 预热会把页面提前塞进 pages/stack，污染回归断言与测量的确定性。
        self._prewarm_queue = []
        self._prewarm_building = False   # 建造重入门闸（循环根修 2026-12-15）
        self._prewarm_timer = QTimer(self)
        self._prewarm_timer.setInterval(self.PREWARM_INTERVAL_MS)
        self._prewarm_timer.timeout.connect(self._prewarm_step)
        # [字形预热] 全部主题的 −/+/下拉箭头 PNG 在启动后台生成好（文件已
        # 存在只做一次 stat）⇒ 此后建页/换主题路径零文件 IO（原先是
        # 「首次遇到某主题」才在 UI 线程写盘）。
        QTimer.singleShot(0, theme.warm_glyph_cache)
        try:
            if self._prewarm_enabled():
                self._start_prewarm()
        except Exception:                           # noqa: BLE001
            pass

        # [--auto 路径] 登录发生在 MainWindow 构造之前，connected 信号早已
        # 发过——Qt 信号不回放。故这里必须主动同步一次连接态，否则状态栏
        # 永远停在"未连接"（实锅：板上截图状态栏显示未连接但数据是全的）。
        if bridge.is_connected():
            self._on_connected(bridge.role)

        # ---- 软键盘（触摸屏无键盘设备；自动探测，HSF_TOUCH 可强制）----
        # 任意 QLineEdit 获得焦点即从主窗底部弹出（登录框/历史筛选/路径等
        # 全覆盖）。桌面带键盘的机器探测为关，不会弹出。
        from .softkeyboard import attach_soft_keyboard
        self.soft_kbd = attach_soft_keyboard(self)

    @staticmethod
    def _prewarm_enabled():
        """预热开关解析（环境变量 > 本机设置 > 按平台缺省）。"""
        import os as _os
        raw = (_os.environ.get("HSF_PREWARM_PAGES", "").strip().lower())
        if raw in ("1", "true", "on", "yes"):
            return True
        if raw in ("0", "false", "off", "no"):
            return False
        from . import settings as ui_settings
        # [键存在才认] 只区分「INI 显式写过」与「没写过」⇒ 没写时走平台
        # 缺省（真实会话开 / 离屏关）。contains 是只读查询。
        try:
            if ui_settings._store().contains(ui_settings.K_PREWARM_PAGES):
                return ui_settings.get_bool(ui_settings.K_PREWARM_PAGES, True)
        except Exception:                           # noqa: BLE001
            pass
        app = QApplication.instance()
        plat = ""
        if app is not None:
            try:
                plat = bytes(app.platformName()).decode("ascii", "replace")
            except Exception:                       # noqa: BLE001
                plat = str(app.platformName())
        return plat not in ("offscreen", "minimal")

    # ==================================================================
    #                            切页
    # ==================================================================
    # ---- 页面预热 ----
    #: 预热顺序：常用页面先建（操作员最可能先点到的先备好）。
    #: [2026-12-07 远端设置提前] 远端设置（页 14）是最重的一页（501 控件，
    #: 首次点击要同步建页 → UI 线程占最久），原先排在末尾（第 13 位）→
    #: 开局十几秒内点它仍会卡。现提到**前 3 位**：预热是 QTimer 分步后台
    #: 建页（每页 1.5s），首页随窗构造即建、不走队列，故提前不会拖慢首页
    #: 首屏；远端设置约 4.5s 内建好，之后切它走「已建=是」快路径。
    #:
    #: [2026-11-21 补相机页 17] 原清单 16 项**漏了页 17（相机）**——
    #: 而相机页恰是**最重的一页**（ES 解码线程 + 704² 帧缓冲 + 贴拍定时器）
    #: ⇒ 首次进入仍要付全款，与「预热解决首次卡顿」的初衷相悖。
    #: ⇒ 补进清单、**放末尾**（相机页最重，放前面会拖慢其它页的预热节奏；
    #: 每步 1.5s 的间隔是给实时刷新留事件循环的，不能被拖）。
    #: 预热**不做 on_enter**（不取数、不订阅）⇒ 建相机页不产生网络流量。
    #: [2026-11-22 水质/流量拆分] 新增页 18（流量）也进清单——
    #: 预热清单必须覆盖全部非主页页号，漏一页首次进入仍付全款。
    #: [2026-11-24 后台趋势采集] 5/6/18 三个趋势页提到最前（建好才开始
    #: 后台追点；原来 18 在末尾 ⇒ 开局二十多秒的流量曲线是空的）。
    # [2026-12-09 用户「正在构建远端设置的时候还是卡住了」] 14（远端
    # [远端设置（14）回第 1 位 2026-12-09 晚] panel 回原配置 autohide=0 后，
    # 「点击时建页」的最大阻塞（这页 4.5~14.8s 同步构建）= xfce4-panel
    # 「全屏窗在用」判决被打断 ⇒ 任务栏顶起（判据是 Qt 及时应答 X11
    # 焦点/状态握手，见 pages_other._populate_if_changed 注释）。排最末
    # （12-09 上午为保启动画面动画连续性的口径）意味着启动后头 ~40s 内
    # 点远端设置都要整段阻塞——必须最先建。12-09 上午的顾虑（冻结
    # splash 动画）由 _build_page_warm 的「正在构建：<页名>」分段回调
    # 消化：splash 本来就为重页显示构建进度。
    #
    # [2026-12-10 远端设置拆 6 页] 页 14 现在是「选择子项」菜单页（SubMenuPage，
    # 极轻），原先「14 最重必须排第 1」的理由随之转移：重的是 19~24 六个
    # 子页（各自只建自己那组卡）。安排：
    #   · **19~24 紧跟 14 之后**建（它们才是原来那页 5200 行的拆分产物；
    #     14 留第 1 位，菜单页本身近乎零成本，但保持"远端设置系第一批就绪"
    #     的既有现场口径不变）；
    #   · 顺序同 PAGE_NAMES / REMOTE_GROUPS（19 运行控制 → 24 账户）；
    #   · 预热清单必须覆盖**全部**非主页页号（回归 §39-D1/D2 锁这条）⇒
    #     6 个新页一个都不能漏，漏一页首次进入仍付全款。
    PREWARM_ORDER = (14,
                     19, 20, 21, 22, 23, 24,
                     5, 6, 18, 9, 11, 10, 3, 7, 4, 13, 15, 16, 1, 2, 8,
                     12, 17)
    #: 两次预热之间的间隔（毫秒）：给实时刷新留出事件循环。
    PREWARM_INTERVAL_MS = 1500

    def _start_prewarm(self):
        """启动页面预热（逐页后台建；**不显示**）。"""
        self._prewarm_queue = [i for i in self.PREWARM_ORDER
                               if i not in self.pages]
        if self._prewarm_queue:
            self._prewarm_timer.start()

    def _prewarm_step(self):
        """预热一页：建页 + polish + 布局激活（**不切过去**）。

        [为什么连 polish 一起做] 板端实测：只建页的话，点击时还要付
        首显 polish 的钱（最重页 510ms → 406ms，只省了构树那部分）；
        加上 ensurePolished + 布局激活后 → 295ms（**真正显形**的那点
        成本留到点击那一刻，已尽量前置）。
        [不做 on_enter] 预热只建界面，**不取数、不订阅**（那是进入页
        的事 ⇒ 预热不该产生网络流量）。
        [2026-12-14 卸载竞态兜底] 窗口 deleteLater 与预热定时器超时在同
        一个事件循环批次里竞争时，最后一拍可能在 C++ 对象已析构后才派发
        （回归 home 组实测 2 条 RuntimeError: wrapped C/C++ object …）。
        预热是纯性能优化 ⇒ 摸到已删对象就静默停表收队，绝不外抛。
        """
        # [循环根修 2026-12-15] 两道重入门闸：
        # ① 铺设途中（populate 呼吸 processEvents）预热定时器再入：本拍
        #    跳过，页留在队首下拍再建——populate 秒级的板端上，嵌套建造
        #    会把「预取→铺设→预热→预取」级联成 CPU 100%（实锅取证：
        #    预取 GET 的触发链落在 populate 呼吸里）；
        # ② 建造本身再入（上一轮建页的 processEvents 又触发本定时器）：
        #    同样跳过。
        # [2026-12-14 卸载竞态兜底，合并自远端] 窗口 deleteLater 与预热
        # 定时器竞争时，最后一拍可能在 C++ 对象已析构后才派发 ⇒ 摸到
        # 已删对象（RuntimeError）就静默停表收队，绝不外抛。
        try:
            if getattr(self.ctx, "populate_pumping", False) \
                    or getattr(self, "_prewarm_building", False):
                return
            if not self._prewarm_queue:
                self._prewarm_timer.stop()
                return
            idx = self._prewarm_queue.pop(0)
            self._prewarm_building = True
            try:
                self._build_page_warm(idx)
            finally:
                self._prewarm_building = False
        except RuntimeError:
            # 包装器已删（窗口析构竞态）：停表清队，本次预热作废。
            self._prewarm_queue = []
            try:
                self._prewarm_timer.stop()
            except RuntimeError:
                pass

    def _build_page_warm(self, idx):
        """建一页 + polish + 布局激活（**不切过去**），供后台/同步预热共用。

        [建页前即时反馈] 大页（远端设置等）_build_page 是秒级同步阻塞：
        期间事件循环死 ⇒ 启动画面冻结。建页前先把「正在构建：<页名>」
        推给 splash 并 processEvents 强制上屏；建页结束轮询恢复。
        """
        if idx in self.pages:
            return
        _sp = getattr(self, "_splash", None)
        if _sp is not None:
            try:
                _sp.note_building(reg.page_name(idx))
            except Exception:                       # noqa: BLE001
                pass
        from PyQt5.QtWidgets import QApplication as _QA
        try:
            _QA.processEvents()
        except Exception:                           # noqa: BLE001
            pass
        import time as _time
        _t0 = _time.monotonic()
        # [启动期细分进度 2026-12-09] 重页（远端设置）构造期分段回调：
        # 把每段文案推到启动画面 stage 区（条值仍由 set_progress 单调推）。
        # 构造完 finally 复位 None，避免后续页面生命周期误用。
        _sp = getattr(self, "_splash", None)
        _old_bp = self.ctx.build_progress
        if _sp is not None:
            self.ctx.build_progress = (
                lambda label, sub=0, subtotal=0:
                _sp.set_substage(label, sub, subtotal))
        try:
            page = _build_page(idx, self.ctx)
        except Exception:                           # noqa: BLE001
            return
        finally:
            self.ctx.build_progress = _old_bp
        self.pages[idx] = page
        self.stack.addWidget(page)
        try:
            page.ensurePolished()
            lay = page.layout()
            if lay is not None:
                lay.activate()
        except Exception:                           # noqa: BLE001
            pass
        page._theme_gen = theme.generation()
        self._refresh_table_styles(page)
        print("[prewarm] 已预建页 %s（耗时 %dms）"
              % (reg.page_name(idx),
                 int((_time.monotonic() - _t0) * 1000)),
              flush=True)

    def _finish_prewarm_sync(self, splash):
        """登录落定后**同步**建完全部页（启动期一次性付清建页成本）。

        [为什么同步] 用户 2026-12-09 口径「所有界面都在启动画面中
        加载完毕，保证进入后不会因加载再卡顿」⇒ 后台 1.5s/页的预热
        改为启动画面期间一口气建完：每建一页推进度条 + processEvents
        让进度上屏，用户在启动画面看到逐格推进；全部建完才收画面。
        建完停掉后台预热定时器，避免重复建页。
        """
        from PyQt5.QtWidgets import QApplication as _QA
        # 停掉后台分步预热（改为同步建），并取出待建队列
        try:
            self._prewarm_timer.stop()
        except Exception:                           # noqa: BLE001
            pass
        # [循环根修 2026-12-15] 同步建造全程持闸：循环内的 processEvents
        # 若把 populate 呼吸/预取 GET 送进来，嵌套的定时器预热步不得再入
        # （建造顺序由本循环独占）。
        self._prewarm_building = True
        pending = [i for i in self.PREWARM_ORDER if i not in self.pages]
        total = max(1, len(pending))
        try:
            splash.set_prewarm_total(total)
        except Exception:                           # noqa: BLE001
            pass
        for n, idx in enumerate(pending, 1):
            try:
                # [最后一页留格 2026-12-09 用户「进度直接到100等很久」]
                # 最重页（远端设置 ~14.6s）在队列末尾：构造前**不**把条推
                # 到 total，停在 total-1，让页内细分（set_substage）在这
                # 一页的 100 小格里推进；构造完收尾才顶满 100%。
                shown_page = (n - 1) if (n == total and total > 1) else n
                if shown_page > 0:
                    splash.set_progress(shown_page, total, reg.page_name(idx))
                else:
                    splash.set_substage(reg.page_name(idx))
            except Exception:                       # noqa: BLE001
                pass
            try:
                _QA.processEvents()
            except Exception:                       # noqa: BLE001
                pass
            self._build_page_warm(idx)
        self._prewarm_queue = []
        self._prewarm_building = False
        try:
            splash.set_progress(total, total, "就绪")
            _QA.processEvents()
        except Exception:                           # noqa: BLE001
            pass

    def goto_page(self, page_index):
        if not 0 <= page_index < reg.PAGE_COUNT:
            return
        if page_index == self.current:
            return
        # [切页耗时诊断 2026-11-18] 默认不打；设 HSF_TRACE_PAGE_MS=1 打开
        # （现场「切页卡不卡」的判据）。
        import os as _os
        import time as _time
        _trace = _os.environ.get("HSF_TRACE_PAGE_MS", "") not in ("", "0")
        _t0 = _time.perf_counter()
        _was_built = page_index in self.pages

        # 离页：通知 + 由新页接管订阅。
        old = self.pages.get(self.current)
        if old is not None:
            try:
                old.on_leave()
            except Exception as exc:                    # noqa: BLE001
                self.status_bar.set_message("离页异常：%s" % exc)

        page = self.pages.get(page_index)
        if page is None:
            try:
                page = _build_page(page_index, self.ctx)
            except Exception as exc:                    # noqa: BLE001
                # 单页构建失败不得连累整个界面。
                self.status_bar.set_message(
                    "页面「%s」构建失败：%s" % (reg.page_name(page_index), exc))
                return
            self.pages[page_index] = page
            self.stack.addWidget(page)
            # [大 QSS 不再逐页挂 2026-11-18] 大 QSS 挂在**页面容器**上
            # （见 __init__）⇒ 页面继承即可，省掉每页一遍的 QSS 解析与
            # 整棵子树重洗（板端实测：每页 26~378ms）。改前/改后逐像素
            # 比对 **0 差异**。cards 构造时已带当前主题的专属 QSS。
            self._refresh_table_styles(page)
            page._theme_gen = theme.generation()

        self.stack.setCurrentWidget(page)
        self.current = page_index
        # [懒刷新] 本页在上次换主题时可能处于隐藏态（没跟着刷）⇒ 代数
        # 落后就在切入这一刻补刷。**只刷卡片自身的 QSS 与表格样式**：
        # 大 QSS 已在容器上随换主题一起换过（页面继承），不必再逐页重挂。
        if getattr(page, "_theme_gen", -1) != theme.generation():
            app = QApplication.instance()
            if app is not None:
                theme.refresh_widgets(app, root=page)
            self._refresh_table_styles(page)
            page._theme_gen = theme.generation()
        # [标题栏恒为产品名] 不再跟页面名走（用户口径同上）；显式重设一次，
        # 防止外部代码改过标题。
        self.title_bar.set_title(theme.APP_TITLE)
        self.nav.set_current(page_index)

        # 订阅收敛：只订本页需要的主题（+ 常驻 + 悬浮相机卡打开时的相机流）。
        if self.bridge.is_connected():
            self._apply_topics()
        try:
                page.on_enter()
        except Exception as exc:                        # noqa: BLE001
            self.status_bar.set_message("入页异常：%s" % exc)
        self._refresh_current()
        if _trace:
            print("[page] 切到 %s  用时 %.0f ms（已建=%s）"
                  % (reg.page_name(page_index),
                     (_time.perf_counter() - _t0) * 1000.0,
                     "是" if _was_built else "否"), flush=True)

    @staticmethod
    def _refresh_table_styles(page):
        """页面里的**表格**样式重刷一遍（表头 own-QSS 的边框会被重解析丢掉）。

        [为什么单独做] 2026-11-17 用户「表格标题栏样式要对齐 web 端」：
        进栈/换主题时 Qt 重新解析子树样式 ⇒ 表头的竖分隔线回落 Fusion 默认
        的 #505152 深灰（网页端 #E4E8EC）⇒ 重刷一次即恢复（实测）。
        """
        try:
            for tbl in page.findChildren(DataTable):
                tbl.refresh_style()
        except Exception:                               # noqa: BLE001
            pass

    def refresh_theme(self, theme_id=None):
        """换主题：只刷 chrome + **当前页**（隐藏页在切入时按代数补刷）。

        [为什么不是整窗] 2026-11-17 板端实测（1445 控件/17 页）：
        app 级 9.7s、整窗 1.7s、单页 0.2~0.4s。换主题时用户只看得见
        当前页 ⇒ 其余页面延后到 goto_page 再刷（代数对不上才刷）。
        """
        app = QApplication.instance()
        if app is not None:
            # [只刷三个 chrome 控件本身] 不能用 root=self.chrome：**页面栈
            # 是 chrome 的子孙**（set_page_widget(stack)）⇒ findChildren
            # 会把 17 页 54 张卡片全刷一遍（板端实测 1.2s，把省下的又还
            # 回去了）。三个控件各自子树小（12/4/19 个），合计 ~30ms。
            for w in (self.title_bar, self.status_bar, self.nav):
                theme.refresh_widgets(app, root=w)
        page = self.pages.get(self.current)
        if page is None:
            return
        # [大 QSS 换到容器上 2026-11-18] 一次替换 ⇒ 全部页面继承新的大
        # QSS（原来只换当前页、其余页在切入时再各换一遍 —— 那正是现场
        # 「切页卡顿」的来源之一）。换主题是罕见动作，代价一次付清
        # （板端整栈重洗 ~1.7s，与 2026-11-17 记的整窗代价同量级）。
        theme.apply_window(self.stack, theme_id)
        if app is not None:
            theme.refresh_widgets(app, root=page)
        self._refresh_table_styles(page)
        page._theme_gen = theme.generation()

    def _on_menu_clicked(self):
        """☰：按本地设置「导航方式」走导航树或菜单页。

        · `navigation = tree`（缺省）：宽屏收起/展开左侧导航树；窄屏放不下
          导航树 ⇒ 保持旧口径切到主菜单页。
        · `navigation = page`：打开**当前页所属分类的子菜单页**（如搅拌泵 →
          「设备 选择子项」）；已在子菜单页则回主菜单页 —— 与子菜单页里的
          「← 返回主菜单」同一个上级链路。
        """
        from . import settings as ui_settings
        style = ui_settings.menu_button_style()
        if style == ui_settings.MENU_STYLE_PAGE:
            target = reg.menu_page_for(self.current)
            if target == self.current:
                target = reg.PAGE_MENU
            # [2026-11-22 用户定案「切到菜单页时隐藏导航树」] 页面模式下
            # 导航树一律收起；本机设置切换时 apply_overlay 已隐藏，这里
            # 再兜一次（例如外部改了 nav 可见性）。
            self.nav.setVisible(False)
            self.goto_page(target)
            return
        # [紧凑档 2026-12-01 改抽屉式，与宽屏同语义] 旧口径紧凑档恒跳主
        # 菜单页——已在主菜单页时 goto_page 早退 ⇒ "点 ☰ 没反应"；而切
        # 「导航方式」时 apply_overlay（tree 档）会**无条件显示**导航树，
        # 紧凑档的隐藏被它顶掉 ⇒ 树挂着永远收不回（用户实机截图：主菜单
        # 页+树显示+点 ☰ 无反应）。现宽/紧凑两档统一：☰ = 显示/收起导航树。
        visible = not self.nav.isVisible()
        self.nav.setVisible(visible)

    def _apply_topics(self):
        """把当前页主题 + 常驻主题 + 趋势页主题 +（相机卡打开时的相机流）收敛下发。

        [趋势页主题为什么常驻] 2026-11-24 用户「不在这个界面的时候不要暂停
        数据采集」：离开搅拌泵/水质/流量页后曲线要接着长（见 TREND_PAGE_IDS）。
        [为什么相机主题不常驻] 相机是 20fps 大帧；只在悬浮卡存在时订阅，
        关闭即退订 ⇒ 后台不传。相机页本身仍按页面主题订阅。
        """
        page = self.pages.get(self.current)
        if page is None:
            return
        topics = set(page.topics()) | set(self.GLOBAL_TOPICS) | set(
            self.TREND_TOPICS)
        if self._camera_card is not None:
            topics.add(proto.TOPIC_CAMERA_FRAME)
        self.bridge.set_topics(topics)

    def _on_camera_clicked(self):
        """相机徽章：开/关悬浮画面卡（每次打开重新创建，关闭即销毁）。"""
        if self._camera_card is not None:
            try:
                self._camera_card.close()   # closeEvent → _on_camera_closed
            except RuntimeError:
                # 窗口已被 Qt 销毁（WA_DeleteOnClose）但 Python 引用还在 ⇒
                # 清引用并退订，下一次点击才能重新创建。
                self._camera_card = None
                self._apply_topics()
            return
        from .camera_popup import CameraPopupCard
        try:
            card = CameraPopupCard(self.bridge, self)
            card.closed.connect(self._on_camera_closed)
            # [兜底] 窗口管理器/销毁路径没走 closeEvent 时也能清引用。
            card.destroyed.connect(
                lambda _obj=None, c=card: self._on_camera_destroyed(c))
            card.show_near(self.title_bar.camera_btn)
            self._camera_card = card
            self._apply_topics()            # 此刻才开始订相机流
        except Exception as exc:                            # noqa: BLE001
            self._camera_card = None
            self.status_bar.set_message("相机画面打开失败：%s" % exc)
            self._apply_topics()

    def _on_camera_closed(self):
        """悬浮相机卡关闭：销毁引用 + 退订相机流（后台不再传帧）。"""
        self._camera_card = None
        self._apply_topics()

    def _on_camera_destroyed(self, card):
        """窗口对象销毁兜底（只清"当前这张"，避免误清新卡）。"""
        if self._camera_card is card:
            self._camera_card = None
            self._apply_topics()

    def _on_power_clicked(self):
        """顶栏电源徽章：弹/收「关机 / 重启」卡（点外部自动关闭）。"""
        if self._power_card is not None:
            try:
                if self._power_card.isVisible():
                    self._power_card.close()
                    return
                # Qt.Popup 点徽章时先被外部点击关掉，紧接着 clicked 又进来
                # ⇒ 不能把它当成"重新打开"（否则点徽章关不掉卡片）。
                if self._power_card.recently_hidden():
                    return
            except RuntimeError:
                self._power_card = None
        if self._power_card is None:
            from .power_menu import PowerMenuCard
            self._power_card = PowerMenuCard(self)
            self._power_card.actionChosen.connect(self._on_power_action)
        self._power_card.popup(self.title_bar.power_btn)

    def _confirm_power_action(self, action):
        """关机/重启的二次确认（2026-12-06 用户口径「都二次确认下」）。

        [为什么必须确认] 电源卡本身就是两个大按钮，误触一下就会真的关机/
        重启；现场设备正在运行时尤其危险。默认按钮放在「取消」，回车/ESC
        都不会误执行。

        [任务栏唤起根治 2026-12-09] 原来是 QMessageBox 顶层对话框：它一
        map + 抢焦点 ⇒ xfce4-panel 认为"全屏窗不在用"⇒ 抬起盖住客户端
        （现场实锅：关机/重启二次确认弹窗唤起系统任务栏）。试过 bypass
        WM + 不抢焦点仍不行（模态对话框要焦点、map 本身就触发 WM 重排层）。
        改用**主窗内覆盖层**（parent=self 的子控件，不新建顶层 QWindow）：
        不参与窗口管理器映射 ⇒ 不触发 panel 重排层；局部 QEventLoop 等按钮，
        默认「取消」。这也符合项目铁律「不要新建顶层 QWindow」。
        """
        from PyQt5.QtCore import Qt as _Qt, QEventLoop
        from PyQt5.QtWidgets import (QFrame, QLabel, QPushButton,
                                     QVBoxLayout, QHBoxLayout)

        label = "关机" if action == "shutdown" else "重启"
        question = ("确定关闭本机电源？" if action == "shutdown"
                    else "确定重新启动本机？")
        detail = ("执行后当前会话立即中断，需现场重新上电才能恢复。"
                  if action == "shutdown"
                  else "执行后当前会话立即中断，设备重启期间无法操作。")

        result = [False]                    # 闭包回传：False=取消（安全默认）

        # ---- 覆盖层：铺满主窗的半透明遮罩 + 居中确认卡片 ----
        overlay = QWidget(self)
        overlay.setGeometry(self.rect())
        overlay.setAutoFillBackground(True)
        pal = overlay.palette()
        pal.setColor(overlay.backgroundRole(), _Qt.black)
        overlay.setPalette(pal)
        overlay.setWindowOpacity(0.55)
        overlay.setFocusPolicy(_Qt.StrongFocus)   # 接收 ESC/回车（不碰 X 焦点）

        card = QFrame(overlay)
        card.setStyleSheet(
            "QFrame { background: #FFFFFF; border: 1px solid #D0D5DD; "
            "border-radius: 12px; }")
        v = QVBoxLayout(card)
        v.setContentsMargins(32, 28, 32, 24)
        v.setSpacing(14)
        title = QLabel("%s确认" % label, card)
        title.setAlignment(_Qt.AlignHCenter)
        title.setStyleSheet(
            "QLabel { color: #1A1A1A; font-size: 22px; font-weight: bold; "
            "background: transparent; }")
        q = QLabel(question, card)
        q.setAlignment(_Qt.AlignHCenter)
        q.setStyleSheet("QLabel { color: #333; font-size: 17px; "
                        "background: transparent; }")
        d = QLabel(detail, card)
        d.setAlignment(_Qt.AlignHCenter)
        d.setWordWrap(True)
        d.setStyleSheet("QLabel { color: #6B7280; font-size: 14px; "
                        "background: transparent; }")
        v.addWidget(title)
        v.addWidget(q)
        v.addWidget(d)

        row = QHBoxLayout()
        row.setSpacing(16)
        act_btn = QPushButton(label, card)
        cancel_btn = QPushButton("取消", card)
        act_btn.setStyleSheet(
            "QPushButton { background: #D32F2F; color: white; "
            "border-radius: 8px; padding: 10px 28px; font-size: 16px; "
            "font-weight: bold; }")
        cancel_btn.setStyleSheet(
            "QPushButton { background: #E5E7EB; color: #1F2937; "
            "border-radius: 8px; padding: 10px 28px; font-size: 16px; }")
        row.addStretch(1)
        row.addWidget(cancel_btn)
        row.addWidget(act_btn)
        row.addStretch(1)
        v.addLayout(row)

        card.setFixedWidth(520)

        loop = QEventLoop()

        def _accept():
            result[0] = True
            loop.quit()

        def _reject():
            result[0] = False
            loop.quit()

        act_btn.clicked.connect(_accept)
        cancel_btn.clicked.connect(_reject)

        # 键盘守卫：ESC/回车一律取消（安全默认），用独立过滤器对象避免
        # 污染主窗自己的 eventFilter（它管 resize/电源/软键盘）。
        from PyQt5.QtCore import QObject, QEvent

        class _KeyGuard(QObject):
            def eventFilter(self, obj, event):
                if event.type() == QEvent.KeyPress:
                    if event.key() in (_Qt.Key_Escape, _Qt.Key_Return,
                                       _Qt.Key_Enter):
                        _reject()           # 默认取消：回车/ESC 都不误执行
                        return True
                return False

        _guard = _KeyGuard()
        overlay.installEventFilter(_guard)
        card.installEventFilter(_guard)
        overlay.raise_()
        overlay.show()
        from PyQt5.QtWidgets import QApplication as _QA
        _QA.processEvents()
        # [居中 2026-12-13 用户「这个窗口不在父窗中间」] 原实现用
        # `card.sizeHint().width()` 算 x，但卡片已被 `setFixedWidth(520)`
        # ⇒ sizeHint 仍是内容宽（与固定宽不一致）⇒ 卡片偏离父窗中心
        # （截图里右侧黑边明显更宽）。show 后布局已定型，改用**实际
        # width()/height()**，并夹到 0 防小窗越界。
        card.move(max(0, (overlay.width() - card.width()) // 2),
                  max(0, (overlay.height() - card.height()) // 2))
        _QA.processEvents()
        loop.exec_()
        overlay.removeEventFilter(_guard)
        card.removeEventFilter(_guard)
        overlay.hide()
        overlay.setParent(None)
        overlay.deleteLater()
        return result[0]

    def _on_power_action(self, action, confirm=True):
        """电源卡选了「关机/重启」⇒ 二次确认后转 native 桥。

        [安全] 真实入口（电源卡信号）用 confirm=True：先弹确认框，取消就
        什么都不发；测试用替身桥时显式传 confirm=False（**绝不点真机**）。
        """
        from . import hsf_native
        label = "关机" if action == "shutdown" else "重启"
        if confirm and not self._confirm_power_action(action):
            self.status_bar.set_message("已取消%s" % label)
            return
        if not hsf_native.available():
            self.status_bar.set_message(
                "%s不可用：未找到 hsb_bridge 动态库" % label)
            return
        self.status_bar.set_message("正在请求%s…" % label)

        def _do():
            try:
                bridge = hsf_native.bridge()
                if action == "shutdown":
                    ok = bridge.system_shutdown()
                else:
                    ok = bridge.system_reboot()
            except hsf_native.NativeUnavailable as exc:
                self.status_bar.set_message("%s失败：%s" % (label, exc))
                return
            except Exception as exc:                 # noqa: BLE001
                self.status_bar.set_message("%s失败：%s" % (label, exc))
                return
            if not ok:
                self.status_bar.set_message(
                    "%s失败：%s" % (label,
                                   bridge.last_error() or "平台未提供后端"))

        # 先让状态栏刷出「正在请求…」，再调可能不返回的平台接口。
        QTimer.singleShot(120, _do)

    def _on_qr_clicked(self):
        """顶栏二维码徽章：弹「网页访问地址」卡（局域网/远程可切换）。

        [懒建 + toggle] 首次点击才建（非模态 QDialog）；再次点击徽章时
        已开着 ⇒ 收起（toggle 语义，与移动端弹层一致）。
        """
        if self._qr_card is None:
            from .qr_access import QrPopupCard
            self._qr_card = QrPopupCard(self)
        if self._qr_card.isVisible():
            self._qr_card.close()
            return
        self._qr_card.popup(self)

    def _on_health_clicked(self):
        """顶栏健康徽章：弹/收**异常设备详情卡**（点卡片外部自动关闭）。

        [数据来源] `model.health.devices`（服务端 0x0105 设备健康推送的
        最新快照）——不另发请求，点开即见；打开期间主窗刷新按 `seq`
        变化增量重铺（见 `_refresh_chrome`）。
        """
        if self._health_card is not None and self._health_card.isVisible():
            self._health_card.close()
            return
        if self._health_card is None:
            from .health_popup import HealthPopupCard
            self._health_card = HealthPopupCard(self.bridge.model, self)
        self._health_card.popup(self.title_bar.health)

    def _on_mode_clicked(self):
        """顶栏模式钮：手动↔自动切换（需管理员权限）。"""
        model = self.bridge.model
        if not self.bridge.is_connected():
            self.status_bar.set_message("未连接服务端")
            return
        if not self.bridge.can(proto.PERM_MODE_SWITCH):
            self.status_bar.set_message(
                "权限不足：切换运行模式需要管理员账户")
            return
        target = 0 if model.is_auto() else 1
        self.status_bar.set_message("正在切换到%s模式…"
                                    % ("自动" if target else "手动"))

        def _done(doc):
            if not doc.get("ok"):
                # [必须走信号 2026-11-16 审计] 本回调在**网络线程**执行
                # （bridge.set_run_mode 的 on_done 由应答线程调）；直接
                # status_bar.set_message 是跨线程碰 QWidget——同文件
                # 「状态栏必须走信号」的注释就是这条铁律（自由停车跨线程
                # 实锅的同款，能段错误）。
                self.bridge.statusMessage.emit("切换失败：%s"
                                               % doc.get("err", "未知"))

        self.bridge.set_run_mode(target, on_done=_done)

    # ==================================================================
    #                            刷新
    # ==================================================================
    def _refresh_current(self):
        page = self.pages.get(self.current)
        if page is None:
            return
        try:
            page.refresh()
        except Exception as exc:                        # noqa: BLE001
            self.status_bar.set_message("刷新失败：%s" % exc)
        self._refresh_background_trends()

    def _refresh_background_trends(self):
        """不在趋势页时也继续喂它的趋势缓冲（用户口径「不要暂停采集」）。

        只调页面的 `refresh_trend()`（不刷标签/按钮/滑块），当前页跳过
        （它的 refresh 已经喂过）。页面还没预热建好时跳过。
        """
        for idx in self.TREND_PAGE_IDS:
            if idx == self.current:
                continue
            page = self.pages.get(idx)
            if page is None:
                continue
            fn = getattr(page, "refresh_trend", None)
            if fn is None:
                continue
            try:
                fn()
            except Exception as exc:                    # noqa: BLE001
                # 隐藏页异常不能每 200ms 刷状态栏；每页只留一条诊断。
                if idx not in self._trend_bg_failed:
                    self._trend_bg_failed.add(idx)
                    print("[trend] 后台采集页 %d 失败：%s" % (idx, exc),
                          flush=True)

    def _refresh_chrome(self):
        """顶栏：温湿度 + 健康 + 运行模式 + **自动运行状态**。"""
        model = self.bridge.model
        # [按侧择优] 服务端按两条侧轮流推同一温湿度主题；没装温湿度站的
        # 那一侧推的是空帧 ⇒ 只留最后一帧时顶栏恒 "--"。口径对齐 C 端
        # hsfHomePickTempHum（优先 A 侧，兜底 B 侧）。
        th = model.temphum.pick()
        self.title_bar.set_temperature(
            (th.temp_tenths or 0) / 10.0 if th is not None else 0.0,
            valid=bool(th is not None and th.temp_valid
                       and th.temp_tenths is not None))
        self.title_bar.set_humidity(
            (th.hum_tenths or 0) / 10.0 if th is not None else 0.0,
            valid=bool(th is not None and th.hum_valid
                       and th.hum_tenths is not None))
        fault, offline = model.health.counts()
        self.title_bar.set_health(fault, offline)
        # [详情卡跟着健康推送走] 开着时序号变了才重铺（稳态零重排）。
        if (self._health_card is not None
                and self._health_card.isVisible()):
            self._health_card.refresh_if_changed()
        self.title_bar.set_mode(model.is_auto(), model.run_mode_known)
        # 自动控制器的**实际**运行状态（与模式位分开；None=服务端没报）
        self.title_bar.set_auto_running(
            model.is_auto_running(),
            known=(model.auto_running is not None))
        # [2026-11-06] 定期向服务端对账模式 + 自动运行位。
        # 为什么要轮询：现场操作柱的启动/停止按钮会**在服务端**改变自动运行
        # 状态，服务端没有"自动运行"的独立推送主题（见 02-线协议 7.10b），
        # 客户端不主动问就永远显示旧值。用户要求「按钮在自动模式下启动后，
        # 客户端顶部的状态要显示更新状态」。
        # [1s 一次] 这是低频状态，1s 足够，且不会给链路添负担（一条查询帧）。
        self.bridge.refresh_run_mode()
        # [账户 1Hz 兜底] 对齐 C 端 hsfWinLinkState 的 1Hz 补刷：断线/退出
        # 若漏了 disconnected 信号，账户也能在一拍内回「未登录」。
        # set_account 有同值早退 ⇒ 稳态零脏区（不触发重绘）。
        self._sync_account()

    # ==================================================================
    #                          连接事件
    # ==================================================================
    def _sync_account(self):
        """把 bridge 的账户态刷到状态栏账户按钮（**单一写入点**）。

        [收拢 conn 双写] 旧代码 `_on_connected` 把「user·role」拼进
        `set_connection`，而 `__main__.py` 的 --auto / 探测路径又各写一次
        「已连接 · root」（不带角色）⇒ 文案与时序都不定。现在 conn 只说
        连接态，账户一律走这里（C 端 `hsfStatusUserText` 同款三态）。
        """
        connected = self.bridge.is_connected()
        self.status_bar.set_account(
            self.bridge.user,
            permissions.role_name(self.bridge.role) if connected else "",
            logged_in=connected)

    def _on_connected(self, role):
        # [conn 只说连接态] 账号·角色改由右下角账户按钮显示（对齐 C 端）。
        # 同时消掉 __main__ 两处双写：它们现在只调 set_connection，不带账户。
        self.status_bar.set_connection("已连接", ok=True)
        self._sync_account()
        self.bridge.start_refresh()
        # 登录后先拉一次运行模式（模式钮要显示当前状态）。
        self.bridge.refresh_run_mode()
        # 首次进页面时 set_topics 可能因未连接而跳过，这里补一次。
        if self.pages.get(self.current) is not None:
            self._apply_topics()
        self.status_bar.set_message("已连接服务端")
        # [进页首铺前置 2026-12-09] 预热建好远端设置页后替它拉一次配置，
        # 把「第一次点击」的那次整树铺设挪进启动期（此时阻塞本被启动
        # 流程容忍）——用户第一次点击即命中同文档跳过，全程不打断
        # xfce4-panel 的全屏让位判决（细节见方法 docstring）。
        self._prefetch_remote_cfg_when_built()

    def _on_disconnected(self, reason):
        self.status_bar.set_connection("未连接", ok=False)
        self._sync_account()             # 退出/断线 ⇒ 账户回「未登录」
        self.status_bar.set_message(reason)
        # 断线后清订阅记录（重连时重新订）。
        self.bridge.stop_refresh()

    #: [2026-12-10 远端设置拆 6 页] 承接原「远端设置(14)」配置回显首铺的
    #: 六个子页（页 14 自己现在是 SubMenuPage，没有配置控件、没有
    #: `_fetch_config`）。每页一条 GET，各自只回显自己那组卡。
    REMOTE_CFG_PAGE_IDS = (reg.PAGE_SETTINGS_REMOTE_RUN,
                           reg.PAGE_SETTINGS_REMOTE_COLLECT,
                           reg.PAGE_SETTINGS_REMOTE_PROTECT,
                           reg.PAGE_SETTINGS_REMOTE_DEVICE,
                           reg.PAGE_SETTINGS_REMOTE_STORAGE,
                           reg.PAGE_SETTINGS_REMOTE_ACCOUNT)

    def _prefetch_remote_cfg_when_built(self):
        """连接后等远端设置的 6 个子页建好（预热）就替它们拉一次配置回显。

        [为什么 2026-12-09] 进页首铺（同文档跳过建立前的那一次整树
        setValue/行重建）在板端是数百毫秒 UI 阻塞——留在用户**第一次
        点击远端设置**时发生，就会打断 xfce4-panel 的「全屏窗在用」
        判决 ⇒ 任务栏顶起（autohide=0 原配置下的唯一残余阻塞点）。
        这里在连接建立后轮询等预热把页建好（重页排预热最前，秒级
        就绪），即拉 0x0116 一次——铺设发生在启动期（阻塞本被启动流程
        容忍），此后第一次点击即命中 _populate_if_changed 同文档跳过。
        预热「不取数」的口径不受影响（取数由连接层发起，预热本身照旧）；
        页始终没建（离屏回归/离线会话）轮询 120s 自行放弃。

        [2026-12-10 拆页] 原目标是页 14 整页；现在页 14 是子菜单页（无
        配置控件），承接首铺的是 19~24 六个子页 ⇒ 逐页各拉一次（每页
        自己的 `configReady` 只喂自己的那几张卡，互不干扰）。
        **一拍只拉一页**：6 条 GET 同拍连发会把链路瞬时塞满（每页都
        各自 requestId 在途），何不每 500ms 一条——预热本来也是分步建页，
        建好一页拉一页，节奏同源。
        """
        if getattr(self, "_prefetch_cfg_timer", None) is not None:
            return
        timer = QTimer(self)
        timer.setInterval(500)
        state = {"tries": 0}
        pending = list(self.REMOTE_CFG_PAGE_IDS)

        def _tick():
            # 只挑**已建好**的页（预热是分步建页，未建的留到下一拍；
            # 不能 pop 掉没建的，否则它永远等不到首铺）。
            for _n, _idx in enumerate(pending):
                page = self.pages.get(_idx)
                if page is None:
                    continue
                pending.pop(_n)
                # 已经拉过（用户抢先点了这页：on_enter → _fetch_config 置
                # `_config_fetched`）⇒ 不重复发一条 GET。
                if getattr(page, "_config_fetched", False):
                    break
                try:
                    page._fetch_config(silent=True)
                except Exception:                   # noqa: BLE001
                    pass
                break                       # 一拍只拉一页，下一拍接着拉
            if not pending:
                timer.stop()
                self._prefetch_cfg_timer = None
                return
            state["tries"] += 1
            if state["tries"] > 240:
                timer.stop()
                self._prefetch_cfg_timer = None

        timer.timeout.connect(_tick)
        self._prefetch_cfg_timer = timer
        timer.start()

    # ==================================================================
    #                        窗口尺寸/形态
    # ==================================================================
    #: 看门狗修复日志的最小间隔（毫秒）——修复才打、且限频，不每 500ms 刷屏。
    FS_GUARD_LOG_INTERVAL_MS = 10000

    def _check_fullscreen_guard(self):
        """低频看门狗：全屏会话里偏离全屏/前台就补一次（常态零动作）。

        [只认全屏会话 + sticky 武装] 用 `windowState()` 自判（零改
        __main__.py）：进过全屏态（__main__.py:570 启动那次，或设置页
        开全屏）即武装；武装后**全屏位被 WM/面板清掉**也照样恢复（只认
        全屏位的话，位一清第一个判断就早退，永远救不回）。解除武装只认
        **主动**退全屏的 showNormal() 调用（覆写见下）——设置页两条
        退全屏路径都走它；WM 偷偷清位不经过 showNormal → 照救不误。
        非全屏会话从没武装过 → 每拍第一个判断就早退，零介入。

        [同值早退] 状态正常（active 且全屏）什么都不做：不 showFullScreen
        、不 raise_、不 activateWindow —— 看门狗自己绝不能成为抖动源。

        [xfce4-panel 让位先例] camera_popup.py:78-83 / softkeyboard.py:472-482
        已验证 xfce4-panel 按"活动窗口"判断全屏让位、xfwm4 重排层会把面板
        抬到全屏窗之上；__main__.py:577-583 启动两拍的
        showFullScreen + raise_ + activateWindow 是本项目验证过的抢前台手法，
        这里对瞬时（<1s）失位做同样的补救。
        """
        if self.windowState() & Qt.WindowFullScreen:
            self._fs_guard_armed = True
        elif not self._fs_guard_armed:
            # 从没进过全屏（离屏回归/窗口模式会话）→ 永久零介入。
            # （武装另有 showFullScreen() 覆写同步置位：防「进全屏后、
            #  第一拍巡检前」的窗口期——面板恰在那 <500ms 里抬起，也能救。）
            return
        # ---- 以下为武装中：正常态早退 / 失位才救 ----
        if not self.isVisible():
            # 隐藏窗不救（避免把隐藏/最小化的窗强行顶回来）。
            return
        # [模态对话框在用时绝不抢] 退出登录→重弹登录窗（login.py
        # setModal(True)）发生在全屏会话里：此刻**登录窗是活动窗口**，
        # 主窗 isActiveWindow() 为 False 是**正常的**——看门狗若照常
        # activateWindow() 主窗，会每 500ms 把焦点从登录框抢走，口令
        # 根本没法输。QMessageBox 等应用模态同理。
        app = QApplication.instance()
        if app is not None and app.activeModalWidget() is not None:
            return
        # 同值早退：active 且全屏 = 状态正常，零动作。
        if self.isActiveWindow() and (self.windowState()
                                      & Qt.WindowFullScreen):
            return
        try:
            self.showFullScreen()
            self.raise_()
            self.activateWindow()
        except Exception:                              # noqa: BLE001
            return
        # 只在真正修复发生时打一条，且限频（面板反复抬起也不刷日志）。
        now = self._fs_guard_mono_ms()
        if now - self._fs_guard_last_fix_ms >= self.FS_GUARD_LOG_INTERVAL_MS:
            self._fs_guard_last_fix_ms = now
            print("[fullscreen-guard] 检测到全屏/前台失位，已恢复"
                  "（showFullScreen + raise_ + activateWindow）")

    def showFullScreen(self):
        """进入全屏：同步武装看门狗（tick 巡检也认全屏位，双保险）。

        [为什么同步置位] 武装若只靠 tick 巡检，启动 showFullScreen 与
        第一拍（500ms 后）之间有个窗口期——xfwm4/面板恰在这 <500ms 里
        重新排层把全屏位清掉的话，巡检因「未武装」早退，永远救不回。
        调用点（__main__.py:570 启动、设置页两处）与本覆写同步武装。

        [置顶 hint 2026-12-07 第二发] 板上 xprop 实测：远端设置页显示期间
        任务栏闪现，但主窗 `_NET_WM_STATE_FULLSCREEN` **全程未丢**、看门狗
        全程只有启动后 1 条修复记录 ⇒ 闪的不是「主窗失位」（看门狗修的病
        不存在），而是板上 3 个 xfce4-panel 实例（STICKY 层）在页面滚动/
        重绘时**自己抬到全屏窗之上**（panel 按「活动窗口」自判让位，滚动手
        势/200ms 刷新的密集 X11 事件激惹它）。看门狗只能等主窗真丢状态才
        动作，对 panel 自抬无能为力 ⇒ 常驻 `WindowStaysOnTopHint` 把主窗
        钉在 panel 层之上（panel 的 STICKY 层压不过置顶），一次性根治；
        用户主动退全屏（showNormal）时同步摘除，不影响窗口模式。
        """
        self._fs_guard_armed = True
        # 置顶常驻：flags 合并保留既有位（frameless 等）。
        # [启动带框残影 2026-12-08 实锅] Qt 规定：窗口 **visible 状态下**
        # setWindowFlags 会先 hide() 再重映射 ⇒ 板端启动时序 win.show() 之
        # 后（探测登录路径 show 全屏）再走到这里，xfwm4 短暂映射出**带标题
        # 栏的普通窗口帧**叠在启动 splash 上（X11 无合成器不清残影，用户
        # 截图实锤）。修法：已带置顶位就**跳过 setWindowFlags**（二次设置
        # 即使同值也会触发重建）；首次置顶交给 __main__.py 在 show 之前
        # 做（未映射窗口改 flags 零成本零闪烁）。
        if not (self.windowFlags() & Qt.WindowStaysOnTopHint):
            self.setWindowFlags(self.windowFlags() | Qt.WindowStaysOnTopHint)
        QMainWindow.showFullScreen(self)
        # [任务栏闪根治 2026-12-09] 把主窗 X 窗口类型钉成 DOCK（与 xfce4-panel
        # 同层）——否则 panel 自抬时 DOCK 层瞬间越过 NORMAL 全屏主窗 ⇒ 闪。
        # 延迟一拍等 fullscreen 状态提交完再改类型，避免同帧竞争。
        # [2026-12-09 晚停用] 用户拍板回原配置（panel autohide=0 常显）：
        # DOCK 钉类型与「模式 2 只认指针」的前提绑死，而真根因是远端设置
        # 页进页 populate 阻塞（已由 _populate_if_changed 拆除，见
        # pages_other.py）⇒ 不再钉 DOCK，主窗保持 NORMAL 类型。需要时
        # 手动调 self._apply_dock_window_type()（x11_window_type.py 仍在）。
        # from PyQt5.QtCore import QTimer as _QTimer
        # _QTimer.singleShot(0, self._apply_dock_window_type)

    def _apply_dock_window_type(self):
        """X11：把主窗类型设成 DOCK（防 xfce4-panel 自抬闪现）；非 X11 静默。"""
        try:
            from . import x11_window_type as _xwt
            _xwt.set_dock(int(self.winId()))
        except Exception:                              # noqa: BLE001
            pass

    def showNormal(self):
        """主动退全屏：解除看门狗武装（用户意愿的**唯一**合法信号）。

        设置页「全屏开关」与「窗口尺寸应用」两条退全屏路径都调
        win.showNormal()（pages_other.py:7678 / :8499）→ 在这里解除
        武装，用户就能正常回窗口模式；WM/面板偷清全屏位不经过本方法
        → 武装保持，看门狗照救。

        [置顶同步摘除 2026-12-07] showFullScreen 里合并的
        WindowStaysOnTopHint 在这里清除——窗口模式下主窗不该压住其它
        程序的窗（置顶只服务全屏遮挡 panel 一个目的）。
        """
        self._fs_guard_armed = False
        self.setWindowFlags(self.windowFlags()
                            & ~Qt.WindowStaysOnTopHint)
        QMainWindow.showNormal(self)
        # [任务栏闪根治 2026-12-09] 退全屏恢复了 DOCK 类型，窗口模式下还原
        # NORMAL（不该让普通窗待在 panel 层）。
        try:
            from . import x11_window_type as _xwt
            _xwt.set_normal(int(self.winId()))
        except Exception:                              # noqa: BLE001
            pass

    @staticmethod
    def _fs_guard_mono_ms():
        """单调毫秒（修复日志限频用；墙钟被改不影响限频判定）。"""
        import time as _time
        return int(_time.monotonic() * 1000)

    def set_compact_override(self, force):
        """强制紧凑模式（本地设置「紧凑模式」勾选；None=恢复按窗宽自动）。

        [为什么要有覆盖] 本窗原来只按窗宽自动判（<COMPACT_MAX_W），桌面
        用户想把小窗也按紧凑形态排时没法强制；偏好已由本地设置页落盘。
        """
        self._compact_force = None if force is None else bool(force)
        self._apply_compact(self.width() < theme.COMPACT_MAX_W)

    def _apply_compact(self, auto_compact):
        compact = (auto_compact if self._compact_force is None
                   else bool(self._compact_force))
        if compact == self._compact:
            return
        self._compact = compact
        self.nav.set_compact(compact)
        # 窄屏收起导航（由主菜单页承载导航）。
        if compact:
            self.nav.setVisible(False)
        else:
            self.nav.setVisible(True)
        self.status_bar.set_message(
            "紧凑模式（%dpx）" % self.width() if compact else "宽屏模式")

    def resizeEvent(self, event):
        QMainWindow.resizeEvent(self, event)
        self._apply_compact(self.width() < theme.COMPACT_MAX_W)
