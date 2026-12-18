# -*- coding: utf-8 -*-
"""设置页卡片目录（二级折叠，默认全收起）。

[从哪来] 原 ``RemoteSettingsPage._install_toc`` 的「页内固定导航面板」抽出
共用（2026-11-30 用户定案「设置页内卡片目录改成二级折叠（默认全收起）」）：
一级=功能分组按钮（点开/收起该组），二级=卡片按钮（点则滚动定位到卡）。
四个设置页（远端/本地/网络/Web）共用这一个组件——是**把现有实现提取复用**，
不是另造一套。

[结构]（沿用旧实现的口径）
  · 面板仍是 QScrollArea 包 QWidget#HsfNavPanel（复用 nav_panel_qss 的
    整体样式）；构造时把 Page 外层布局里的 scroll 换成「toc | scroll」
    两栏 QWidget#HsfSettingsTocRow ⇒ TOC 在滚动壳外**固定**，不随卡片滚走。
  · 一级 QPushButton#HsfNavGroup（checkable）：「▸ 组名」/展开「▾ 组名」，
    点击**只切自己组**的二级可见性（其余组状态不变）；展开状态是内存字典
    ``_expanded``（默认全 False=收起），不落盘。
  · [一级直达 2026-12-03] 组表里**恰好一个卡且 组名==该卡去括号短名**的组
    （如 远端设置的「运行保护」「数据存储」）不渲染折叠组，而是渲染成一个
    **一级直达按钮**：文本=组名（无 ▸/▾ 前缀）、objectName/样式/测宽仍按
    HsfNavGroup 一级口径，clicked 直接 jump(该卡)——组下没有可折叠的二级
    条目，该卡的小节（HsfSectionTitle）也不铺三级（直达按钮没有箭头开合
    区，铺了默认隐藏就是永远点不到的孤儿条目）。直达按钮同时以
    ``(card, btn)`` 挂进 ``_buttons``（单选高亮与滚动 spy 覆盖它——它永远
    可见，是 spy 的常驻候选），卡短名记进 ``_items_by_short``/``
    _group_cards``；其它单卡组（组名≠卡名，如 账户→登录策略）**保持折叠
    样式不变**。
  · 二级 QPushButton#HsfNavItem：checkable、手型光标、tooltip=完整卡标题；
    **默认全部 setVisible(False)**（进场全收起）。缩进只走 QSS
    （padding-left: 28px）——面板样式表里后写的规则同特异性胜出，代码里
    不再加 margins（两边都加会双倍缩进）。
  · [三级 2026-12-01] 卡内小节标题（page_base.section_title 统一打点
    objectName="HsfSectionTitle"）扫成第三级：QPushButton#HsfNavSubItem，
    挂在自己卡的二级按钮之下，**默认收起**；显示文本同 card_short 去括号
    说明（完整标题进 tooltip——全文实测会把面板撑宽，右侧卡区被挤窄到
    块内换行）。有三级小节的卡按钮换 _TocCardButton——左缘 24px 是
    「▸/▾」箭头命中区（只折叠/展开本卡小节，不发 clicked），其余区域
    照常 clicked=跳卡。展开状态记内存字典 ``_sections_open``（默认全
    False），不落盘。
  · [触摸滑动 2026-12-01] 目录面板挂项目既有的 FlickScroller（flick.py）：
    板端触摸屏上"拖不动/松手即停"——与主左树 HsfNavScroll 同款；拖动后
    250ms 内吞掉条目点击（合成鼠标 press/release 误点抑制，见
    _drag_guard），箭头命中区不走 clicked 天然不受影响。
  · jump/scrollspy 逻辑与旧 ``_toc_jump``/``_toc_sync`` 逐条同源：
    卡 y-6 定位、700ms 点击保护窗、滚到底强制末条**可见**按钮
    （scrollspy 候选=可见二级+可见三级）。

[归组规则] 卡标题**去括号说明**（"数据存储（SQLite…"→"数据存储"）后与组表
成员**精确匹配**；匹配不到任一组的卡归「其它」组（放最后）⇒ 以后加卡忘了
配组也不会从目录里消失。组表常量在模块顶部（REMOTE/LOCAL/NETWORK/WEB_GROUPS），
四个页 import 同一份。

[契约] 左侧主导航树不动：本组件不碰 widgets.NavPanel 及其
``_buttons`` (page_index, btn) 二元组契约。组件自己的条目清单叫
``_buttons=[(card, btn)]``，形状与旧 ``RemoteSettingsPage._toc_buttons``
一致。

[调用姿势] ``SettingsToc(page, content, scroll, cards, groups)`` 必须在
page 尚未 show 时构造一次（build() 要换 page 的外层布局）；随后由
``page.resizeEvent/showEvent`` 调 ``sync_visibility()``（窄页隐藏整个目录，
TOC_MIN_PAGE_W=900 沿用旧口径）。页面持 ``page._settings_toc`` 强引用防 GC。
"""

import os
import time

from PyQt5.QtCore import QPoint, Qt, QTimer
from PyQt5.QtGui import QFont, QFontMetrics
from PyQt5.QtWidgets import (QFrame, QHBoxLayout, QLabel, QPushButton,
                             QScrollArea, QSplitter, QVBoxLayout, QWidget)

from . import theme
from .widgets import Card

#: [窄页隐藏] 页宽低于此值时整个目录隐藏（紧凑/手机档卡片优先）——
#: 沿用原 RemoteSettingsPage.TOC_MIN_PAGE_W。
TOC_MIN_PAGE_W = 900

#: 二级条目缩进（QSS padding-left，px）。只在 build() 的样式表追加里这一处，
#: 不在代码里再加 margins。
ITEM_PAD_LEFT = 28

