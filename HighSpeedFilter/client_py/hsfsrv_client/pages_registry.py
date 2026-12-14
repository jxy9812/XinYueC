# -*- coding: utf-8 -*-
"""页面注册表：页索引 / 页名 / 导航树（与 C 端 HsfPages.h 逐项对齐）。

**页序与导航树必须与 C 端完全一致** —— 这是「界面对齐」的一部分：
同一份操作手册、同一个页面编号要能对应上。

[2026-11-13 用户定案「三页合并」] 原 18 页里的「悬浮窗设置(16)」「窗口设置(17)」
两页内容并入「本地设置(13)」，页号 16/17 从注册表与导航树删除 ⇒ **16 页
（0..15）**。其余页号一律不变（页号是操作手册契约，不许重排）。

[2026-11-22 用户定案「水质与流量拆成两页」] 页 6 改为**水质**（两台浊度仪 +
浊度趋势），流量计/进水泵/流量趋势挪到**页 18「流量」**（页号**追加末尾、
不重排既有页**）。**C 端未拆**（仍是一页 HsfMonitorFlowMeter），本页仅
Python 客户端 + web 有 ⇒ 跨端页数差异多这一项。

[2026-12-10 用户定案「远端设置拆成 6 页」] 原页 14（RemoteSettingsPage，
12 张卡 / 500+ 控件 / 板端构建 14.8s）按 `settings_toc.REMOTE_GROUPS` 拆成
**6 个独立页 19~24**（页号追加末尾、不重排既有 0..18）；页 14 保留页号与
名字「远端设置」，行为改成**「选择子项」菜单页**（与 PAGE_SETTINGS_MENU(12)
同款），6 个新页是它的子项。「**导航树 child_of 是父节点下标**」这层契约
在三级页上第一次用到（19~24 → 15「远端设置」节点 → 14），`category_of`
因此改成按 child_of **直接下标取**（旧实现反查顶层节点，三级页会落空）。
C 端未拆 ⇒ 跨端页数差异再增 6 项。
"""

# ============================================================================
#                              页索引
# ============================================================================

PAGE_HOME = 0
PAGE_MENU = 1
PAGE_MONITOR_MENU = 2
PAGE_MONITOR_DIGITAL = 3
PAGE_MONITOR_ANALOG = 4
PAGE_MONITOR_VFD = 5
#: [2026-11-22 用户定案「水质与流量拆成两页」] 页 6 = **水质**
#: （两台浊度仪 + 浊度趋势）；页 18 = **流量**（电磁流量计 + 进水泵 +
#: 流量趋势）。页号**追加在末尾、不重排既有页**（页号是操作手册契约）。
PAGE_MONITOR_WATER = 6
#: 历史名兼容别名（旧代码/测试里 `PAGE_MONITOR_FLOWMETER` 指的就是
#: 「水质监测」那一页，页号 6）。新代码请用 `PAGE_MONITOR_WATER` /
#: `PAGE_MONITOR_FLOW`；别名保留只为不打断既有调用点。
PAGE_MONITOR_FLOWMETER = PAGE_MONITOR_WATER
PAGE_MONITOR_VALVE = 7
PAGE_DATA_MENU = 8
PAGE_DATA_HISTORY = 9
PAGE_DATA_LOG = 10
PAGE_DATA_ALARM = 11
PAGE_SETTINGS_MENU = 12
PAGE_SETTINGS_LOCAL = 13
PAGE_SETTINGS_REMOTE = 14
PAGE_SETTINGS_NETWORK = 15
#: [2026-11-13 用户定案「三页合并」] 原「悬浮窗设置(16) / 窗口设置(17)」两页
#: 的内容**全部并入** PAGE_SETTINGS_LOCAL（13），这两个页号从注册表与导航树
#: 删除。**其余页号一律不变**（页号是操作手册契约）。
#:
#: [2026-11-16 用户定案「网页服务拆成独立 Web 设置页」] 追加
#: **16 = Web 设置**（网页服务开关/端口 + 远程访问域名/端口 + 扫码直达）。
#: 页号**追加在末尾、不重排既有页**（0..15 的契约不变）。
#: **此页仅 Python 客户端有**：C 端不实现（用户口径「就只在 python 客户端
#: 实现」）⇒ 跨端同形断言的容许差异只此一项（锁在客户端回归 §34）。
PAGE_SETTINGS_WEB = 16
#: [2026-11-19 相机页] **17 = 相机**（设备组下）。页号**追加末尾、不重排**
#: （页号是操作手册契约）。**三端都有**（与「Web 设置」不同，那页只有
#: Python 客户端有）。
PAGE_MONITOR_CAMERA = 17
#: [2026-11-22 水质/流量拆分] **18 = 流量**（设备组下，页号追加末尾）。
#: 页 6 改为「水质」（只留两台浊度仪与浊度趋势），原页 6 里的电磁流量计、
#: 进水泵与流量趋势挪到本页。**C 端未拆**（C 端仍是单页 HsfMonitorFlowMeter）
#: ⇒ 本页仅 Python 客户端 + web 有；跨端页数差异多这一项（见回归 §B）。
PAGE_MONITOR_FLOW = 18

#: [2026-12-10 用户定案「远端设置拆成 6 页」] 原第 14 页（RemoteSettingsPage，
#: 12 张卡 / 500+ 控件 / 板端构建 14.8s）按 settings_toc.REMOTE_GROUPS 的
#: 六个导航组拆成 6 个独立页，页号**追加在末尾 19~24、不重排既有 0..18**
#: （页号是操作手册契约）。
#:
#: 页 14「远端设置」**保留页号与名字**，行为改成「选择子项」菜单页
#: （SubMenuPage，与 PAGE_SETTINGS_MENU(12) 同款），6 个新页作为它的子项：
#: 导航树里 child_of 指向「远端设置」节点、SUBMENU_ENTRIES[14] 列这 6 项。
#:
#: 卡归属严格按 settings_toc.REMOTE_GROUPS（**导航组即页**，用 Card 标题
#: 去括号短名）：
#:   运行控制     运行模式 / 自动运行 / 自动模式配置 / 连接信息
#:   采集与显示   采集配置 / 模拟量与显示
#:   运行保护     水路保护 / 温度与设备保护
#:   设备参数     相机 / 变频器参数 / 加药流量计参数
#:   数据存储     数据存储（SQLite：历史/日志/报警）
#:   账户         登录策略（账号）
#: 仅 Python 客户端拆（C 端仍是单页 HsfSettingsRemote）⇒ 跨端页数差异
#: 再增 6 项。
PAGE_SETTINGS_REMOTE_RUN = 19
PAGE_SETTINGS_REMOTE_COLLECT = 20
PAGE_SETTINGS_REMOTE_PROTECT = 21
PAGE_SETTINGS_REMOTE_DEVICE = 22
PAGE_SETTINGS_REMOTE_STORAGE = 23
PAGE_SETTINGS_REMOTE_ACCOUNT = 24
PAGE_COUNT = 25

#: 页名（标题栏/状态栏/导航同源）。与 C 端 kHsfPageNames 逐项一致。
PAGE_NAMES = [
    "主界面",
    "主菜单",
    "设备",
    "数字量",
    "模拟量",
    # [2026-11-05 现场口径] 这路设备驱动的是**搅拌泵**。页名按工艺用途叫
    # 「搅拌泵」，设备**类别**仍是变频器（首页"类型"列显示变频器）——
    # 操作员关心的是"哪个泵在转"，而不是"用的是什么调速器"。
    "搅拌泵",
    # [2026-11-22] 页 6 只留水质（浊度×2）；流量计/进水泵/流量趋势移到页 18。
    "水质",
    "电动球阀",
    "数据",
    "历史数据",
    "日志",
    "报警",
    "设置",
    "本地设置",
    "远端设置",
    "网络设置",
    # [2026-11-16] 仅 Python 客户端（C 端无此页，见 PAGE_SETTINGS_WEB 的注）。
    "Web 设置",
    # [2026-11-19] 相机页（设备组下；三端都有）。
    "相机",
    # [2026-11-22] 流量页（设备组下；页号 18，追加末尾，仅 Python 客户端
    # + web；C 端未拆）。
    "流量",
    # [2026-12-10 远端设置拆 6 页] 页号追加末尾 19~24、顺序同
    # settings_toc.REMOTE_GROUPS（不重排既有 0..18）。
    "运行控制",
    "采集与显示",
    "运行保护",
    "设备参数",
    "数据存储",
    "账户",
]