#: 三级小节条目缩进（QSS padding-left，px）。比二级（28）更深一级；同样只在
#: build() 的样式表追加里这一处。**别复用 ITEM_PAD_LEFT**——两者是不同层级
#: 的缩进约定，以后各自调整时互不牵连。
SUB_PAD_LEFT = 48

#: 三级小节按钮的 objectName（theme.nav_panel_qss 的底样式与 build() 追加的
#: 缩进规则都认它；item_buttons() 也靠它把三级滤出「二级清单」）。
SUB_ITEM_OBJ = "HsfNavSubItem"

#: 一级组按钮的 objectName（折叠组与**一级直达按钮**都用它——直达按钮的
#: 样式/测宽与折叠组同口径；item_buttons() 靠它把直达按钮也滤出「二级
#: 清单」）。theme.nav_panel_qss 的底样式按同名选择器生效。
GROUP_ITEM_OBJ = "HsfNavGroup"

#: [点击保护窗] 点条目后忽略滚动重算的秒数（旧 _toc_jump 口径：目标卡若因
#: 页面不够长被夹到最大滚动位，滚动重算会把它改成末条——点了 A 却亮 B）。
JUMP_GUARD_S = 0.7


# ============================================================================
#                四个设置页的分组表（组顺序即显示顺序）
# ============================================================================
# 成员 = 去括号后的卡短名（精确匹配）。卡在前、组在后都不影响归组：
# build() 按组表顺序归，匹配不到的进「其它」。

#: 远端设置（pages_other.RemoteSettingsPage，10 卡）。
#: [2026-12-03 目录重排] 「数据保护」一级组删除：智能执行器设置已并入
#: 「运行保护」卡（pages_other 的 card_prot 小节，独立卡不存在了）；
#: 「运行保护」「数据存储」升为一级直达（组名==卡短名的单卡组走
#: SettingsToc.build 的一级直达按钮，不再是折叠组）。
REMOTE_GROUPS = (
    ("运行控制", ("运行模式", "自动运行", "自动模式配置", "连接信息")),
    ("采集与显示", ("采集配置", "模拟量与显示")),
    ("运行保护", ("水路保护", "温度与设备保护")),
    # [2026-12-05 拆卡] 顺序与页面视觉一致：设备参数卡在数据存储之前
    # （桌面构造序如此；scrollspy 从上往下高亮不能回头）。
    ("设备参数", ("相机", "变频器参数", "加药流量计参数",
                  "加药计量泵参数")),
    ("数据存储", ("数据存储",)),
    ("账户", ("登录策略",)),
)

#: 本地设置（pages_other.LocalSettingsPage，11 卡）。
LOCAL_GROUPS = (
    ("界面显示", ("显示", "数据刷新", "每页条数", "主界面卡片")),
    ("悬浮窗", ("显示元素", "标题栏内容", "导航方式")),
    ("窗口屏幕", ("尺寸", "屏幕休眠", "屏保动画", "鼠标")),
)

#: 网络设置（pages_other.NetworkPage，3 卡）。
NETWORK_GROUPS = (
    ("网络连接", ("当前连接", "网口设置", "WiFi 设置")),
)

#: Web 设置（pages_web.WebSettingsPage，3 卡）。
WEB_GROUPS = (
    ("网页服务", ("网页服务", "远程访问", "访问地址")),
)


def card_short(text):
    """卡标题去括号说明：「数据存储（SQLite：历史/日志/报警）」→「数据存储」。

    [半角括号也兜] 现场卡片标题用的全是全角括号；半角 ``(`` 同样剥掉，
    防以后手滑写错宽度。剥完为空回原文。
    """
    t = text.split("（")[0]
    if "(" in t:
        t = t.split("(")[0]
    t = t.strip()
    return t or text


class _TocCardButton(QPushButton):
    """二级卡按钮（该卡有卡内小节时的特化版）：左缘是「▸/▾」箭头命中区。

    [命中区二分] 按下坐标 x ≤ ``ARROW_HIT_W``（24px）＝点在左缘箭头带
    ⇒ 只折叠/展开本卡的三级小节条目并 ``ev.accept()`` 直接返回——**不调
    super ⇒ 不进入按下态、不会触发 clicked**＝箭头区只折叠不跳卡；其余
    区域走 ``super().mousePressEvent`` ⇒ 正常 clicked ⇒
    :meth:`SettingsToc._open_and_jump` ＝**跳卡 + 自动展开小节**（纯折叠
    走左缘）。箭头前缀（「▸ /▾ 」+短名）随展开态由
    :meth:`SettingsToc.toggle_sections` 维护。

    [PyQt5 没有 ev.position()] ``QMouseEvent.position()`` 是 Qt6 的
    QSinglePointEvent 接口；PyQt5（Qt5）用 ``localPos()``——两者对本地
    坐标等价，这里按有无该方法自适应。
    """

    #: 箭头命中区宽度（px）：按下坐标 x ≤ 此值按「折叠/展开小节」处理。
    #: [44 而非 24 2026-12-01 用户实点] 二级按钮 QSS padding-left=28px ⇒
    # 「▸/▾」字符本体在 28~40px——命中区只认 ≤24px 的空白带时，用户点
    # 箭头字符落进文字区（=跳卡），小节"展得开、收不回"。44 覆盖字符
    # 本体（28~40）+ 少量余量；「采」字从 ~44px 起仍走跳卡。
    ARROW_HIT_W = 44

    def __init__(self, text, on_arrow=None, parent=None):
        QPushButton.__init__(self, text, parent)
        #: 是否有卡内小节（True 时箭头命中区才生效；由 build() 置位）。
        self.has_sections = False
        #: 箭头命中回调（SettingsToc 注入：toggle 本卡小节可见性）。
        self.on_arrow_click = on_arrow

    def mousePressEvent(self, ev):
        if (self.has_sections and self.on_arrow_click is not None
                and ev.button() == Qt.LeftButton
                and (ev.position() if hasattr(ev, "position")
                     else ev.localPos()).x() <= self.ARROW_HIT_W):
            self.on_arrow_click()
            ev.accept()
            return          # 不调 super ⇒ 不发 clicked（不会误跳卡）
        QPushButton.mousePressEvent(self, ev)