#: 导航树 (caption, page_index, child_of)。
#: page_index < 0 表示纯分组标题（不可点）；child_of 为父节点下标，-1 顶层。
#: 共享节点顺序与 C 端 kHsfNavTree 一致；本端另有「Web 设置」「相机」
#: 「流量」扩展项（C 端未实现，见各常量注释）。
NAV_TREE = [
    ("主界面",     PAGE_HOME,               -1),
    ("设备",       PAGE_MONITOR_MENU,       -1),
    ("数字量",     PAGE_MONITOR_DIGITAL,     1),
    ("模拟量",     PAGE_MONITOR_ANALOG,      1),
    ("搅拌泵",     PAGE_MONITOR_VFD,         1),
    ("水质",       PAGE_MONITOR_WATER,       1),
    # [2026-11-22 用户定案] 流量页插在水质之后、电动球阀之前；后续节点
    # （电动球阀/相机/数据组/设置组及其子项）的下标随之各后移一位。
    ("流量",       PAGE_MONITOR_FLOW,        1),
    ("电动球阀",   PAGE_MONITOR_VALVE,       1),
    # [2026-11-19 用户口径「相机界面应该放设备菜单下」] 相机条目挂设备组
    # **末位**（显示顺序随 NAV_TREE；页号 17 是追加契约不受影响）。
    ("相机",       PAGE_MONITOR_CAMERA,      1),
    ("数据",       PAGE_DATA_MENU,          -1),
    ("历史数据",   PAGE_DATA_HISTORY,        9),
    ("日志",       PAGE_DATA_LOG,            9),
    ("报警",       PAGE_DATA_ALARM,          9),
    ("设置",       PAGE_SETTINGS_MENU,      -1),
    ("本地设置",   PAGE_SETTINGS_LOCAL,     13),
    ("远端设置",   PAGE_SETTINGS_REMOTE,    13),
    # [2026-12-10 远端设置拆 6 页] 6 个子页挂在「远端设置」(下标 15) 下。
    # **保留在 NAV_TREE 里**（`category_of` / 面包屑 / 页数断言都要用它们），
    # 但渲染时被 `NAV_HIDDEN_PAGES` 过滤掉 ⇒ 左侧主导航里看不到，层级由
    # 「设置 → 远端设置 → 六个大卡」承接（用户口径「主导航不应该显示，
    # 因为层级不对」）。
    ("运行控制",   PAGE_SETTINGS_REMOTE_RUN,     15),
    ("采集与显示", PAGE_SETTINGS_REMOTE_COLLECT, 15),
    ("运行保护",   PAGE_SETTINGS_REMOTE_PROTECT, 15),
    ("设备参数",   PAGE_SETTINGS_REMOTE_DEVICE,  15),
    ("数据存储",   PAGE_SETTINGS_REMOTE_STORAGE, 15),
    ("账户",       PAGE_SETTINGS_REMOTE_ACCOUNT, 15),
    ("网络设置",   PAGE_SETTINGS_NETWORK,   13),
    # [2026-11-16] 网页服务从本地设置拆出的独立页（仅 Python 客户端）。
    ("Web 设置",   PAGE_SETTINGS_WEB,       13),
]

#: 不渲染进左侧主导航的页（子项只从上级页的「选择子项」卡进入）。
#:
#: [2026-12-10 用户「在主导航不应该显示，因为层级不对」] NAV_TREE 的
#: child_of 只有**一级缩进**语义（-1 顶层 / >=0 二级），表达不了「设置 →
#: 远端设置 → 运行控制」这种三级；把 6 个远端子页按 child_of=15 塞进
#: NAV_TREE 时，它们会与「网络设置」「Web 设置」并排显示（用户截图实见）
#: ⇒ 层级语义错。这些页**保留注册表与导航树节点**（`menu_page_for` /
#: `category_of` / 面包屑 / 页数断言都要用），只在这一处声明「渲染时跳过」。
#: 进入路径唯一：设置 → 远端设置 → 六个大卡。
NAV_HIDDEN_PAGES = frozenset((
    PAGE_SETTINGS_REMOTE_RUN,
    PAGE_SETTINGS_REMOTE_COLLECT,
    PAGE_SETTINGS_REMOTE_PROTECT,
    PAGE_SETTINGS_REMOTE_DEVICE,
    PAGE_SETTINGS_REMOTE_STORAGE,
    PAGE_SETTINGS_REMOTE_ACCOUNT,
))


def nav_tree_visible(tree=None):
    """过滤掉 `NAV_HIDDEN_PAGES` 的导航树（左侧 NavPanel 用这一份）。"""
    src = NAV_TREE if tree is None else tree
    return [(cap, page, parent) for cap, page, parent in src
            if page not in NAV_HIDDEN_PAGES]

#: 主菜单页的条目（C 端 HsfMainMenu 同款三大分类入口 + 主界面）。
#: [2026-11-22 用户定案「切换到菜单页后主界面没有在菜单上打不开了」]
#: 菜单页模式会隐藏左侧导航树 ⇒ 主菜单必须自带「主界面」入口，否则
#: 回不到首页（导航树档不受影响，多一个入口也可直达）。
MAIN_MENU_ENTRIES = [
    ("主界面", PAGE_HOME, "\u2302"),            # ⌂
    ("设备", PAGE_MONITOR_MENU, "\u25A4"),     # ▤
    ("数据", PAGE_DATA_MENU, "\u2263"),        # ≣
    ("设置", PAGE_SETTINGS_MENU, "\u2699"),    # ⚙
]

#: 各子菜单页的条目（与导航树子节点同源）。
SUBMENU_ENTRIES = {
    PAGE_MONITOR_MENU: [
        ("数字量", PAGE_MONITOR_DIGITAL),
        ("模拟量", PAGE_MONITOR_ANALOG),
        ("搅拌泵", PAGE_MONITOR_VFD),
        ("水质", PAGE_MONITOR_WATER),
        # [2026-11-22] 流量页（页 18，追加末尾）。
        ("流量", PAGE_MONITOR_FLOW),
        ("电动球阀", PAGE_MONITOR_VALVE),
        # [2026-11-19] 相机页。
        ("相机", PAGE_MONITOR_CAMERA),
    ],
    PAGE_DATA_MENU: [
        ("历史数据", PAGE_DATA_HISTORY),
        ("日志", PAGE_DATA_LOG),
        ("报警", PAGE_DATA_ALARM),
    ],
    PAGE_SETTINGS_MENU: [
        ("本地设置", PAGE_SETTINGS_LOCAL),
        ("远端设置", PAGE_SETTINGS_REMOTE),
        ("网络设置", PAGE_SETTINGS_NETWORK),
        # [2026-11-16] 仅 Python 客户端（C 端无此页）。
        ("Web 设置", PAGE_SETTINGS_WEB),
    ],
    # [2026-12-10 远端设置拆 6 页] 页 14 自身变成「选择子项」菜单页，
    # 条目 = 6 个拆出来的子页（顺序 = PAGE_NAMES / REMOTE_GROUPS）。
    PAGE_SETTINGS_REMOTE: [
        ("运行控制", PAGE_SETTINGS_REMOTE_RUN),
        ("采集与显示", PAGE_SETTINGS_REMOTE_COLLECT),
        ("运行保护", PAGE_SETTINGS_REMOTE_PROTECT),
        ("设备参数", PAGE_SETTINGS_REMOTE_DEVICE),
        ("数据存储", PAGE_SETTINGS_REMOTE_STORAGE),
        ("账户", PAGE_SETTINGS_REMOTE_ACCOUNT),
    ],
}


def page_name(index):
    if 0 <= index < len(PAGE_NAMES):
        return PAGE_NAMES[index]
    return "?"


def category_of(index):
    """取该页所属的**最近上级菜单页**（用于状态栏/面包屑/☰）。

    · 顶层页（child_of == -1）⇒ 自身；
    · 二级页（如数字量，child_of=1 指「设备」节点）⇒ 父节点的页号
      （2/8/12 三个子菜单页）——**行为与旧实现逐项相同**；
    · 三级页（[2026-12-10 远端设置拆 6 页] 19~24 的 child_of=15 指
      「远端设置」节点，而 14 自己又是「设置」的子项）⇒ 父节点页号
      **14**——14 本身就是「选择子项」菜单页（与 12 同款）⇒ ☰ 从
      19~24 回 14，再点 ☰ 从 14 回主菜单（menu_page_for 的两级链）。

    [为什么不再用 `NAV_TREE.index(...)` 反查] child_of 的契约就是
    **父节点下标**（见 NAV_TREE 注释），直接下标取即可；旧实现绕
    一层 index() 等价但只为顶层父节点成立（父节点自己是子项时反查
    落空 ⇒ 三级页恒 -1 ⇒ ☰ 直接跳主菜单，跳过「远端设置」这一级）。
    """
    for _caption, page, child_of in NAV_TREE:
        if page == index:
            if child_of < 0:
                return page
            if 0 <= child_of < len(NAV_TREE):
                return NAV_TREE[child_of][1]
            return -1
    return -1


def menu_page_for(index):
    """☰「菜单页」模式要打开的页：当前页所属**分类的子菜单页**。

    · 设备/数据/设置下的页（如数字量）⇒ 对应子菜单页（「设备 选择子项」）；
    · 已在子菜单页（2/8/12/14）⇒ 主菜单页 1（再点 ☰ 是"返回上一级"）；
    · 远端设置的 6 个子页（19~24）⇒ 14「远端设置 选择子项」（其父节点，
      见 category_of 的三级说明；14 自己再按上一条回主菜单）；
    · 主界面/主菜单/未知页 ⇒ 主菜单页 1。
    """
    if index in SUBMENU_ENTRIES:
        return PAGE_MENU
    cat = category_of(index)
    if cat in SUBMENU_ENTRIES:
        return cat
    return PAGE_MENU