class SettingsToc(object):
    """设置页卡片目录（一级分组折叠 + 二级卡片定位）。

    :param page: 设置页本体（QWidget；build() 会改它的外层布局）。
    :param content_widget: 页内容控件（卡 y 坐标的参考系，旧 self.content）。
    :param scroll_area: 页的滚动壳（Page 基类的 self.scroll）。
    :param cards: ``[(去括号短名, card_widget), ...]``（scan_cards 的产物）。
    :param group_map: ``[(组名, [卡短名...]), ...]``（组顺序即显示顺序）。
    :param min_width: 页宽低于它隐藏整个目录（缺省 TOC_MIN_PAGE_W）。
    """

    def __init__(self, page, content_widget, scroll_area, cards, group_map,
                 min_width=TOC_MIN_PAGE_W):
        self.page = page
        self.content = content_widget
        self.scroll_area = scroll_area
        self.cards = list(cards or ())
        self.group_map = list(group_map or ())
        self.min_width = int(min_width)
        #: 一级按钮展开状态（内存字典；默认全 False=收起，不落盘）。
        self._expanded = {}
        #: [(组名, 一级按钮)]（显示顺序）。
        self._group_buttons = []
        #: 组名 → [二级按钮]（该组的二级条目，显示顺序）。**只挂二级**——
        #: 三级小节条目不进这个表（组展开/收起只管二级，旧口径不变）。
        self._group_items = {}
        #: 组名 → [卡短名]（该组的卡，显示顺序）——收组时同步收起组内
        #: 已展开的三级小节（孤儿条目）用的反查表。
        self._group_cards = {}
        #: [(widget, 按钮)]：二级条目 (card, btn) 与三级小节 (小节标题
        #: QLabel, btn) 同形混存——jump/set_active/sync_highlight 的遍历
        #: 集合天然含三级（单选与 scrollspy 候选都覆盖三级）；只要二级清单
        #: 用 item_buttons() / items_of_group()（按 objectName 滤掉三级）。
        self._buttons = []
        #: 短名 → 二级按钮（测试/诊断用）。
        self._items_by_short = {}
        #: 卡短名 → [三级小节按钮]（显示顺序；没有小节的卡不进这个表）。
        self._sections_by_card = {}
        #: 三级小节展开状态（卡短名 → bool；内存字典，默认全 False=收起，
        #: 不落盘——与一级组的 ``_expanded`` 同口径）。
        self._sections_open = {}
        #: [点击保护窗] 时点（time.monotonic() 秒），见 JUMP_GUARD_S。
        self._guard_until = 0.0
        #: [触摸拖动误点抑制] FlickScroller 拖动期间/刚结束后为 True ⇒
        #: jump_to_widget 吞掉这次点击（合成鼠标 press/release 会误点
        #: 「正拖过的那一项」；口径照 widgets.NavPanel 的 _nav_drag_guard）。
        self._drag_guard = False
        self._drag_guard_until = 0.0
        #: FlickScroller 强引用。事件过滤器挂在 toc_scroll.viewport 上——
        #: 这个引用被 GC 掉，触摸拖动（含惯性）就整个失效。
        self._flick = None
        # 页面持强引用防 GC（接线处也会赋 page._settings_toc，双保险）。
        page._settings_toc = self
        self.build()

    # ------------------------------------------------------------------
    #                              构造
    # ------------------------------------------------------------------
    def build(self):
        """建面板 + 换两栏布局。必须在 page 尚未 show 时调用一次。"""
        if not self.cards:
            return
        groups = self._grouped_cards()

        inner = QWidget()
        inner.setObjectName("HsfNavPanel")
        inner.setAttribute(Qt.WA_StyledBackground, True)
        # nav_panel_qss 提供面板/标题/条目底样式（含 HsfNavGroup 一级组与
        # HsfNavSubItem 三级条目的样式，见 theme.nav_panel_qss）。二级/三级
        # 缩进只走这两条**后写**的 QSS 规则（同特异性后者胜出）⇒ 代码里
        # 不再加 margins，不会双倍缩进。
        inner.setStyleSheet(
            theme.nav_panel_qss()
            + "\nQPushButton#HsfNavItem { padding-left: %dpx; }"
            % ITEM_PAD_LEFT
            + "\nQPushButton#HsfNavSubItem { padding-left: %dpx; }"
            % SUB_PAD_LEFT)
        tlay = QVBoxLayout(inner)
        tlay.setContentsMargins(6, 4, 6, 8)
        tlay.setSpacing(2)
        title = QLabel("导航")
        title.setObjectName("HsfNavTitle")
        tlay.addWidget(title)

        need = 0
        # [(三级按钮, 显示短名)]：建完二级/三级后统一按**面板既有宽度**收尾
        # （三级不参与 need，放不下的省略号——见 groups 循环之后的收窄段）。
        sub_fits = []
        # [拆页后单组平铺 2026-12-10 用户「我说的显示全部不是展开，是
        # 显示修改前的导航有全部」] 远端设置拆成 6 页后，每页只剩 1~3 张
        # 卡 ⇒ `_grouped_cards()` 大多产出**恰好一个组**，而组是折叠的
        # （默认收起）⇒ 左栏整列只看到一个组名（用户截图：只有「运行保护」）。
        # 拆页的初衷就是"进页即见目标"，再多一层折叠是倒退。
        # ⇒ **单组的页直接平铺该组所有卡**（不建组按钮、卡片常显、三级
        # 小节仍可点）；多组的页维持原折叠口径（卡多到需要分组才用它）。
        flat = len(groups) == 1
        for gname, items in groups:
            # [单组平铺] 跳过组按钮，直接落到下面的二级条目循环。
            if flat:
                self._group_cards[gname] = []
            # [一级直达 2026-12-03] 恰好一个卡且 组名==卡短名 ⇒ 渲染成一个
            # 一级直达按钮（不走 toggle_group、无折叠二级条目）。该卡的小节
            # 也不铺三级——直达按钮没有「▸/▾」箭头开合区，三级默认隐藏会
            # 变成永远点不到的孤儿条目（组的收起同步收三级机制也轮不到它）。
            if not flat and len(items) == 1 and card_short(items[0][0]) == gname:
                short, card, full = items[0]
                gbtn = QPushButton(gname)
                gbtn.setObjectName(GROUP_ITEM_OBJ)
                gbtn.setCheckable(True)
                gbtn.setCursor(Qt.PointingHandCursor)
                # 完整卡标题进 tooltip（与二级条目同口径——按钮上只有组名）。
                gbtn.setToolTip(full or ("跳到「%s」卡" % gname))
                gbtn.clicked.connect(
                    lambda _checked=False, c=card: self.jump(c))
                tlay.addWidget(gbtn)
                self._group_buttons.append((gname, gbtn))
                self._group_items[gname] = []        # 无折叠二级条目
                self._group_cards[gname] = [short]
                # 直达按钮同时是该卡的条目：挂进 _buttons ⇒ 单选高亮
                # （set_active）与滚动 spy（sync_highlight 只挑可见条目）
                # 对它照常工作——它永远可见，是 spy 的常驻候选；
                # jump(该卡) 经 jump_to_widget 的 _buttons 遍历点亮自己。
                self._buttons.append((card, gbtn))
                self._items_by_short.setdefault(short, gbtn)
                # 宽度口径与折叠组一致（加粗字体 + 「▾ 」前缀余量）——
                # 面板预算不因直达变窄/变宽（组名比前缀短，量宽只多不少）。
                bf = QFont(gbtn.font())
                bf.setBold(True)
                need = max(need, QFontMetrics(bf).horizontalAdvance(
                    "▾ " + gname) + 12 * 2 + 4)
                continue
            if not flat:
                gbtn = QPushButton("▸ " + gname)
                gbtn.setObjectName(GROUP_ITEM_OBJ)
                gbtn.setCheckable(True)
                gbtn.setCursor(Qt.PointingHandCursor)
                gbtn.setToolTip("展开/收起「%s」组" % gname)
                gbtn.clicked.connect(
                    lambda _checked=False, g=gname: self.toggle_group(g))
                tlay.addWidget(gbtn)
                self._group_buttons.append((gname, gbtn))
                self._group_items[gname] = []
                self._group_cards[gname] = []
                # 宽度实测：一级按 QSS 是粗体，用**加粗字体**量（不量会裁字）。
                bf = QFont(gbtn.font())
                bf.setBold(True)
                need = max(need,
                           QFontMetrics(bf).horizontalAdvance("▾ " + gname)
                           + 12 * 2 + 4)
            for short, card, full in items:
                # [三级小节] 卡 body 里扫得到 HsfSectionTitle ⇒ 卡按钮换
                # _TocCardButton（左缘箭头命中区只折叠小节、其余照常跳卡），
                # 并在卡按钮之下铺三级条目（默认全收起，随箭头开合）。
                sections = self._scan_sections(card)
                if sections:
                    btn = _TocCardButton(
                        "▸ " + short,
                        on_arrow=lambda s=short: self.toggle_sections(s))
                    btn.has_sections = True
                else:
                    btn = QPushButton(short)
                btn.setObjectName("HsfNavItem")
                btn.setCheckable(True)
                btn.setCursor(Qt.PointingHandCursor)
                # 完整卡标题进 tooltip；目录里用去括号短名，避免把侧栏撑宽。
                btn.setToolTip(full)
                if sections:
                    # [点卡名=跳卡+自动展开小节 2026-12-01 用户实点反馈]
                    # 左缘 24px 命中区在 padding 空白里，「▸」字符本身
                    # （28~40px）点不到 ⇒ 点卡片名只会跳卡、小节展不开。
                    # 改成点卡片名顺手展开小节（直达一步到位）；纯折叠/
                    # 展开走左缘箭头（toggle_sections）。
                    btn.clicked.connect(
                        lambda _checked=False, s=short, c=card:
                        self._open_and_jump(s, c))
                else:
                    btn.clicked.connect(
                        lambda _checked=False, c=card: self.jump(c))
                # [单组平铺 ⇒ 卡片常显 2026-12-10] 本页只有一组时没有
                # 组按钮可开合 ⇒ 卡片必须常显，否则整列空白（旧口径默认
                # 全收起是配折叠组用的）。
                # [先收编再可见 2026-12-18 运行期闪窗根修] setVisible(True)
                # 若发生在 addWidget（reparent）之前，对**无 parent** 的按钮
                # 就是 show 一个顶层窗——Windows 带标题栏闪一下就消失（
                # wintrace 实锤：首次建网络设置/Web 设置/远端拆页/运行控制
                # 等单组页，各冒 3~4 个 80x25 的 QPushButton/_TocCardButton
                # 顶层 Show，即用户看到的「弹一下就关、只有标题栏没内容的
                # 小窗」；与 2026-12-09 ValveControlEditor 同族，拆页后单组
                # 页变多才成批暴露——多组页 flat=False 走 setVisible(False)
                # 不建窗）。→ 先 addWidget 收编，再 setVisible——从此只是
                # 可见性。
                tlay.addWidget(btn)
                btn.setVisible(flat)           # [默认全收起 / 单组常显]
                self._buttons.append((card, btn))
                self._group_items.setdefault(gname, []).append(btn)
                self._group_cards.setdefault(gname, []).append(short)
                self._items_by_short.setdefault(short, btn)
                # [宽度仍按短名实测] 有小节的卡按钮带「▸ 」前缀，但**不按
                # 前缀量**——面板宽度是右侧卡区的既定预算，必须与没有三级
                # 时逐像素一致：按前缀量面板 +34px（离屏实测 toc_w
                # 164→198），右侧被挤窄到模拟量块内控件换行（A11l 宽窗断
                # 行实锅）。真机字体「▸ 」前缀 ~12px，吃 +12 余量与右
                # padding 绰绰有余；离屏缺字库的兜底字体偏宽属测试环境伪
                # 差。完整标题在 tooltip。
                need = max(need, QFontMetrics(btn.font()).horizontalAdvance(short)
                           + ITEM_PAD_LEFT + 12)
                sub_btns = []
                for sec_text, lbl in sections:
                    # [显示文本 = 完整小节标题 2026-12-01 用户「显示不全」]
                    # 原口径去括号用短名（"自动循环"）⇒ 拉宽面板也看不到
                    # 「（组合模式「自动」）」。现按钮文本用完整标题：面板
                    # 窄时 _refit_elides 省略号收尾，拖宽分割条即看全；
                    # 完整标题同时进 tooltip（双保险）。
                    sub_text = sec_text
                    sub = QPushButton(sub_text)
                    sub.setObjectName(SUB_ITEM_OBJ)
                    sub.setCheckable(True)
                    sub.setCursor(Qt.PointingHandCursor)
                    sub.setToolTip(sec_text)
                    sub.setVisible(False)      # [三级默认收起，随箭头开合]
                    sub.clicked.connect(
                        lambda _checked=False, w=lbl: self.jump_to_widget(w))
                    tlay.addWidget(sub)
                    # 三级与卡同形进 _buttons ⇒ 单选（set_active）与
                    # scrollspy（sync_highlight 的 isVisible 过滤）天然覆盖
                    # 三级；_group_items 只挂二级（口径不变）。
                    self._buttons.append((lbl, sub))
                    sub_btns.append(sub)
                    sub_fits.append((sub, sub_text))
                if sub_btns:
                    self._sections_by_card[short] = sub_btns

        # [三级不撑宽面板 2026-12-01] 面板初始宽度仍只由一级组名/二级短名
        # 实测决定（与没有三级时**逐像素一致**）——三级标题若参与 need 会
        # 把面板顶宽 50~200px，右侧卡区被挤窄到模拟量块内控件换行（A11l
        # 宽窗断行实锅）。放不下的显示文本省略号收尾（完整标题在 tooltip）；
        # **面板可拉伸**（下方 QSplitter）⇒ 拖宽后由 _refit_elides 按
        # 实际宽度重算，长条目（"自动循环（组合模式「自动」）"）完整显示。
        self._elide_items = list(sub_fits)

        # [底部 stretch 必须有 2026-12-01 用户截图实锅] QScrollArea 的
        # widgetResizable 会把 inner 拉到视口高度（比内容 sizeHint 高很
        # 多）；没有 stretch 吸收多余空间时，QBoxLayout 把它均摊进条目
        # 间隙 ⇒ 「导航」标题下方空一大块、分组按钮被均匀撑开。旧
        # _install_toc 就有这条 stretch，抽组件时漏了。
        tlay.addStretch(1)

        # 宽度按**最宽条目**实测（同 NavPanel 的字体实测口径；面板内容边距
        # 左右各 6 + 余量 8），不写死像素。**只设最小宽**（初始宽与没有
        # 三级时一致）；上限交给 QSplitter——用户拖宽即看全。
        inner.setMinimumWidth(need + 6 * 2 + 8)

        toc_scroll = QScrollArea()
        toc_scroll.setObjectName("HsfTocScroll")
        toc_scroll.setWidgetResizable(True)
        toc_scroll.setFrameShape(QFrame.NoFrame)
        toc_scroll.setHorizontalScrollBarPolicy(Qt.ScrollBarAlwaysOff)
        toc_scroll.setStyleSheet(
            "QScrollArea#HsfTocScroll { background: transparent;"
            " border: none; }")
        toc_scroll.setWidget(inner)
        toc_scroll.setMinimumWidth(inner.minimumWidth() + 2)
        self.toc_scroll = toc_scroll
        self.panel = inner

        # [触摸上下滑动 + 惯性 2026-12-01 用户口径] 目录面板本来就是
        # QScrollArea，但板端触摸屏上"拖不动/松手即停"（QScrollArea 原生
        # 触摸拖动无惯性）⇒ 挂项目既有的 FlickScroller（flick.py：触摸/鼠标
        # 拖动 + 自实现惯性；PyQt5 不导出 QScroller）——与主左树
        # HsfNavScroll（widgets.NavPanel）同款口径。
        # [误点抑制] 拖动期间/结束 250ms 内吞掉条目点击（系统会补一对合成
        # 鼠标 press/release，按钮照常发 clicked ⇒ 松手就误点"正拖过的那
        # 一项"），见 _on_drag_begin/_on_drag_end 与 jump_to_widget 开头的
        # _drag_guard；箭头命中区在 mousePressEvent 直接吞、不发 clicked，
        # 天然不受 guard 影响。**必须留强引用 self._flick**：过滤器挂在
        # viewport 上，组件被 GC 掉触摸拖动就失效。
        from .flick import FlickScroller
        self._flick = FlickScroller(
            toc_scroll,
            on_drag_begin=self._on_drag_begin,
            on_drag_end=self._on_drag_end)

        # ----「toc | scroll」两栏（TOC 在滚动壳外固定，不随卡片滚走）----
        # [QSplitter 2026-12-01 用户口径「显示不全，增加下分割条吧，可以
        # 拉伸」] 原 QHBoxLayout+setFixedWidth 面板宽度钉死 ⇒ 三级长条目
        # 只能省略号。改 QSplitter：中间分割条可拖，拉宽目录看全条目；
        # 初始宽 = 内容最小宽（右侧卡区不被挤窄，A11l 口径不变）。
        outer = self.page.layout()
        outer.removeWidget(self.scroll_area)
        splitter = QSplitter(Qt.Horizontal)
        splitter.setObjectName("HsfTocSplitter")
        splitter.setHandleWidth(6)
        splitter.setChildrenCollapsible(False)
        splitter.addWidget(toc_scroll)
        splitter.addWidget(self.scroll_area)
        splitter.setStretchFactor(0, 0)
        splitter.setStretchFactor(1, 1)
        splitter.setSizes([toc_scroll.minimumWidth(), 10000])
        splitter.setStyleSheet(
            "QSplitter#HsfTocSplitter::handle { background: transparent; }"
            "QSplitter#HsfTocSplitter::handle:hover,"
            "QSplitter#HsfTocSplitter::handle:pressed"
            " { background: palette(highlight); }")
        # 拖动过程/松手都重算省略号（实时跟手；含面板被拉窄时再收尾）。
        splitter.splitterMoved.connect(lambda _pos, _idx: self._refit_elides())
        outer.addWidget(splitter)
        self.splitter = splitter
        QTimer.singleShot(0, self._refit_elides)

        # 滚动高亮：scrollspy 接在滚动条上（滚动/点击共用 sync_highlight）。
        self.scroll_area.verticalScrollBar().valueChanged.connect(
            self.sync_highlight)
        # [首次同步必须等布局] 页面还没 show/排过版时卡的 y 都是 0 ⇒ 立刻
        # sync 会把最后一条判成 active（旧实现同款坑）。投递事件循环下一拍，
        # 等布局给出真实坐标。
        QTimer.singleShot(0, self.sync_highlight)
        self.sync_visibility()

    def _grouped_cards(self):
        """按组表把卡归组；匹配不到任一组的归「其它」组（放最后）。

        每组 ``[(短名, card, 完整标题), ...]``；一张卡只归**最先**匹配的组
        （组表成员重叠时按顺序取先者，不会重复出现）。
        """
        groups = []
        taken = set()
        for gname, members in self.group_map:
            items = []
            for short, card in self.cards:
                if id(card) in taken:
                    continue
                if card_short(short) in members:
                    items.append((short, card, self._card_full_title(card)))
                    taken.add(id(card))
            # [空组不建按钮] 组表里的组一张卡都没匹配上时，落一个点不开的
            # 空组只会误导（组表与实际卡片漂移的可见信号是「卡进其它组」）。
            if items:
                groups.append((gname, items))
        rest = [(card_short(s), c, self._card_full_title(c))
                for s, c in self.cards if id(c) not in taken]
        if rest:
            groups.append(("其它", rest))
        return groups

    @staticmethod
    def _card_full_title(card):
        tl = getattr(card, "title_label", None)
        return tl.text() if tl is not None else ""

    @staticmethod
    def scan_cards(root_layout):
        """扫布局里的 Card ⇒ ``[(去括号短名, card)]``（旧 _install_toc 口径）。

        只收直接挂在布局上的 Card（section_title/横幅等非卡控件自然跳过）；
        以后加卡自动进目录，不用维护第二份手写清单。
        """
        cards = []
        for i in range(root_layout.count()):
            item = root_layout.itemAt(i)
            w = item.widget() if item is not None else None
            if isinstance(w, Card) and w.title_label is not None:
                cards.append((card_short(w.title_label.text()), w))
        return cards

    @staticmethod
    def _scan_sections(card, max_depth=5):
        """扫卡 body 里的 HsfSectionTitle ⇒ ``[(标题文字, label)]``（视觉序）。

        [怎么扫] 从 card.body（QVBoxLayout）递归下钻，depth ≤ 5 封顶：
        item.widget() 命中 QLabel 且 objectName=="HsfSectionTitle" 收进结果；
        其它 widget 递归它自己的 layout()（模式块=body→块根 QWidget→块内
        VBox→标题，3 层就够，5 层给「行里再套容器」留余量并防异常嵌套绕
        爆）；item.layout()（行布局，无 widget）也下钻。遍历序=布局加入序
        =视觉序。**只认 objectName**（page_base.section_title 统一打点，
        全树 19 处调用自动获得三级条目；弹卡不在页卡 body 里，同名无害）。
        """
        results = []

        def walk(lay, depth):
            if lay is None or depth > max_depth:
                return
            for i in range(lay.count()):
                item = lay.itemAt(i)
                if item is None:
                    continue
                w = item.widget()
                if w is not None:
                    if (isinstance(w, QLabel)
                            and w.objectName() == "HsfSectionTitle"):
                        results.append((w.text(), w))
                    elif depth < max_depth:
                        walk(w.layout(), depth + 1)
                elif depth < max_depth:
                    walk(item.layout(), depth + 1)

        walk(getattr(card, "body", None), 0)
        return results

    # ------------------------------------------------------------------
    #                        一级组：展开/收起
    # ------------------------------------------------------------------
    def toggle_group(self, gname):
        """点一级按钮 ⇒ 只切自己组的二级可见性（其余组状态不变）。

        [收组同步收三级 2026-12-01 复核] 收起组时，组内**已展开**的三级
        小节条目必须一并收起——否则三级悬在已收起的组下（孤儿条目），
        scrollspy/点击仍可达，界面出现"组收了、小节还挂着"的怪态。展开组
        时**不动**三级（各自保持上次的展开态：用户开到哪，回到哪）。
        [一级直达组不参与] 直达组（build 的单卡同名规则）没有可折叠的
        二级条目，clicked 也不接到这里；兜个底——误调只返回，不把直达
        按钮的文本改成「▸/▾ 组名」（它恒显组名）。
        """
        if not self._group_items.get(gname):
            return
        want = not self._expanded.get(gname, False)
        self._expanded[gname] = want
        for name, btn in self._group_buttons:
            if name == gname:
                btn.setChecked(want)
                btn.setText(("▾ " if want else "▸ ") + name)
                break
        for btn in self._group_items.get(gname, ()):
            btn.setVisible(want)
        if not want:
            for short in self._group_cards.get(gname, ()):
                if self._sections_open.get(short):
                    self._set_sections(short, False)

    def group_button(self, gname):
        """按组名取一级按钮（找不到回 None；测试/诊断用）。"""
        for name, btn in self._group_buttons:
            if name == gname:
                return btn
        return None

    def items_of_group(self, gname):
        """某组的二级按钮清单（显示顺序；测试/诊断用）。"""
        return list(self._group_items.get(gname, ()))

    def item_buttons(self):
        """全部二级卡片按钮（显示顺序；测试/诊断用）。

        三级小节条目与**一级直达按钮**（单卡组渲染的一级按钮，见 build）
        都不在其中——它们与二级同存于 ``_buttons``，这里按 objectName 滤出
        纯二级：「item_buttons()=二级卡片按钮」的契约（T0c 断言卡数）不因
        三级/直达引入而变。直达按钮经 group_button()/item_for_short() 取。
        """
        return [btn for _w, btn in self._buttons
                if btn.objectName() not in (SUB_ITEM_OBJ, GROUP_ITEM_OBJ)]

    def item_for_short(self, short):
        """按卡短名取二级按钮（找不到回 None；测试/诊断用）。"""
        return self._items_by_short.get(short)

    def sections_of(self, short):
        """某卡的三级小节按钮清单（显示顺序；测试/诊断用），无小节回 []。

        short 传卡短名或完整卡标题都行（内部按 card_short 归一）。
        """
        return list(self._sections_by_card.get(card_short(short), ()))

    def _set_sections(self, short, want):
        """把某卡小节设成指定开合态（toggle_sections 的单边版）。

        箭头前缀随态换「▾ /▸ 」；状态落 ``_sections_open``；显隐只动该卡
        的三级条目（不碰 checked/滚动位）。toggle_group 收组同步收三级
        复用这里，避免两份字面重复。
        """
        self._sections_open[short] = want
        btn = self._items_by_short.get(short)
        if getattr(btn, "has_sections", False):
            btn.setText(("▾ " if want else "▸ ") + short)
        for sub in self._sections_by_card.get(short, ()):
            sub.setVisible(want)

    def toggle_sections(self, short):
        """点二级按钮左缘箭头 ⇒ 只切该卡小节条目的可见性（其它卡不动）。

        箭头前缀随展开态换「▾ /▸ 」（短名不变）；状态记入
        ``_sections_open``（内存字典，默认全 False=收起，不落盘）。**只动
        显隐**——不碰按钮 checked/滚动位（那是 jump/单选的事）。
        """
        self._set_sections(short,
                           not self._sections_open.get(short, False))

    # ------------------------------------------------------------------
    #                    二级条目：定位 / 高亮 / 显隐
    # ------------------------------------------------------------------
    def set_active(self, active):
        """单选高亮：只有 active 是 checked（旧 _toc_set_active 口径）。"""
        for _card, btn in self._buttons:
            btn.setChecked(btn is active)

    def _open_and_jump(self, short, card):
        """点卡按钮文字区 = 跳卡 + 顺手展开该卡小节（已展开则只跳卡）。

        [为什么 2026-12-01 用户实点反馈改] 左缘 24px 箭头命中区在 QSS
        padding 空白里，「▸」字符本身在 28~40px——用户点箭头字符或点
        卡片名都落进文字区 ⇒ 走 clicked=跳卡，小节永远展不开。现口径：
        **点卡片名 = 跳卡 + 自动展开**（直达一步到位）；纯折叠/展开走
        左缘箭头区（x ≤ ARROW_HIT_W，toggle_sections）。
        """
        if not self._sections_open.get(short):
            self.toggle_sections(short)
        self.jump(card)

    def jump(self, card):
        """点二级条目 ⇒ 滚到对应卡片（留 6px 顶部余量）+ 点亮该条目。"""
        self.jump_to_widget(card)

    def jump_to_widget(self, widget):
        """滚到任意目标控件（二级=卡、三级=小节标题）+ 点亮对应条目。

        卡/小节共用的定位入口：滚动 + 点击保护窗（JUMP_GUARD_S）+ 单选高亮
        同源。**触摸拖动误点抑制**：刚拖完目录（``_drag_guard``）⇒ 这次
        clicked 是合成误点，直接吞（滚动位不动、高亮不动）——口径照
        widgets.NavPanel 的 _nav_drag_guard。箭头命中区不走这里（
        _TocCardButton.mousePressEvent 直接吞了、不发 clicked），天然不受
        guard 影响。
        """
        if os.environ.get("HSF_TOC_TRACE") == "1":
            print("[toc] click widget=%r guard=%s y=%s"
                  % (type(widget).__name__, self._drag_guard,
                     widget.mapTo(self.content, QPoint(0, 0)).y()),
                  flush=True)
        if self._drag_guard:
            # [guard 超时自愈 2026-12-09] 拉闸后 TouchCancel 可能丢掉
            # TouchEnd（flick 层已兜）⇒ 这里再兜一层：guard 超过
            # 600ms 视为失效自动落闸——任何丢事件都不会永久卡死
            # 目录点击（真实合成误点 <几十 ms，不受影响）。
            if time.monotonic() > getattr(self, "_drag_guard_until", 0.0):
                self._drag_guard = False
        self._drag_guard_until = 0.0
        if self._drag_guard:
            # [选中残留根修 2026-12-09 用户「点击不是跳转还是选中导航
            # 树」] 三级/二级条目都是 **checkable** 按钮：clicked 发出
            # 时 Qt 已自动翻转 checked，随后的跳转+单选又被这里的
            # guard 吞掉 ⇒ 被合成误点翻亮的条目 checked 残留（现场
            # 实拍四条同时高亮、页面却停在别处）。⇒ 吞跳转的同时把
            # 全部条目熄灭——「误点不产生任何高亮残留」。
            for _w, _b in self._buttons:
                _b.setChecked(False)
            return
        y = widget.mapTo(self.content, QPoint(0, 0)).y()
        self._guard_until = time.monotonic() + JUMP_GUARD_S
        self.scroll_area.verticalScrollBar().setValue(max(0, y - 6))
        for w, btn in self._buttons:
            if w is widget:
                self.set_active(btn)
                break

    def sync_highlight(self, *_args):
        """按当前滚动位高亮条目（scrollspy；只高亮**当前可见**的条目）。

        候选 = ``_buttons`` 里 isVisible() 的条目——二级与三级天然都含
        （三级收起时不可见，不进候选；收起的组同理——不能点亮看不见的
        东西）。滚到底直接高亮最后一条**可见**条目（末卡顶端可能永远到
        不了参考线）。
        """
        visible = [(c, b) for c, b in self._buttons if b.isVisible()]
        if not visible:
            return
        if time.monotonic() < self._guard_until:
            return
        bar = self.scroll_area.verticalScrollBar()
        top = bar.value()
        active = visible[0][1]
        for card, btn in visible:
            y = card.mapTo(self.content, QPoint(0, 0)).y()
            if y <= top + 8:
                active = btn
        if bar.value() >= bar.maximum() - 2 and bar.maximum() > 2:
            active = visible[-1][1]
        self.set_active(active)

    # ------------------------------------------------------------------
    #              触摸拖动：误点抑制（FlickScroller 回调）
    # ------------------------------------------------------------------
    def _on_drag_begin(self):
        """FlickScroller 判定为拖动 ⇒ 拉起误点闸（松手后还有合成 click）。"""
        if os.environ.get("HSF_TOC_TRACE") == "1":
            print("[toc] drag begin -> guard on", flush=True)
        self._drag_guard = True
        self._drag_guard_until = time.monotonic() + 0.6

    def _on_drag_end(self):
        if os.environ.get("HSF_TOC_TRACE") == "1":
            print("[toc] drag end -> 60ms 落闸", flush=True)
        """松手 ⇒ 60ms 后落闸（覆盖「合成 release → clicked」这段窗口）。

        [250→60 2026-12-09 用户「点了不跳转，时间太长了/等了也不跳」]
        合成误点紧跟松手（<几十 ms）⇒ 60ms 足够覆盖；人手拖完再点
        最快 ~150ms ⇒ 250ms 会把真实点击也吞掉。配合拖动阈值提到
        14px（点击不再被误判成拖动）双管齐下。
        """
        QTimer.singleShot(60, self._drag_guard_clear)

    def _drag_guard_clear(self):
        self._drag_guard = False
        self._drag_guard_until = 0.0

    def sync_visibility(self):
        """窄页隐藏整个目录（页宽 < min_width；由 page.resize/showEvent 调）。"""
        toc_scroll = getattr(self, "toc_scroll", None)
        if toc_scroll is None:
            return
        want = self.page.width() >= self.min_width
        if toc_scroll.isVisible() != want:
            toc_scroll.setVisible(want)

    def _refit_elides(self, *_args):
        """按目录面板**实际宽度**重算三级条目的省略号（拖动/首拍调用）。

        [为什么动态 2026-12-01 用户「显示不全，增加下分割条吧」] 初始面板
        宽 = 内容最小宽（右侧卡区不被挤窄，A11l 口径）⇒ 长条目（"自动循环
        （组合模式「自动」）"）只能省略号收尾；面板改 QSplitter 可拉伸 ⇒
        拖宽后按新宽度重算——放得下就显示完整，拖窄再收尾。完整标题始终
        在 tooltip。
        """
        toc = getattr(self, "toc_scroll", None)
        if toc is None or not self._elide_items:
            return
        w = toc.viewport().width()
        if w <= 0:
            return
        # 视口宽 - 布局左右内边距 12 - 三级缩进 48 - 按钮右 padding 12 - 余量 4
        avail = max(40, w - 76)
        for sub, text in self._elide_items:
            elided = QFontMetrics(sub.font()).elidedText(
                text, Qt.ElideRight, avail)
            if elided != sub.text():
                sub.setText(elided)

    def panel_visible(self):
        """目录面板当前是否可见（测试/诊断用）。"""
        toc_scroll = getattr(self, "toc_scroll", None)
        return bool(toc_scroll is not None and toc_scroll.isVisible())
