/* -*- coding: utf-8 -*-
 * 页 14 远端设置：运行模式/自动运行/自动模式配置（含自动循环）/连接信息/
 * 采集配置/运行保护（含智能执行器小节，2026-12-03 并入）/数据存储/
 * 登录策略/变频器参数。
 *
 * [对齐参考 RemoteSettingsPage]（client_py/hsfsrv_client/pages_other.py:4783）
 * 逐卡移植；数据面走 /api/mode（0x0105 轮询）与 /api/config（0x0116/0x0117）。
 *
 * [必须守住的三条参考纪律]
 *   1. **局部应答只刷新自己那一节**（参考 _populate 2026-11-10 实锅）：
 *      应答带哪节铺哪节；「应用登录策略」的应答只带 login 节 ⇒ 采集/存储/
 *      auto 卡**不得**被冲回缺省；storageDbPath/storageStats 只在应答
 *      确实带了这两个键时才刷新用量行。
 *   2. **模式切换 ≠ 启动自动运行**：两张卡两组按钮；切模式只是授权
 *      （「自动模式 · 已停止」），启动要再按一次「启动自动运行」。
 *   3. **自动模式配置 + 自动循环 = 一张卡、一个应用按钮**（2026-11-12
 *      用户定案）：同一份 auto 配置节一次下发 {modes, cycle, lights,
 *      valvePid}（lights = 按钮灯闪烁「亮/灭」毫秒，2026-11-24；
 *      valvePid = 全局调节阀 PID，2026-12-09）。
 *
 * [变频器参数 2026-11-18] 数据面走 /api/vfd/params（0x011B 转发）：显示值
 * 一律是**服务端从驱动器回读**的工程值（应答 params[].value）——绝不显示
 * 提交值；写后用应答的 params 刷新（「已写入并回读确认」才算成功）。读 =
 * 登录即可；写 = 管理员（RunLocked 由服务端终审，err 原样显示）。
 *
 * [权限] 无 PERM_ACCOUNT_ADMIN ⇒ 配置卡整体置灰（改了也应用不上）；
 * 模式/自动按钮分别按 PERM_MODE_SWITCH / PERM_AUTO_CONTROL，后端仍终审。
 *
 * [动作三态终态] 每个 POST 都过 withTimeout 闸（12s）：成功 / 失败 / 超时
 * 三选一落到状态行，不许停在「正在…」（浏览器 fetch 无内置超时，网页服务
 * 器半开时 await 会永远挂着）。
 */
(function () {
  "use strict";
  var HSF = (window.HSF = window.HSF || {});

  /* ---- 目录分组（2026-11-30 二级折叠目录；2026-12-03 目录重排）----
   * 一级 = 功能分组，二级 = 卡片；按卡片标题**精确**匹配（不依赖顺序），
   * 匹配不到的卡由 settings_toc.js 归入「其它」组放最后。卡片清单见
   * mountPage 里的 tocItems（10 张，两组必须同步维护）。
   * [2026-12-03 重排] 「数据保护」一级组删除；「运行保护」「数据存储」
   * 两卡升为一级直达（单卡组且组名==卡名 ⇒ settings_toc.js 渲染成
   * 直达按钮，不走折叠）。 */
  /* [加药搅拌泵 2026-12-07 用户口径] 启动设备多选补「加药搅拌泵」。
   * dosingStirPump = PumpBank index 1 的 DO 泵（IO 直控），照 inletPump
   * （进水泵 DO6）的先例；不是 stirPump 那台变频器调速泵——两台并存。
   * 上游 proto.AUTO_DEVICES 尚未加该 id ⇒ 服务端 registry.autoDevices
   * 不带它，纯吃回显的多选会整项缺失 ⇒ 前端补一条本地兜底（服务端
   * 将来加了同名 id 则不重复；**缺省不勾**：勾选态全由配置回显驱动，
   * 配置无该 id 即不勾）。服务端 SET/落盘对未知设备 id 是静默丢弃
   * （app.py/config.py 同口径）⇒ 上游未落地期间勾它再保存会被丢弃
   * ——已知且可接受。 */
  var DOSING_STIR_PUMP = { id: "dosingStirPump", name: "加药搅拌泵" };
  /* [计量泵 2026-12-12] autoDevices 三端同源：server/client proto 已在
   * AUTO_DEVICES 尾部追加 dosingPump；网页端按同款本地兜底合并，
   * 顺序与三端一致（dosingStirPump 之后）。 */
  var DOSING_PUMP = { id: "dosingPump", name: "加药计量泵" };

  /** 设备清单合并：registry.autoDevices 末尾补 dosingStirPump / dosingPump
   * （已有则不重复，保持三端同序）。纯函数，webui_check 抠出来 node 直跑。 */
  function mergeDosingStirPump(devs) {
    var list = (devs || []).filter(function (d) {
      return d && typeof d.id === "string" && typeof d.name === "string";
    });
    [DOSING_STIR_PUMP, DOSING_PUMP].forEach(function (extra) {
      var has = list.some(function (d) { return d.id === extra.id; });
      if (!has) list = list.concat([extra]);
    });
    return list;
  }

  /* [禁用设备快照 2026-12-18] 自动模式（单模式块 + 循环实例）「启动设备」
   * 的可选清单按配置的设备启停过滤（用户口径「禁用的设备不出现在可选
   * 列表」）。这里存**最近一次 GET 应答**里带过的两节（缺键不覆盖——局
   * 部应答不冲，与 svConfigSeen 同一纪律）；没有快照 = 全部可选（旧口径）。
   * 判定口径与桌面 `_auto_disabled_devices` 逐值同源：
   *   · dosingValve: collect.dosingValveEnabled **显式 false** → 禁用
   *     （缺键 = 老服务端/未配 → 可选）；
   *   · dosingPump:  collect.dosingPumpEnabled 显式 false → 禁用；
   *   · inletValve:  smart_valves.items 到过且**启用台数为 0**（现场只有
   *     一台进水调节阀）→ 禁用；items 缺席/空表 = 没数据 → 可选；
   *   · 其余（valve1..6/stirPump/inletPump/dosingStirPump）无启用开关
   *     → 恒可选。 */
  var autoDisSnap = { collect: null, svItems: null };

  function autoDisabledDevices() {
    var out = [];
    var c = autoDisSnap.collect;
    if (c) {
      if (c.dosingValveEnabled === false) out.push("dosingValve");
      if (c.dosingPumpEnabled === false) out.push("dosingPump");
    }
    var items = autoDisSnap.svItems;
    if (Array.isArray(items) && items.length &&
        !items.some(function (it) {
          return it && typeof it === "object" && it.enabled !== false;
        })) {
      out.push("inletValve");
    }
    return out;
  }

  var REMOTE_TOC_GROUPS = [
    ["运行控制", ["运行模式", "自动运行", "自动模式配置", "连接信息"]],
    ["采集与显示", ["采集配置", "模拟量与显示"]],
    ["运行保护", ["水路保护", "温度与设备保护"]],
    ["数据存储", ["数据存储"]],
    ["设备参数", ["相机", "变频器参数", "加药流量计参数",
                  "加药计量泵参数"]],
    ["账户", ["登录策略"]],
  ];

  /* ---- 远端设置拆 6 页（2026-12-11，对齐桌面 pages_registry）----
   * [页号契约] 19~24 **追加在末尾、不重排既有 0..18**（页号是操作手册
   * 契约，与桌面 Python 客户端逐号一致）。
   * [页 14 保留] 页 14「远端设置」页号与名字不变，行为改成「选择子项」
   * 菜单页（6 个大卡入口 ⇒ 本表的 6 个页）。
   * [卡归属] 严格按 REMOTE_TOC_GROUPS 的**导航组即页**（用卡片标题
   * label 精确匹配，与桌面 settings_toc.REMOTE_GROUPS 同口径）：
   *   运行控制   运行模式 / 自动运行 / 自动模式配置 / 连接信息
   *   采集与显示 采集配置 / 模拟量与显示
   *   运行保护   水路保护 / 温度与设备保护
   *   设备参数   相机 / 变频器参数 / 加药流量计参数 / 加药计量泵参数
   *   数据存储   数据存储
   *   账户       登录策略
   * [不复制 5793 行] 六页共用**同一份** mountPage(host, ctx, cards, …)：
   * cards = null 全建（向后兼容），cards = label 数组只建这些卡（守卫见
   * mountPage 的 want()）。 */
  var REMOTE_PAGES = [
    { page: 19, title: "运行控制",
      subtitle: "服务端运行模式与连接信息",
      cards: ["运行模式", "自动运行", "自动模式配置", "连接信息"] },
    { page: 20, title: "采集与显示",
      subtitle: "采集设备、周期、串口与模拟量显示",
      cards: ["采集配置", "模拟量与显示"] },
    { page: 21, title: "运行保护",
      subtitle: "空管、压差、超温与执行器/掉线保护",
      cards: ["水路保护", "温度与设备保护"] },
    { page: 22, title: "设备参数",
      subtitle: "相机、变频器铭牌、加药流量计标定与计量泵参数",
      cards: ["相机", "变频器参数", "加药流量计参数",
              "加药计量泵参数"] },
    { page: 23, title: "数据存储",
      subtitle: "落盘开关、周期、容量上限与满额策略",
      cards: ["数据存储"] },
    { page: 24, title: "账户",
      subtitle: "匿名登录、同账并发与会话上限",
      cards: ["登录策略"] },
  ];

  /* [拆卡 2026-12-05] 「模拟量与显示」卡管的 collect 键：该卡单独应用时
   * 只发这些键（服务端 collect 节支持部分键）。 */
  var ANALOG_DISPLAY_KEYS = {};
  [
    "pressSource",
    "pressChannel", "pressLowMpa", "pressHighMpa", "pressBelow4Valid",
    "tempChannel", "tempLowC", "tempHighC", "tempBelow4Valid",
    "press1Channel", "press1LowMpa", "press1HighMpa", "press1Below4Valid",
    "press2Channel", "press2LowMpa", "press2HighMpa", "press2Below4Valid",
    "turbidity1RangeMin", "turbidity1RangeMax",
    "turbidity2RangeMin", "turbidity2RangeMax",
    "temphumTempLowC", "temphumTempHighC",
    "vfdSpeedRangeMin", "vfdSpeedRangeMax",
    "vfdMotorTempRangeMin", "vfdMotorTempRangeMax",
    "turbidity1GradientEnabled", "turbidity2GradientEnabled",
    "temphumTempGradientEnabled", "vfdSpeedGradientEnabled",
    "vfdMotorTempGradientEnabled", "pressGradientEnabled",
    "press1GradientEnabled", "press2GradientEnabled",
  ].forEach(function (k) { ANALOG_DISPLAY_KEYS[k] = true; });

  /* ---- 与 webui proto.py 同值的界面常量（下拉文案/缺省/范围） ---- */
  var STORAGE_POLICIES = [
    ["ring", "循环覆盖（删最旧，长期无人值守）"],
    ["stop", "到限停写（保留已有数据，只读）"],
    ["rotate", "分段滚动（写满换文件，按段归档）"],
  ];
  var STORAGE_POLICY_HINTS = {
    ring: "库满时删最旧的整段数据（三表同一时间线），磁盘占用封顶在上限。" +
          "适合长期无人值守。",
    stop: "库满后停止入库，已有数据原样保留只读。适合宁可丢新数据也" +
          "不能丢历史取证的场合。",
    rotate: "库满后改名归档成带时间戳的分段文件并另起新库，只保留最近" +
            "N 段。单段上限 = 总上限 / 段数。",
  };
  var HISTORY_TRIGGERS = [
    ["always", "持续采集入库（与自动模式无关）"],
    ["auto", "仅自动运行时入库（停机期间不记）"],
  ];
  var PRESS_COMPARE = [["gt", "大于阈值时切换"], ["lt", "小于阈值时切换"]];
  /* [换相策略 2026-11-14 用户定案] 切到本模式时，阀门切换（真机行程
     ~9s）期间该泵怎么处理——**逐泵**可配（现场常见：搅拌泵要保持运行，
     进水泵可以先停）：
       stopRestart 先停再启（保持既有逻辑，缺省）
       carry      保持上一模式状态（换相途中不动它）
       direct     直接切到当前模式状态（换相立即按本模式启停）
     与 server_py/client_py 的 proto.AUTO_SWITCH_POLICIES 逐值同步。 */
  var SWITCH_POLICIES = [
    /* [文案从简 2026-11-14] 桌面端同款：长文案会把两个下拉撑得一行放不下
       ⇒ 改成短文案，完整含义放在 title/tooltip 里（两端一致）。 */
    ["stopRestart", "先停再启"],
    ["carry", "保持上一模式"],
    ["direct", "直接切到当前模式"],
  ];
  var SWITCH_DEF = "stopRestart";
  /* [统计归属 2026-12-01 用户定案「流量计卡改产水量/清洗量」] 每个循环实例
     运行期间的水量计入哪一项：produce=产水量 / clean=清洗量 / none=不统计。
     服务端据此在流量计帧里下发 produceTotal/cleanTotal（m³），并作为历史
     表「产水量(m³)/清洗量(m³)」两列的数据源。
     与 server_py/client_py 的 proto.AUTO_STAT_MODES 逐值同步。 */
  var STAT_MODES = [
    ["produce", "计入产水量"],
    ["clean", "计入清洗量"],
    ["none", "不统计"],
  ];
  /** 统计归属缺省值：产水 ⇒ 产水量；反洗/顺洗 ⇒ 清洗量；其它（放水/未知）
   *  ⇒ 不统计。只用于界面缺省/老服务端缺键回显（服务端是事实源）。 */
  function statModeDef(modeId) {
    if (modeId === "produce") return "produce";
    if (modeId === "backwash" || modeId === "rinse") return "clean";
    return "none";
  }
  /** 统计归属值是否合法（produce/clean/none）；非法/缺键 ⇒ false
   *  （回显时回 mode 推导的缺省，提交只发三值之一）。 */
  function isStatMode(v) {
    return v === "produce" || v === "clean" || v === "none";
  }
  /* [相机三键 2026-11-21 三端对齐补洞] 与 webui proto.py（与 client_py
   * proto.py 逐值同步）的 CAMERA_TRANSPORT / CAMERA_CODEC / CAMERA_HW
   * 三组常量同值。
   * 桌面端 RemoteSettingsPage 的「传输/编码/本端解码」三个下拉也用这三项；
   * 文案照桌面端逐字抄（长含义进 title，别撑破一行）。 */
  var CAM_TRANSPORTS = [
    ["stream", "画面直传（服务端不解码，20fps）"],
    ["jpeg", "JPEG 转发（旧路，排查兜底）"],
  ];
  var CAM_CODECS = [
    ["h264", "H.264（全端可解）"],
    ["h265", "H.265（带宽减半，需终端支持）"],
  ];
  var CAM_HW_DECODES = [
    ["auto", "解码自动（优先 GPU 硬解）"],
    ["on", "强制 GPU 硬解"],
    ["off", "强制软解"],
  ];
  /* [自动循环 · 实例化契约 2026-11-26 用户定案] 与 server_py/client_py 的
     proto 逐值同步（三端同口径，本页只是把同一份契约画出来）：
       · cycle.instances = **有序数组**，每个元素一个「模式实例」对象；
         顺序＝循环顺序，第一个＝起始实例，末位回绕首位；
       · **同一模式可重复出现多次**（例：两段产水夹一段反洗）——实例之间
         互不相干，各自带全套参数（触发条件/设备/转速/方向/加速度/阀复位/
         换相策略）；
       · 实例键（协议面 camelCase，逐字与 server_py/client_py proto 同值）：
         mode / devices / pressEnabled / pressThreshold / pressCompare /
         press1Enabled / press1Threshold / press1Compare / press2 三键 /
         timerEnabled / timerMinutes / stirRpm / stirReverse /
         stirAccelRpmS / resetValvesOnStop / resetValvesOnEstop /
         stirSwitchPolicy / inletSwitchPolicy /
         pressHoldMs / press1HoldMs / press2HoldMs / turb1HoldMs /
         turb2HoldMs。
     [旧键（cycleModes/stageCfg/六扁平键）不再是提交面] 服务端把它们降级为
     **派生兼容视图**（GET 会回、SET 写穿到对应实例）⇒ 本页只发
     {enabled, instances}；GET 缺 instances（老服务端）⇒ 用旧键派生视图
     合成**只读**显示（不可编辑、不进载荷——老服务端对未知键整包拒）。
     [每实例四触发全关 ⇒ 服务端整包拒] 新建实例缺省带「定时 10 分钟」
     （与 CYCLE_STAGE_DEF_GEN 同值）⇒ 用户不动也是合法配置。 */
  var CYCLE = {
    enabledDef: true, pressDef: 0.5, pressMax: 10.0,
    compareDef: "gt",
    minMinutes: 1, maxMinutes: 1440,
    /* [持续（秒）2026-12-01 用户「瞬时误差值不该触发切换」] 五个模拟量
       触发（压差/进水压力/出水压力/进水浊度/出水浊度）各自可配「条件
       连续满足达到设定时长才切相」。界面单位**秒**、协议键
       pressHoldMs 等五键单位**毫秒**（提交 ×1000）；0=立即（缺省，
       既有无去抖口径）。范围与 server_py proto 同值：
       0~CYCLE.holdMaxS 秒 ⇔ proto.AUTO_CYCLE_HOLD_MS_MAX=600000ms。 */
    holdMaxS: 600,
    /* [顶层总循环次数 2026-11-27 用户「自动循环模式，远端设置中顶层的也
       支持下循环次数，支持一直循环，或指定循环次数后停止」] 协议键
       cycle.topRepeat（配置文件 top_repeat）：0=一直循环（缺省，保持既有
       行为）；N>=1=展开计划完整跑完 N 轮后自动停止。范围/缺省与三端 proto
       同值（AUTO_CYCLE_TOP_REPEAT_MIN/MAX/DEF）。 */
    topRepeatDef: 0, topRepeatMin: 0, topRepeatMax: 999,
  };
  /* [压力1/压力2 显示名常量] 与 server_py/client_py proto 的
     PRESS1_LABEL/PRESS2_LABEL 逐字同步——以后改名只动常量（界面标签、
     提示语都从这里取，不写字面量）。 */
  var PRESS1_LABEL = "进水压力";
  var PRESS2_LABEL = "出水压力";
  /* [浊度显示名 2026-11-27] 与三端 proto 的 TURB1_LABEL/TURB2_LABEL 逐字同步。 */
  var TURB1_LABEL = "进水浊度";
  var TURB2_LABEL = "出水浊度";
  /* [压力1/压力2 切换阈值] 协议一律 MPa（double，缺省 1.0——对齐
     protect 的 PROTECT_PRESS_CHANNEL_HIGH_LIMIT_MPA_DEF）；界面按 protect
     惯例用 **kPa 整数**（1000 kPa = 1.0 MPa），提交时 ÷1000（三端同款）。 */
  var CYCLE_PRESS12 = { enabledDef: false, kpaDef: 1000, kpaMin: 0,
                        kpaMax: 10000, compareDef: "gt" };
  /* [实例数上限] 与 server_py/client_py proto 的 AUTO_CYCLE_INSTANCES_MAX
     同值（防手滑 + GET 快照体积）；达到后「添加」置灰。 */
  var AUTO_CYCLE_INSTANCES_MAX = 32;
  /* [可参与循环的模式池] 与 server_py proto.AUTO_CYCLE_MODE_POOL 同源
     （＝AUTO_MODES **五模式**：产水/反洗/顺洗/放水/搅拌——2026-12-18
     用户「web端没有搅拌模式，没对齐客户端」补齐 stir；此前本地写死四
     模式漏了 2026-11-27 加的搅拌）——放水**可以**被加进循环（缺省列表
     里没有它只是缺省，不是禁令）。 */
  var CYCLE_MODE_POOL = [
    ["produce", "产水模式"],
    ["backwash", "反洗模式"],
    ["rinse", "顺洗模式"],
    ["drain", "放水模式"],
    ["stir", "搅拌模式"],
  ];
  /* [嵌套组合实例 2026-11-27 用户「自动循环支持嵌套，可以添加一个组合
     模式，组合模式中可以再添加多个模式并且可以设置循环几遍」] 协议键与
     server_py/client_py proto 逐值同步：
       · mode="group" ⇒ 这一项是**组**（容器，不参与触发；组内展开 =
         children 顺序 × repeat 遍，**递归**展开子组）；
       · children = 组内子实例数组（**可递归**：子项也可以是组合，
         层数上限 depthMax，与服务端 CYCLE_GROUP_DEPTH_MAX 同值）；
       · repeat = 组内序列重复遍数 1~99（缺省 1；子组各有自己的遍数）；
       · title = 实例自定义名称（空串＝默认名：单模式=模式显示名、组合=
         「组合」；同层重名追加数字后缀；限长 24）。 */
  var CYCLE_GROUP = {
    mode: "group", label: "组合",
    repeatMin: 1, repeatMax: 99, repeatDef: 1,
    titleMax: 24,
    /* 组内子项上限：与顶层实例上限同值（防手滑 + 快照体积；服务端也夹）。 */
    childrenMax: 32,
    /* 嵌套层数上限（顶层实例算第 1 层；与 server CYCLE_GROUP_DEPTH_MAX 同值）。
       达上限时组内下拉的「组合」置灰并提示（服务端同样 fail-closed）。 */
    depthMax: 3,
  };
  /* 「添加实例」下拉候选 = 四个单模式 + 「组合」（value="group"）。
     文案就写「组合」＝组的默认名（详细含义在 select 的 title 里）。 */
  var CYCLE_INSTANCE_POOL = CYCLE_MODE_POOL.concat([
    [CYCLE_GROUP.mode, CYCLE_GROUP.label] ]);
  /* [各阶段缺省切换条件] 与 client proto.AUTO_CYCLE_STAGE_CFG_DEFAULTS
     同值：产水＝**压差触发**（0.5MPa，大于才切）+ 定时关；反洗/顺洗/放水
     ＝**定时触发**（10 分钟）+ 压差关。 */
  var CYCLE_STAGE_DEF = {
    produce: { pressEnabled: true, pressThreshold: 0.5, pressCompare: "gt",
               timerEnabled: false, timerMinutes: 30 },
    backwash: { pressEnabled: false, pressThreshold: 0.5, pressCompare: "gt",
                timerEnabled: true, timerMinutes: 10 },
    rinse: { pressEnabled: false, pressThreshold: 0.5, pressCompare: "gt",
             timerEnabled: true, timerMinutes: 10 },
    drain: { pressEnabled: false, pressThreshold: 0.5, pressCompare: "gt",
             timerEnabled: true, timerMinutes: 10 },
    /* [2026-12-18 补搅拌] 与服务端旧键合成缺省同口径（压差关 + 定时
     * 开 10 分钟——synthesize_cycle_instances 对无显式条件的模式给
     * timer_minutes=10）。 */
    stir: { pressEnabled: false, pressThreshold: 0.5, pressCompare: "gt",
            timerEnabled: true, timerMinutes: 10 },
  };
  /* [未知模式 id 的通用缺省] 与 client proto.AUTO_CYCLE_STAGE_CFG_DEF
     同值（压差关 + 定时开 10 分钟）。 */
  var CYCLE_STAGE_DEF_GEN = { pressEnabled: false, pressThreshold: 0.5,
                              pressCompare: "gt", timerEnabled: true,
                              timerMinutes: 10 };

  /**
   * 实例标题＝模式显示名 + 同类出现序号后缀（titles 规则，三端同一实现
   * 口径；桌面 pages_other / 服务端日志同算法）：
   *   · 序号从 1 起；按**当前列表顺序**内的同类出现顺序编（不是历史累计
   *     ——删掉「产水模式2」后原 3 号重算为新 2 号）；
   *   · 增删/上移/下移/改 mode 后**整表重算**（一次 O(n) 遍历）；
   *   · 添加下拉里的候选名不带序号（CYCLE_MODE_POOL 原名）。
   * [显示已改用 title 2026-11-27] 界面显示的永远是实例的 `title`（添加时
   * 写默认名、保存时同层去重）⇒ 本函数**不再参与渲染**，保留它是为了与
   * 服务端日志/错误文案的同一算法口径（verify/webui/webui_check.py 把本
   * 函数抠出来在 node 里直接跑，断言这份算法没漂）。
   * [刻意自包含] 不引用任何模块级常量 ⇒ 可被单独抠出执行——
   * 名字表与 CYCLE_MODE_POOL 同值（改模式显示名时两处一起改）。
   */
  function cycleInstanceTitles(list) {
    /* [group 2026-11-27] 组合按「组合」+序号（与服务端 names 表同口径）。 */
    var MODE_TEXT = { produce: "产水模式", backwash: "反洗模式",
                      rinse: "顺洗模式", drain: "放水模式",
                      group: "组合" };
    var counters = {};
    return (Array.isArray(list) ? list : []).map(function (inst) {
      var m = inst && inst.mode ? String(inst.mode) : "";
      var n = (counters[m] || 0) + 1;
      counters[m] = n;
      return (MODE_TEXT[m] || m) + n;
    });
  }

  /** 模式 id → 显示名（池外 id 回空串＝未知，调用方据此跳过）。 */
  function cycleModeName(modeId) {
    for (var i = 0; i < CYCLE_MODE_POOL.length; i++) {
      if (CYCLE_MODE_POOL[i][0] === modeId) return CYCLE_MODE_POOL[i][1];
    }
    return "";
  }

  /** 一个新实例的缺省值（键面与协议逐字同；触发缺省取该模式的阶段缺省
   *  ——产水＝压差触发，其余＝定时 10 分钟 ⇒ 新建即合法（四触发至少其
   *  一）；压力1/压力2 缺省关（阈值 1.0 MPa ⇔ 界面 1000 kPa）。
   *  [title 2026-11-27] 所有实例都带 title（空串＝按默认规则命名）；
   *  [组 2026-11-27] mode="group" ⇒ 另带 repeat=1 / children=[]（容器）。 */
  function defCycleInstance(modeId) {
    var d = CYCLE_STAGE_DEF[modeId] || CYCLE_STAGE_DEF_GEN;
    var out = {
      mode: modeId,
      title: "",
      devices: [],
      pressEnabled: !!d.pressEnabled,
      pressThreshold: CYCLE.pressDef,
      pressCompare: CYCLE.compareDef,
      press1Enabled: CYCLE_PRESS12.enabledDef,
      press1Threshold: CYCLE_PRESS12.kpaDef / 1000.0,
      press1Compare: CYCLE_PRESS12.compareDef,
      press2Enabled: CYCLE_PRESS12.enabledDef,
      press2Threshold: CYCLE_PRESS12.kpaDef / 1000.0,
      press2Compare: CYCLE_PRESS12.compareDef,
      /* [浊度触发 2026-11-27] NTU 原值（无换算）；进水 5.0 / 出水 1.0，
       * 都缺省关。 */
      turb1Enabled: false,
      turb1Threshold: 5.0,
      turb1Compare: CYCLE.compareDef,
      turb2Enabled: false,
      turb2Threshold: 1.0,
      turb2Compare: CYCLE.compareDef,
      /* [持续（秒）2026-12-01] 协议毫秒（界面秒 ×1000）；0=立即
       * （缺省=既有无去抖口径），上限 600000ms=CYCLE.holdMaxS 秒。 */
      pressHoldMs: 0,
      press1HoldMs: 0,
      press2HoldMs: 0,
      turb1HoldMs: 0,
      turb2HoldMs: 0,
      timerEnabled: !!d.timerEnabled,
      timerMinutes: d.timerMinutes,
      /* [定时切换支持秒/分钟 2026-12-18] 定时时长与延迟/时长/强制三组同款
       * (值, 单位)：值 float 可小数、单位 s/m 可切换（内部毫秒服务端现算）。
       * 单位缺省 **m**（与 timerMinutes 分钟语义一致；延迟/时长/强制缺省
       * 仍是秒）；值与 timerMinutes 同源（老配置只有 timerMinutes ⇒ 值=
       * 分钟数、单位 m）。 */
      timerValue: d.timerMinutes,
      timerUnit: TIME_UNIT.m,
      stirRpm: RPM.def,
      stirReverse: false,
      stirAccelRpmS: ACCEL.def,
      /* [搅拌电机扩展 + 强制运行时间 2026-12-17 任务C] 三组 (启用, 值,
       * 单位)：延迟启动 / 启动时长（前提=勾了 stirPump）与实例级强制
       * 运行时间（挡全部触发；≤定时 fail-closed 整包拒在服务端）。
       * 值 = 当前单位下的量（支持小数、可设 0），单位 s（缺省）/m。 */
      stirDelayEnabled: false,
      stirDelayValue: 0,
      stirDelayUnit: TIME_UNIT.def,
      stirRunEnabled: false,
      stirRunValue: 0,
      stirRunUnit: TIME_UNIT.def,
      forceRunEnabled: false,
      forceRunValue: 0,
      forceRunUnit: TIME_UNIT.def,
      resetValvesOnStop: true,
      resetValvesOnEstop: false,
      stirSwitchPolicy: SWITCH_DEF,
      inletSwitchPolicy: SWITCH_DEF,
      /* [2026-12-13 用户「像搅拌泵一样三选可配」] 加药计量泵/调节阀。 */
      dosingPumpSwitchPolicy: SWITCH_DEF,
      dosingValveSwitchPolicy: SWITCH_DEF,
      dosingStirPumpSwitchPolicy: SWITCH_DEF,
      /* [统计归属 2026-12-01] 缺省按 mode 推导（产水→产水量、
       * 反洗/顺洗→清洗量、其它→不统计），用户可改。 */
      statMode: statModeDef(modeId),
      /* [逐实例调节阀 2026-12-05] 空表 = 沿用该模式（auto.modes）的配置。 */
      valveControl: {},
    };
    if (modeId === CYCLE_GROUP.mode) {
      /* 组是容器：触发/设备等键保持缺省（服务端对组忽略它们），
         真正执行的是 children × repeat。 */
      out.repeat = CYCLE_GROUP.repeatDef;
      out.children = [];
    }
    return out;
  }

  /** 名称规整：非字符串 → 空串；trim；≤ CYCLE_GROUP.titleMax（= 服务端
   *  proto.CYCLE_INST_TITLE_MAX，超长 SET 会被服务端拒）。 */
  function normalizeCycleTitle(v) {
    if (typeof v !== "string") return "";
    return v.trim().slice(0, CYCLE_GROUP.titleMax);
  }

  /** 把一个服务端实例对象（可能缺键/拼写不同）规整进控件可用的形状：
   *  缺键回落缺省、数值钳位、布尔宽取——与 proto 的宽松取同精神，
   *  但**不动 mode**（mode 由调用方校验，未知模式在调用方就被丢弃）。
   *  [title 2026-11-27] 名称：字符串 trim + ≤24（不做重名后缀——那是
   *   添加/保存时按**同层**做的，见 cycleUniqueTitle）。
   *  [组 2026-11-27] mode="group" ⇒ repeat（1~99 夹取）+ children（数组，
   *   **逐项递归规整**；可嵌套子组合，层数超 CYCLE_GROUP.depthMax 的子组
   *   丢弃——服务端同样 fail-closed）。
   *  @param parentDepth 上层组的**组嵌套深度**（顶层实例传 0 或省略）。 */
  function normalizeCycleInstance(inst, parentDepth) {
    var mode = (inst && typeof inst === "object" && inst.mode !== null &&
                inst.mode !== undefined) ? String(inst.mode) : "";
    var out = defCycleInstance(mode);
    out.title = normalizeCycleTitle(inst && inst.title);
    if (mode === CYCLE_GROUP.mode) {
      var selfDepth = Math.min((parentDepth || 0) + 1,
                               CYCLE_GROUP.depthMax);
      out.repeat = clampIntValue(inst.repeat, CYCLE_GROUP.repeatDef,
                                 CYCLE_GROUP.repeatMin,
                                 CYCLE_GROUP.repeatMax);
      out.children = (Array.isArray(inst.children) ? inst.children : [])
        .filter(function (ch) {
          return ch && typeof ch === "object";
        })
        .map(function (ch) {
          return normalizeCycleInstance(ch, selfDepth);
        })
        .filter(function (ch) {
          /* 未知/空 mode 丢弃（前向兼容）；超深子组丢弃（只允许
             depthMax 层组——组合里嵌套组合，递归）。 */
          if (!ch.mode) return false;
          if (ch.mode === CYCLE_GROUP.mode) {
            return selfDepth < CYCLE_GROUP.depthMax;
          }
          return !!cycleModeName(ch.mode);
        })
        .slice(0, CYCLE_GROUP.childrenMax);
      return out;
    }
    if (!inst || typeof inst !== "object") return out;
    if (Array.isArray(inst.devices)) {
      out.devices = inst.devices.filter(function (d) {
        return typeof d === "string" && d;
      });
    }
    function boolOr(v, d) { return v === undefined ? d : !!v; }
    function numOr(v, d, lo, hi, round) {
      var n = round ? parseInt(v, 10) : parseFloat(v);
      if (isNaN(n)) return d;
      return Math.max(lo, Math.min(hi, n));
    }
    /* [snake_case 兜底 2026-11-27 实测] 在改正中的服务端 GET 会把**组内
       children** 原样回内部 snake_case 键（camelCase 键缺席）⇒ 只认 camelCase
       会把子项配置整体落回缺省，用户再点「应用」就写丢。规则：camelCase
       缺键时回落 snake_case（服务端一律发 camelCase 后本兼容自然失效，
       无需删）。 */
    function pick(a, b) { return a !== undefined ? a : b; }
    out.pressEnabled = boolOr(pick(inst.pressEnabled, inst.press_enabled),
                              out.pressEnabled);
    out.pressThreshold = numOr(pick(inst.pressThreshold, inst.press_threshold),
                               out.pressThreshold, 0, CYCLE.pressMax);
    var pc = pick(inst.pressCompare, inst.press_compare);
    if (pc === "lt" || pc === "gt") {
      out.pressCompare = pc;
    }
    out.pressHoldMs = numOr(pick(inst.pressHoldMs, inst.press_hold_ms),
                            0, 0, 600000);
    out.press1Enabled = boolOr(pick(inst.press1Enabled, inst.press1_enabled),
                               out.press1Enabled);
    out.press1Threshold = numOr(pick(inst.press1Threshold, inst.press1_threshold),
                                out.press1Threshold, 0, CYCLE.pressMax);
    var p1c = pick(inst.press1Compare, inst.press1_compare);
    if (p1c === "lt" || p1c === "gt") {
      out.press1Compare = p1c;
    }
    out.press1HoldMs = numOr(pick(inst.press1HoldMs, inst.press1_hold_ms),
                             0, 0, 600000);
    out.press2Enabled = boolOr(pick(inst.press2Enabled, inst.press2_enabled),
                               out.press2Enabled);
    out.press2Threshold = numOr(pick(inst.press2Threshold, inst.press2_threshold),
                                out.press2Threshold, 0, CYCLE.pressMax);
    var p2c = pick(inst.press2Compare, inst.press2_compare);
    if (p2c === "lt" || p2c === "gt") {
      out.press2Compare = p2c;
    }
    out.press2HoldMs = numOr(pick(inst.press2HoldMs, inst.press2_hold_ms),
                             0, 0, 600000);
    out.turb1Enabled = boolOr(pick(inst.turb1Enabled, inst.turb1_enabled),
                              out.turb1Enabled);
    out.turb1Threshold = numOr(pick(inst.turb1Threshold, inst.turb1_threshold),
                               out.turb1Threshold, 0, 100);
    var t1c = pick(inst.turb1Compare, inst.turb1_compare);
    if (t1c === "lt" || t1c === "gt") {
      out.turb1Compare = t1c;
    }
    out.turb1HoldMs = numOr(pick(inst.turb1HoldMs, inst.turb1_hold_ms),
                            0, 0, 600000);
    out.turb2Enabled = boolOr(pick(inst.turb2Enabled, inst.turb2_enabled),
                              out.turb2Enabled);
    out.turb2Threshold = numOr(pick(inst.turb2Threshold, inst.turb2_threshold),
                               out.turb2Threshold, 0, 100);
    var t2c = pick(inst.turb2Compare, inst.turb2_compare);
    if (t2c === "lt" || t2c === "gt") {
      out.turb2Compare = t2c;
    }
    out.turb2HoldMs = numOr(pick(inst.turb2HoldMs, inst.turb2_hold_ms),
                            0, 0, 600000);
    out.timerEnabled = boolOr(pick(inst.timerEnabled, inst.timer_enabled),
                              out.timerEnabled);
    out.timerMinutes = numOr(pick(inst.timerMinutes, inst.timer_minutes),
                             out.timerMinutes,
                             CYCLE.minMinutes, CYCLE.maxMinutes, true);
    /* [定时切换支持秒/分钟 2026-12-18] (值, 单位) 新键：值 float（不取整
     * ——小数要保住）、单位只认 s/m。**老配置回显迁移**：原始对象没有
     * timerUnit（camelCase/snake_case 都没有）⇒ 值=分钟数、单位 m（与
     * 桌面 _coerce_cycle_instance / 服务端 normalize 同口径；判据读原始
     * inst——out 已被 defCycleInstance 填了缺省单位 m，读 out 会把
     * 「没配」当成「配了」）。 */
    if (pick(inst.timerUnit, inst.timer_unit) !== undefined) {
      var itu = pick(inst.timerUnit, inst.timer_unit);
      out.timerUnit = itu === TIME_UNIT.m ? TIME_UNIT.m : TIME_UNIT.def;
      out.timerValue = numOr(
        pick(inst.timerValue, inst.timer_value),
        out.timerValue, 0,
        TIME_UNIT.msMax / TIME_UNIT.factorMs[out.timerUnit]);
    } else {
      out.timerUnit = TIME_UNIT.m;
      out.timerValue = out.timerMinutes;
    }
    out.stirRpm = numOr(pick(inst.stirRpm, inst.stir_rpm), out.stirRpm,
                        RPM.min, RPM.max, true);
    out.stirReverse = boolOr(pick(inst.stirReverse, inst.stir_reverse),
                             out.stirReverse);
    out.stirAccelRpmS = numOr(pick(inst.stirAccelRpmS, inst.stir_accel_rpm_s),
                              out.stirAccelRpmS, ACCEL.min, ACCEL.max, true);
    /* [搅拌电机扩展 + 强制运行时间 2026-12-17 任务C] 三组 (启用, 值, 单位)：
     * 值 float（不取整——小数要保住）、单位只认 s/m（非法回缺省秒），
     * 与服务端宽松取同口径（snake_case 兜底同款）。 */
    out.stirDelayEnabled = boolOr(
      pick(inst.stirDelayEnabled, inst.stir_delay_enabled),
      out.stirDelayEnabled);
    out.stirDelayValue = numOr(
      pick(inst.stirDelayValue, inst.stir_delay_value),
      out.stirDelayValue, 0, TIME_UNIT.msMax / 1000.0);
    var sdu = pick(inst.stirDelayUnit, inst.stir_delay_unit);
    out.stirDelayUnit = sdu === TIME_UNIT.m ? TIME_UNIT.m : TIME_UNIT.def;
    out.stirRunEnabled = boolOr(
      pick(inst.stirRunEnabled, inst.stir_run_enabled),
      out.stirRunEnabled);
    out.stirRunValue = numOr(
      pick(inst.stirRunValue, inst.stir_run_value),
      out.stirRunValue, 0, TIME_UNIT.msMax / 1000.0);
    var sru = pick(inst.stirRunUnit, inst.stir_run_unit);
    out.stirRunUnit = sru === TIME_UNIT.m ? TIME_UNIT.m : TIME_UNIT.def;
    out.forceRunEnabled = boolOr(
      pick(inst.forceRunEnabled, inst.force_run_enabled),
      out.forceRunEnabled);
    out.forceRunValue = numOr(
      pick(inst.forceRunValue, inst.force_run_value),
      out.forceRunValue, 0, TIME_UNIT.msMax / 1000.0);
    var fru = pick(inst.forceRunUnit, inst.force_run_unit);
    out.forceRunUnit = fru === TIME_UNIT.m ? TIME_UNIT.m : TIME_UNIT.def;
    out.resetValvesOnStop = boolOr(
      pick(inst.resetValvesOnStop, inst.reset_valves_on_stop),
      out.resetValvesOnStop);
    out.resetValvesOnEstop = boolOr(
      pick(inst.resetValvesOnEstop, inst.reset_valves_on_estop),
      out.resetValvesOnEstop);
    var ssp = pick(inst.stirSwitchPolicy, inst.stir_switch_policy);
    if (ssp === "carry" || ssp === "direct") {
      out.stirSwitchPolicy = ssp;
    }
    var isp = pick(inst.inletSwitchPolicy, inst.inlet_switch_policy);
    if (isp === "carry" || isp === "direct") {
      out.inletSwitchPolicy = isp;
    }
    var dsp = pick(inst.dosingPumpSwitchPolicy,
                   inst.dosing_pump_switch_policy);
    if (dsp === "carry" || dsp === "direct") {
      out.dosingPumpSwitchPolicy = dsp;
    }
    var dvs = pick(inst.dosingValveSwitchPolicy,
                   inst.dosing_valve_switch_policy);
    if (dvs === "carry" || dvs === "direct") {
      out.dosingValveSwitchPolicy = dvs;
    }
    var dss = pick(inst.dosingStirPumpSwitchPolicy,
                   inst.dosing_stir_switch_policy);
    if (dss === "carry" || dss === "direct") {
      out.dosingStirPumpSwitchPolicy = dss;
    }
    /* [统计归属 2026-12-01] 服务端回显 statMode（camelCase；老服务端/组内
       children 可能给 snake_case）。**非法值回 ""**（不是静默回缺省——
       缺省由界面按 mode 推导，别把服务端的错值当成"用户就想要这个"）。 */
    out.statMode = pick(inst.statMode, inst.stat_mode);
    if (!isStatMode(out.statMode)) out.statMode = "";
    /* [逐实例调节阀 2026-12-05] 只收显式阀（空 = 沿用模式级）；数值钳位、
       控制方式非法回 fixed、坏类型回缺省（与 proto 的宽松取同口径）。
       [PID 全局化 2026-12-09] 键表只剩工艺三键——kp/ki/kd 挪全局
       valvePid（实例级残留的旧键这里宽松丢弃）。 */
    var vcin = pick(inst.valveControl, inst.valve_control);
    out.valveControl = {};
    if (vcin && typeof vcin === "object" && !Array.isArray(vcin)) {
      ["inletValve", "dosingValve"].forEach(function (rid) {
        var sub = vcin[rid];
        if (!sub || typeof sub !== "object") return;
        out.valveControl[rid] = {
          mode: sub.mode === "flow" ? "flow" : "fixed",
          openPct: numOr(sub.openPct, 50, 0, 100),
          flowSet: numOr(sub.flowSet, rid === "inletValve" ? 10 : 2,
                         0, 100000),
        };
      });
    }
    return out;
  }

  var RPM = { min: 0, max: 1440, def: 1440, ratedRpm: 1440.0, ratedHz: 50.0 };
  /* [2026-11-25] 搅拌变频器加速度（rpm/s；0=跟随变频器当前加速时间）。 */
  var ACCEL = { min: 0, max: 1440, def: 0 };
  /* [搅拌电机扩展 + 强制运行时间 2026-12-17 任务C] 三组时长的单位与上限：
   * 值 = **当前单位**下的量（支持小数、可设 0），上限按 24h 毫秒换算
   * （秒 2678400 / 分钟 44640）。键名/枚举与 server_py / client_py proto
   * 逐字同步（AUTO_TIME_UNIT_S/M、AUTO_CYCLE_DURATION_MS_MAX）。 */
  var TIME_UNIT = { s: "s", m: "m", def: "s",
                    labels: [["s", "秒"], ["m", "分钟"]],
                    factorMs: { s: 1000, m: 60000 }, msMax: 2678400000 };
  /* [2026-11-25] 搅拌最高转速限制（全局；100~1440，缺省 1440=不额外限制）。 */
  var STIRMAX = { min: 100, max: 1440, def: 1440 };
  var POLL = { min: 50, max: 60000 };
  /* [按钮灯闪烁 2026-11-24 用户定案] 三盏灯（启动/停止/复位）各自的
     「亮 ms / 灭 ms」范围与缺省；与 server_py/client_py proto.py 的
     AUTO_BLINK_MS_MIN/MAX、AUTO_BLINK_ON_MS_DEF/OFF_MS_DEF 逐值同步。
     服务端灯节拍约 100ms ⇒ 最小 50ms（再小看不出来）。 */
  var BLINK = { min: 50, max: 5000, step: 50, onDef: 500, offDef: 500 };
  /* 三盏灯 = [键, 名字, 亮键, 灭键]（键名与 proto.AUTO_LIGHT_* 逐字同值）。
     **六键只在这一处写死**：载荷/回显都从这里取 ⇒ 三处不会各写一份拼漂。 */
  var BLINK_LIGHTS = [
    ["start", "启动灯", "startOnMs", "startOffMs"],
    ["stop", "停止灯", "stopOnMs", "stopOffMs"],
    ["reset", "复位灯", "resetOnMs", "resetOffMs"],
  ];
  var STORAGE = { sampleDef: 60000, sampleMin: 1000, sampleMax: 3600000,
                  maxDef: 50, maxMin: 0, maxMax: 1024 * 1024, keepDef: 3 };
  /* 采集配置 7 行（参考 pages_other 2026-11-10「设备必须列全」口径）。
   * [2026-12-03 装配解耦重排·逐字执行] 非 485 的四行（电动球阀组/进水泵/
   * 按钮组/相机）从主表删除——它们没有独立轮询节拍，混进周期表只会误导
   * （服务端键保留，仅界面不再提供）；智能执行器改为**逐台动态行**
   * （启用 + 独立周期，见 mountPage 里 renderSvCollectRows）。 */
  /* [加药系统 2026-12-03] 采集卡主表再加两行（485 设备，与 7 行同款三列
   * 格式）：加药流量计（K24）/ 加药调节阀。协议键（collect 节，camelCase，
   * 与 server_py/client_py proto 逐字同步）：dosingFlowEnabled /
   * dosingFlowPollMs / dosingValveEnabled / dosingValvePollMs。bus/unit
   * 只由服务端配置文件改（本页不提供——现场口径）；轮询周期范围
   * 200~60000（与既有 POLL.min=50 不同——DOSING 单独一档）。
   * [老服务端兼容] GET 缺键（老服务端不认识这些键）⇒ 保持控件现值不发
   * （「应答缺键不误改」纪律——发了老服务端整包拒）。 */
  var DOSING_POLL = { min: 200, max: 60000, def: 1000 };
  /* [采集连接参数 2026-12-04 用户口径「485设备可以设置串口号和波特率，
   * tcp设备设置ip地址和端口」+「485 站号设置没添加吗」+「串口和波特率用
   * 下拉框更合适吧」] 连接列定义：
   *   · 485 行：串口（<select> 下拉，候选 = GET serialPorts + 当前值）+
   *     站号（1~247 文本框，失焦校验）；
   *   · TCP 行（模拟量/数字量）：IP/主机名（失焦校验格式）+ 端口（1~65535）。
   * [串口设置区 2026-12-07 同款改造] 波特率**不再逐行设**：485 总线同口
   * 同波特率是物理约束（服务端 config.baud_conflicts 对同口两种波特率整包
   * 拒），波特率搬进采集卡顶部的「串口设置」小节按串口统一设（每口一个
   * 下拉）；设备行的 <dev>Baudrate 键照发，值 = 所选口在设置区的值。
   * 行定义第 5 位（下标 4）= ["serial"|"tcp", key1, key2, key3]；键名与
   * server_py/client_py proto 逐字同步。<dev>SerialPort/<dev>Baudrate/
   * <dev>UnitId、analogHost/analogPort、digitalHost/digitalPort。
   * [老服务端兼容] GET 缺键 ⇒ 不记 seen ⇒ 应用不随发（整包拒纪律）。 */
  var SERIAL_BAUD_CHOICES = [1200, 2400, 4800, 9600, 19200, 38400, 57600,
                             115200, 230400, 460800, 921600];
  /* [串口设置区 2026-12-07] 手动添加串口的波特率下拉缺省 9600。
   * [v2 2026-12-07] 不再给「没用过的口自动补 9600」——初始行只有设备行
   * 实际引用的口；手动添加的口未被引用的话保存后不保留。 */
  var SERIAL_BAUD_DEF = 9600;
  var BAUD_MIN = 1200, BAUD_MAX = 921600, TCP_PORT_MIN = 1,
      TCP_PORT_MAX = 65535, UNIT_MIN = 1, UNIT_MAX = 247;
  var COLLECT_ROWS = [
    ["搅拌泵", "vfdEnabled", "vfdPollMs", null,
     ["serial", "vfdSerialPort", "vfdBaudrate", "vfdUnitId"]],
    ["温湿度", "temphumEnabled", "temphumPollMs", null,
     ["serial", "temphumSerialPort", "temphumBaudrate", "temphumUnitId"]],
    ["进水浊度仪", "turbidity1Enabled", "turbidity1PollMs", null,
     ["serial", "turbidity1SerialPort", "turbidity1Baudrate",
      "turbidity1UnitId"]],
    ["出水浊度仪", "turbidity2Enabled", "turbidity2PollMs", null,
     ["serial", "turbidity2SerialPort", "turbidity2Baudrate",
      "turbidity2UnitId"]],
    ["流量计", "flowmeterEnabled", "flowmeterPollMs", null,
     ["serial", "flowmeterSerialPort", "flowmeterBaudrate",
      "flowmeterUnitId"]],
    ["模拟量", "analogEnabled", "analogPollMs", null,
     ["tcp", "analogHost", "analogPort", null]],
    ["数字量", "digitalEnabled", "digitalPollMs", null,
     ["tcp", "digitalHost", "digitalPort", null]],
    ["加药流量计", "dosingFlowEnabled", "dosingFlowPollMs", DOSING_POLL,
     ["serial", "dosingFlowSerialPort", "dosingFlowBaudrate",
      "dosingFlowUnitId"]],
    ["加药调节阀", "dosingValveEnabled", "dosingValvePollMs", DOSING_POLL,
     ["serial", "dosingValveSerialPort", "dosingValveBaudrate",
      "dosingValveUnitId"]],
    /* [计量泵 2026-12-12] 雷德西浦电磁计量泵（路 A 115200 / 站号 9，
     * cfg 可改）。键走 proto.CFGK_DOSING_PUMP_*，与三端逐值同步。 */
    ["加药计量泵", "dosingPumpEnabled", "dosingPumpPollMs", DOSING_POLL,
     ["serial", "dosingPumpSerialPort", "dosingPumpBaudrate",
      "dosingPumpUnitId"]],
  ];
  /* [设备掉线保护 2026-12-03] device_guard 节：12 个设备键 × 两复选框。
   * 键名（协议稳定 id）与显示名 = server_py / client_py 的
   * proto.DEVICE_GUARD_DEVICES 逐字同步；每设备两键 stop/block（bool）：
   *   stop  = 自动模式下该设备掉线**立即停止设备并锁存**（人工复位后才能
   *          再启动）；
   *   block = 该设备掉线期间**禁止启动自动模式**。
   * 「掉线」= 采不到数据（离线或数据过期）；缺省全不勾（保护不启用）。
   * [2026-12-05 扩展] 加药流量计/加药调节阀纳入；smart 显示名改为现场
   * 配置名「进水调节阀」（旧名「智能执行器」）。 */
  var DG_DEVICES = [
    ["vfd", "搅拌泵"],
    ["temphum", "温湿度"],
    ["flowmeter", "电磁流量计"],
    ["turbidity1", "进水浊度仪"],
    ["turbidity2", "出水浊度仪"],
    ["analog", "模拟量模块"],
    ["digital", "数字量"],
    ["valves", "电动球阀组"],
    ["pump", "进水泵"],
    ["smart", "进水调节阀"],
    ["dosing_flow", "加药流量计"],
    ["dosing_valve", "加药调节阀"],
    ["dosing_pump", "加药计量泵"],
  ];
  var DG_STOP_KEY = "stop";
  var DG_BLOCK_KEY = "block";
  /* [变频器参数 2026-11-18] 0x3000 **原始字** → 中文（1 正转 / 2 反转 /
   * 3 停机）。[别与 XVfdRunState 混] 0x011B 应答的 runState 是驱动器
   * 0x3000 的**原始字**（与 server_py devices.ADDR_STATUS 同口径），**不是**
   * 遥测帧里的 XVfdRunState 枚举（1=停机/2=就绪/3=正转运行）——两者数值
   * 撞车但含义相反（桌面客户端 2026-11-18 踩过：运行中显示「变频器停机」、
   * 停机显示「变频器正转运行」，方向正好反了）。⇒ 本表单独命名，与桌面端
   * proto.VFD_RUN_WORD_TEXT 逐值一致。 */
  var VFD_RUN_WORD_TEXT = { 1: "正转运行", 2: "反转运行", 3: "停机" };
  /* P1 电机铭牌组（0xF100~0xF105）的工程值↔原始码换算：scale = 10^小数位
   * （原始码 = 工程值 × scale，如 P1.03 电流 2 位小数 ⇒ 原始码 123 =
   * 1.23 A）。与 webui proto.py / server_py hsfsrv proto.py 的 PARAM_DEFS
   * 逐值同步（内容出处 = docs/M512_511_512_513寄存器映射表.md §9.5 的
   * 0xF100 段；P1.04 小数位「待实机标定」，标定后三处一起改）。本表只用于
   * 「写入值」输入框的小数位与提交换算；显示值一律以**服务端回读**的
   * params[].value 为准。 */
  /* [枚举型参数的本地兜底选项] raw → 中文名。**服务端应答里带 options 时
   * 以服务端为准**（服务端是单一事实源）；本表只兜底老服务端。
   * 来源 = 说明书第 20 页「P1 组 电机参数」P1.00 电机类型选择。 */
  var VFD_PARAM_OPTIONS = {
    0xF100: [{ value: 0, label: "普通异步电机" },
             { value: 1, label: "变频异步电机" },
             { value: 2, label: "永磁同步电机" }],
  };
  var VFD_PARAM_SCALES = {
    0xF100: 1,    /* P1.00 电机类型选择（无纲量） */
    0xF101: 10,   /* P1.01 电机额定功率 kW */
    0xF102: 1,    /* P1.02 电机额定电压 V */
    0xF103: 100,  /* P1.03 电机额定电流 A */
    0xF104: 10,   /* P1.04 电机额定频率 Hz */
    0xF105: 1,    /* P1.05 电机额定转速 rpm */
  };
  /* [量程表（工程值）] 与桌面客户端 pages_other 的 PARAM_DEFS 的
   * vmin/vmax **同值**（vmin/vmax 是工程值量纲，raw 量纲 = vmin×scale）。
   * 输入框据此夹取：不给用户填「额定功率 999999 kW」这种越界值
   * （桌面端的微调框同样按 vmin/vmax 夹）。表外地址回落宽范围。 */
  var VFD_PARAM_RANGES = {
    0xF101: [1.0, 1000.0],      /* P1.01 额定功率 kW */
    0xF102: [1.0, 2000.0],      /* P1.02 额定电压 V */
    0xF103: [0.01, 655.35],     /* P1.03 额定电流 A */
    0xF104: [0.1, 5000.0],      /* P1.04 额定频率 Hz */
    0xF105: [1.0, 65535.0],     /* P1.05 额定转速 rpm */
  };

  var activeUnmount = null;

  /* [拆 6 页 2026-12-11] 页 14「远端设置」保留页号与名字，行为改成
   * 「选择子项」菜单页（与页 12「设置」同款 SubMenuPage）：6 个大卡入口
   * ⇒ 19~24。条目来自 /api/pages 的 subMenus["14"]（后端
   * api.py 的 SUBMENU_ENTRIES 是唯一事实源，前端不硬编码页名/页号）。
   * [cards=null 的旧形态不再挂从这里] 单页形态仍由 mountPage(host,ctx)
   * 支持（cards 省略 = 全建），但页 14 现在只做菜单。 */
  HSF.router.register(14, {
    title: "远端设置",
    topics: [],
    mount: function (host, ctx) {
      var raw = (HSF.registry.subMenus && HSF.registry.subMenus["14"]) || [];
      var entries = raw.length
        ? raw.map(function (e) { return { name: e.name, page: e.page }; })
        /* [页表未下发兜底] /api/pages 失败时 registry 可能为空 —— 用
         * REMOTE_PAGES 兜（页名/页号是同一份契约，不编造）。 */
        : REMOTE_PAGES.map(function (p) {
            return { name: p.title, page: p.page };
          });
      var mod = HSF.buildMenuPage({
        title: "远端设置", subtitle: "选择子项",
        entries: entries, main: false,
      });
      mod.mount(host, ctx);
    },
  });

  /* [拆 6 页 2026-12-11] 19~24：六页共用同一份 mountPage（只按 cards 选卡，
   * 不复制实现）。页名/副标题与桌面 pages_registry 的 PAGE_TITLE /
   * PAGE_SUBTITLE 逐字一致。
   * [为什么逐条 register 而不是 REMOTE_PAGES.forEach] 每页一条注册是
   * 路由契约的**显式清单**（看这段就知道网页端到底注册了哪 6 页，
   * 不用跟着循环体推理）；页号/标题仍从 REMOTE_PAGES 取单源。 */
  function remotePageModule(spec) {
    return {
      title: spec.title,
      topics: [],
      mount: function (host, ctx) {
        mountPage(host, ctx, spec.cards, spec.title, spec.subtitle);
      },
      unmount: function () {
        if (activeUnmount) { activeUnmount(); activeUnmount = null; }
      },
    };
  }
  HSF.router.register(19, remotePageModule(REMOTE_PAGES[0]));
  HSF.router.register(20, remotePageModule(REMOTE_PAGES[1]));
  HSF.router.register(21, remotePageModule(REMOTE_PAGES[2]));
  HSF.router.register(22, remotePageModule(REMOTE_PAGES[3]));
  HSF.router.register(23, remotePageModule(REMOTE_PAGES[4]));
  HSF.router.register(24, remotePageModule(REMOTE_PAGES[5]));

  /* ==================== 小工具 ==================== */
  /** 实测一段文字的像素宽（探针 span，同字体）——不写死像素。 */
  function measureTextWidth(text, font) {
    var probe = document.createElement("span");
    probe.style.cssText = "position:absolute;left:-9999px;top:0;" +
      "white-space:nowrap;visibility:hidden;";
    if (font) probe.style.font = font;
    probe.textContent = text || "";
    document.body.appendChild(probe);
    var w = probe.getBoundingClientRect().width;
    document.body.removeChild(probe);
    return w;
  }

  /** IPv4 点分四段或合法主机名（与 server_py `_valid_host_text` 同口径）。 */
  function validHost(text) {
    var t = String(text || "").trim();
    if (!t || t.length > 253 || /\s/.test(t)) return false;
    var parts = t.split(".");
    if (parts.length === 4) {
      var quad = true;
      for (var i = 0; i < 4; i++) {
        if (!/^\d+$/.test(parts[i]) || Number(parts[i]) > 255) {
          quad = false;
          break;
        }
      }
      if (quad) return true;
    }
    if (t.charAt(t.length - 1) === ".") t = t.slice(0, -1);
    var labels = t.split(".");
    for (var j = 0; j < labels.length; j++) {
      if (labels[j].length < 1 || labels[j].length > 63) return false;
      if (!/^[A-Za-z0-9]([A-Za-z0-9-]*[A-Za-z0-9])?$/.test(labels[j])) {
        return false;
      }
    }
    return true;
  }

  /** 不可编辑下拉选到 value；候选里没有就补一项（保留当前生效值）。 */
  function selectOrAdd(sel, value) {
    var text = (value === undefined || value === null) ? "" : String(value);
    if (!text) return;
    var idx = -1;
    for (var i = 0; i < sel.options.length; i++) {
      if (sel.options[i].value === text) { idx = i; break; }
    }
    if (idx < 0) {
      sel.appendChild(HSF.el("option", { value: text, text: text }));
      idx = sel.options.length - 1;
    }
    sel.selectedIndex = idx;
  }

  /** 重填下拉候选（保留 keep 当前值；不在候选里就补一项）。 */
  function fillSelect(sel, list, keep) {
    var cur = keep || "";
    while (sel.firstChild) sel.removeChild(sel.firstChild);
    (list || []).forEach(function (v) {
      sel.appendChild(HSF.el("option", {
        value: String(v), text: String(v) }));
    });
    if (cur) selectOrAdd(sel, cur);
  }

  /**
   * 给 <select> 设**下限宽度**：装得下最长选项（2026-11-18：中文类型名被裁）。
   *
   * [要点] ① 必须在控件**已挂进 DOM 之后**调用——游离元素的
   *   getComputedStyle 全是空串 ⇒ 量出来的文字宽偏小 ⇒ 字还是被裁
   *   （本次实踩）；② 只设 min-width、不设 width——`<select>` 的自然宽度
   *   本来就是最宽选项（浏览器契约），写死 width 反而可能与兄弟行不齐；
   *   ③ 右侧内边距已含自绘箭头的留白 ⇒ 文本宽 + 左右内边距 + 余量。
   */
  function fitSelectWidth(sel) {
    if (!sel || !sel.options || !sel.options.length) return;
    if (!sel.isConnected) return;            /* 游离元素量不准 ⇒ 不量 */
    var cs = getComputedStyle(sel);
    var font = cs.font || (cs.fontSize + " " + cs.fontFamily);
    var longest = "";
    for (var i = 0; i < sel.options.length; i++) {
      var t = String(sel.options[i].text || "");
      if (t.length > longest.length) longest = t;
    }
    var tw = measureTextWidth(longest, font);
    var pl = parseFloat(cs.paddingLeft || 0) || 0;
    var pr = parseFloat(cs.paddingRight || 0) || 0;
    var need = Math.ceil(tw + pl + pr + 6);
    var cur = parseFloat(cs.minWidth || 0) || 0;
    if (need > cur) sel.style.minWidth = need + "px";
  }

  /* [拆 6 页 2026-12-11] 控件/节点可能因「本页不建这张卡」而不存在
   * （mountPage 的 want() 守卫）⇒ 两个通用写入口对 null 静默跳过，
   * 共享代码（refreshBeat / populate / sync*）不必逐处判空。 */
  function setText(node, text) {
    if (!node) return;
    text = String(text == null ? "" : text);
    if (node.textContent !== text) node.textContent = text;
  }
  /* [数字框点选即全选 2026-11-30] 浏览器里 input[type=number].select()
   * 抛 InvalidStateError（number 框没有 selection）⇒ 改用 text 框 +
   * inputmode（移动端弹数字键盘），聚焦即全选：点进去直接敲数字就覆盖
   * 旧值，不用先 Ctrl+A 或退格。取值/钳位（clampInt/clampFloat）读的
   * 是 .value 字符串，text 框语义不变。 */
  function numInput(min, max, step, value, wide) {
    var inp = HSF.el("input.input" + (wide ? ".num-wide" : ".num"), {
      type: "text", inputmode: "decimal",
      min: String(min), max: String(max),
      step: String(step), value: String(value),
      on: {
        focus: function () {
          try { this.select(); } catch (e) { /* 不可选就算了 */ }
        },
      },
    });
    return inp;
  }
  /**
   * 定点小数框（参考 QDoubleSpinBox.setDecimals(n)：显示固定 n 位小数）。
   * HTML 的 number 框会把 "0.600" 规范化成 "0.6" ⇒ 用 text 框承载，
   * 失焦时按 n 位定点回写（值语义仍是 float，载荷不变）。
   */
  function fixedInput(min, max, value, digits, wide) {
    var inp = HSF.el("input.input" + (wide ? ".num-wide" : ".num"), {
      type: "text", inputmode: "decimal",
      value: Number(value).toFixed(digits),
      on: {
        focus: function () {
          try { this.select(); } catch (e) { /* 不可选就算了 */ }
        },
      },
    });
    inp.addEventListener("change", function () {
      var v = parseFloat(inp.value);
      if (isNaN(v)) v = value;
      v = Math.max(min, Math.min(max, v));
      inp.value = v.toFixed(digits);
    });
    return inp;
  }
  function clampInt(input, def, min, max) {
    var v = parseInt(input.value, 10);
    if (isNaN(v)) v = def;
    return Math.max(min, Math.min(max, v));
  }
  /** 数值钳制（入参是**数值**，不是输入控件；取整失败回缺省）。
   *  [为什么要单开一个] clampInt 读的是控件的 .value —— GET 应答里的
   *  lights 值是数字，传进 clampInt 会读 undefined ⇒ 恒回缺省 ⇒ 灯参数
   *  永远显示 500（2026-11-24 实锅）。 */
  function clampIntValue(value, def, min, max) {
    var v = parseInt(value, 10);
    if (isNaN(v)) v = def;
    return Math.max(min, Math.min(max, v));
  }
  function clampFloat(input, def, min, max) {
    var v = parseFloat(input.value);
    if (isNaN(v)) v = def;
    return Math.max(min, Math.min(max, v));
  }
  function selectEl(pairs, tip, ariaLabel) {
    var sel = HSF.el("select.input");
    pairs.forEach(function (p) {
      var opt = HSF.el("option", { text: p[1] });
      opt.value = p[0];
      sel.appendChild(opt);
    });
    if (tip) sel.title = tip;
    /* [无障碍名] 行首标签是 span 不是 label ⇒ 显式给 aria-label，
       否则读屏/自动化只能拿到 title（提示语）当名字。 */
    if (ariaLabel) sel.setAttribute("aria-label", ariaLabel);
    return sel;
  }
  function checkRow(text, checked, tip) {
    var cb = HSF.el("input.check", { type: "checkbox" });
    cb.checked = !!checked;
    var row = HSF.el("label.check-row", null, [cb, HSF.el("span", { text: text })]);
    if (tip) row.title = tip;
    return { cb: cb, row: row };
  }
  function setEnabled(el, on) {
    if (!el) return;               /* [拆 6 页] 本页没建的卡不带控件 */
    if (el.disabled !== !on) el.disabled = !on;
  }
  function caption(text) { return HSF.el("div.caption", { text: text }); }

  /* ---- 动作超时闸（三态终态铁律） ----
   *
   * [为什么要自己加超时] 浏览器 fetch **没有内置超时**：网页服务器进程假死
   * 或 TCP 半开时，await 会永远挂着 ⇒ 状态行停在「正在切换运行模式…」，
   * 违反「成功/失败/超时三选一终态」。后端每个请求都有 8s 超时并回
   * 503/504（api.py 的 hub.request timeout），正常路径不会走到本闸；
   * 本闸兜的是「连应答都没有」的悬挂。
   */
  var ACTION_TIMEOUT_MS = 12000;

  /**
   * 给一个 fetch 承诺加超时闸：超时 → {ok:false, err:"…超时…"}（终态）。
   * 异常 → {ok:false, err:"…失败：…"}（终态）。原承诺迟到也不改写结果。
   */
  function withTimeout(promise, what) {
    return new Promise(function (resolve) {
      var settled = false;
      var timer = setTimeout(function () {
        if (settled) return;
        settled = true;
        resolve({ ok: false, err: what + "超时（" +
                 (ACTION_TIMEOUT_MS / 1000) + " 秒无应答，请检查连接后重试）" });
      }, ACTION_TIMEOUT_MS);
      promise.then(function (doc) {
        if (settled) return;
        settled = true;
        clearTimeout(timer);
        resolve(doc);
      }, function (err) {
        if (settled) return;
        settled = true;
        clearTimeout(timer);
        resolve({ ok: false, err: what + "失败：" +
                 (err && err.message ? err.message : String(err)) });
      });
    });
  }

  /** 失败/超时的终态文案：超时单独成句（不混进「失败」）。 */
  function failText(prefix, err) {
    err = String(err == null ? "未知" : err);
    return /超时/.test(err) ? ("操作超时：" + err) : (prefix + err);
  }
  /**
   * 「应答带哪节铺哪节」的 JS 版判据。**不能用 truthy**：JS 里 {} 是真值，
   * 参考客户端 Python 的 `if collect:` 对空 dict 是假——照抄会退化成
   * 「应用登录策略的应答没带采集节 ⇒ 采集卡被冲回缺省」（2026-11-10
   * pages_other.py 实锅的 web 复刻，交互测试实测抓到）。必须数键。
   */
  function hasKeys(o) {
    return !!o && Object.keys(o).length > 0;
  }

  /* ---- 变频器参数小工具（0x011B） ---- */
  /** 参数换算 scale：先查 PARAM_DEFS 同步表；表外地址（服务端将来扩参数集）
   * 从应答 raw/value 反推。推不出（表外 + value=0）回 0 =「换算未知」，
   * 该项不给输入框（提交换算不了，不本地瞎猜）。 */
  function paramScale(addr, raw, value) {
    var s = VFD_PARAM_SCALES[addr];
    if (s) return s;
    var v = Number(value);
    var r = Number(raw);
    if (isFinite(v) && isFinite(r) && v > 0 && r > 0 && r % v === 0) {
      var k = Math.round(r / v);
      if (k === 1 || k === 10 || k === 100 || k === 1000) return k;
    }
    return 0;
  }
  /** scale → 小数位数（1/10/100/1000 → 0/1/2/3）。 */
  function paramDigits(scale) {
    return Math.max(0, Math.round(Math.log(scale) / Math.LN10));
  }
  /** 回读工程值 → 显示串（无效值 "--"，不编造）。 */
  function fmtParamValue(value, digits) {
    var v = Number(value);
    if (value === null || value === undefined || !isFinite(v)) return "--";
    return HSF.fmtFixedHalfEven(v, digits);
  }
  /** 0x011B 应答的 vfdFaulted/runState → 状态短语（缺键=未知，不编造）。 */
  function vfdRunStateText(doc) {
    var rs = doc ? doc.runState : undefined;
    var text;
    if (rs === undefined || rs === null || rs === "") {
      text = "状态未知";
    } else if (typeof rs === "string" && isNaN(Number(rs))) {
      text = rs;                        /* 非数字字符串原样显示 */
    } else {
      text = VFD_RUN_WORD_TEXT[Number(rs)] || ("状态码 " + rs);
    }
    if (doc && doc.vfdFaulted) text += " · 故障";
    return text;
  }

  /* ==================== 页面 ====================
   * [拆 6 页 2026-12-11] cards = null ⇒ 全建（向后兼容：页 14 单页形态/
   * 既有调用）；cards = label 数组 ⇒ 只把列出的卡挂到本页（其余卡元素
   * 不构造，tocItems 同步过滤）。六页共用这一份 mountPage——
   * 不许复制 6 份。 */
  function mountPage(host, ctx, cards, pageTitle, pageSubtitle) {
    var wantAll = !cards;
    function want(label) {
      return wantAll || cards.indexOf(label) >= 0;
    }
    var store = HSF.store;
    var app = HSF.app;
    var PERM = app.PERM;
    var unsubs = [];
    var timers = [];
    var modeBlocks = [];          /* 三个模式块控件 */
    /* [PID 全局化 2026-12-09] 全局 PID 区（buildGlobalPidSection 的返回
       壳；建卡时赋值，populateAuto 回显/autoConfigValues 载荷从这里取）。 */
    var globalPidEd = null;
    var stirMax = null;           /* 搅拌最高转速输入框（全局一条） */
    var stirMaxHint = null;
    var autoLights = {};          /* 按钮灯闪烁控件（建卡前必须先有壳） */
    var collectRows = [];         /* [keyEnabled, cb, keyPoll, spin] */
    var cfgControls = [];         /* 无管理权限整组置灰的控件 */
    var configFetched = false;
    var cycle = {};               /* 自动循环节控件（建卡前必须先有壳） */
    var vfdInputs = [];           /* 变频器参数可写项输入框（随管理权限置灰） */
    var vfdFetched = false;       /* 入页自动读取一次的闸（不随节拍轮询） */
    /* [智能执行器 2026-12-03] 应答确实带 smart_valves 节才置 true ⇒
     * 采集卡「应用」才会捎带发 smart_valves 节（没收到快照就发 =
     * 把控件初值当服务端现状写回去，与「应答里没有的字段不要当成
     * 已关闭」同一纪律；没收到 = 老服务端 ⇒ 只发 collect 节兼容）。 */
    var svConfigSeen = false;
    /* [逐台连接参数 2026-12-04] GET 带过 itemSerialPorts/itemBaudrates 才
     * 随应用下发（老服务端没这两个键 ⇒ 不发，免得整包被未知键拒）。 */
    var svConnSeen = false;
    /* [加药两行 2026-12-03] 应答确实带 dosingFlowEnabled/dosingValveEnabled
     * 等键才置 true ⇒ 采集卡「应用」才会随 collect 发这四键（没收到 =
     * 老服务端 ⇒ 不发，发了整包拒——与 svConfigSeen 同一纪律）。 */
    var dosingSeen = false;

    /* [加药两行 2026-12-03] 按协议键找采集卡行（找不到回 null——
     * COLLECT_ROWS 改名时调用方按 null 降级，不崩）。 */
    function collectRowByName(key) {
      for (var i = 0; i < collectRows.length; i++) {
        if (collectRows[i][0] === key) return collectRows[i];
      }
      return null;
    }
    /* 周期值钳制（行控件 + 独立范围；行缺/坏值回缺省 1000）。 */
    function clampCollectPoll(key, rng) {
      var row = collectRowByName(key);
      if (!row) return DOSING_POLL.def;
      var v = clampInt(row[3], DOSING_POLL.def, rng.min, rng.max);
      return v;
    }

    /* ---- 卡 1：运行模式 ---- */
    var modeLabel = HSF.el("div.mode-big", { text: "未知" });
    var btnManual = HSF.el("button.btn", { type: "button", text: "切换到手动" });
    var btnAuto = HSF.el("button.btn", { type: "button", text: "切换到自动" });
    var cardMode = HSF.el("div.card", null, [
      HSF.el("div.card-title", { text: "运行模式" }),
      modeLabel,
      caption("自动模式会拒绝全部远程控制（设备由现场逻辑驱动）；" +
              "手动模式允许管理员远程操作。"),
      HSF.el("div.form-row", null, [btnManual, btnAuto]),
    ]);
    if (!want("运行模式")) cardMode = null;

    /* ---- 卡 2：自动运行（与模式切换**分开**） ---- */
    var autoLabel = HSF.el("div.auto-big.dim", { text: "--" });
    var btnAutoStart = HSF.el("button.btn", { type: "button", text: "启动自动运行" });
    var btnAutoStop = HSF.el("button.btn", { type: "button", text: "停止自动运行" });
    var cardAutoRun = HSF.el("div.card", null, [
      HSF.el("div.card-title", { text: "自动运行" }),
      autoLabel,
      caption("切到自动模式只是授权；要真正开始自动运行，需按下面的" +
              "「启动自动运行」。服务端重启后控制器一律为停止状态。"),
      HSF.el("div.form-row", null, [btnAutoStart, btnAutoStop]),
    ]);
    if (!want("自动运行")) cardAutoRun = null;

    /* ---- 卡 3：自动模式配置 + 自动循环（一次提交） ---- */
    /* [加药搅拌泵 2026-12-07] 设备清单经 mergeDosingStirPump 合并（模块
     * 顶部的本地兜底 + 缺省不勾口径，见该处注释）。 */
    var devicesList = mergeDosingStirPump(
      HSF.registry && HSF.registry.autoDevices);
    /* [禁用设备过滤 2026-12-18] 一个「启动设备」多选的条目方案：可见 =
     * 未禁用设备；配置里已勾选、但如今被禁用的存量 id 追加在尾部为
     * **置灰锁定条目**（勾选态保留 → 载荷不静默丢，用户看得见、改不了；
     * 重新启用设备后自然回到可选列表）。checked/locked 是 plan 列表的
     * **下标**（与 multiCheckCombo 的 checked/locked 选项同形）。
     * instDevices 传 undefined = 构造态全不勾（新建实例/无快照）。 */
    function deviceComboPlan(instDevices) {
      var disabled = {};
      autoDisabledDevices().forEach(function (id) { disabled[id] = true; });
      var have = {};
      (instDevices || []).forEach(function (id) { have[id] = true; });
      var plan = { labels: [], values: [], checked: [], locked: [] };
      devicesList.forEach(function (d) {
        if (disabled[d.id]) return;          /* 禁用：不进可选列表 */
        plan.labels.push(d.name);
        plan.values.push(d.id);
        if (have[d.id]) plan.checked.push(plan.values.length - 1);
      });
      devicesList.forEach(function (d) {
        if (disabled[d.id] && have[d.id]) {  /* 存量占位（锁定恒勾选） */
          plan.labels.push(d.name);
          plan.values.push(d.id);
          plan.checked.push(plan.values.length - 1);
          plan.locked.push(plan.values.length - 1);
        }
      });
      return plan;
    }
    /* [只发服务端认识的模式 2026-11-18] null = 未知（还没收到 auto 回显
     * ）⇒ 只发通用子集；已知 ⇒ 只发服务端回显里出现过的键 ⇒ C 服务端
     * （只认三个模式）不会因为多一个「放水模式」而**整包拒**。 */
    var serverKnownModes = null;
    var skippedModes = [];
    /* [2026-11-18 放水模式] 配置块用**可配置**的模式集合（autoConfigModes
       = 产水/反洗/顺洗/放水 四块）；首页下拉（page00）用 autoModes
       （四模式 + 组合「自动」）⇒ 放水模式在两边都有，只是**不进组合循环**
       （循环子模式另配，见「自动循环」段）。
       兜底仍取 autoModes（老后端没有 autoConfigModes 时不至于空卡）。 */
    var modesList = (HSF.registry && HSF.registry.autoConfigModes) ||
                    (HSF.registry && HSF.registry.autoModes) || [];
    var autoCardBody = [HSF.el("div.card-title", { text: "自动模式配置" }),
      caption("每个模式各自设置：勾选自动运行进入该模式时要启动的设备（可多选），" +
              "并设定搅拌电机的运行转速与方向。改完按卡底的「应用」一次性下发。"
              + "「放水模式」与其它三个一样可在主界面选来启动，也可以**勾进"
              + "下方的自动循环**（循环的实例列表可增删排序）。")];
    /* [2026-11-25] 搅拌最高转速（全局）：服务端对所有控制入口钳位；
       界面同时把每个模式的转速框 max 压到该值。 */
    stirMax = numInput(STIRMAX.min, STIRMAX.max, 10, STIRMAX.def);
    stirMax.title = "搅拌泵最高转速上限（rpm）：自动/手动/点动给定都不得超过";
    stirMaxHint = HSF.el("span.caption", {
      text: "所有模式和手动调速都不得超过此值" });
    /* 当前生效的搅拌最高转速（输入越界/空串回缺省）。实例行建行、载荷
     * 钳位与联动回扫共用这一份，别各写各的 clampInt（口径漂移实锅源）。 */
    function stirMaxCap() {
      return stirMax
        ? clampInt(stirMax, STIRMAX.def, STIRMAX.min, STIRMAX.max)
        : STIRMAX.def;
    }
    /* [web 对齐桌面 2026-12-18] 循环实例行（含组内子行，递归）的转速框
     * 上限同样随 stirMax 收口——桌面 CycleInstanceDialog 的
     * rpm.setRange 上限随 stir_max（pages_other.py:11472 同款）。 */
    function applyStirMaxToCycleRows(rows, v) {
      (rows || []).forEach(function (row) {
        if (row.rpm) {
          row.rpm.max = String(v);
          if (parseInt(row.rpm.value, 10) > v) row.rpm.value = String(v);
        }
        if (Array.isArray(row.children)) {
          applyStirMaxToCycleRows(row.children, v);
        }
      });
    }
    function applyStirMax() {
      var v = stirMaxCap();
      modeBlocks.forEach(function (blk) {
        blk.rpm.max = String(v);
        if (parseInt(blk.rpm.value, 10) > v) blk.rpm.value = String(v);
      });
      applyStirMaxToCycleRows(cycle.list, v);
      setText(stirMaxHint, "所有模式和手动调速都不得超过 " + v + " rpm");
    }
    stirMax.addEventListener("input", applyStirMax);
    cfgControls.push(stirMax);
    autoCardBody.push(HSF.el("div.form-row", null, [
      HSF.el("span.lbl", { text: "搅拌最高转速" }),
      HSF.el("span.spin-unit", null, [stirMax,
        HSF.el("span.spin-suffix", { text: " rpm" })]),
      stirMaxHint,
    ]));
    /* [2026-12-18 用户「自动循环不是放第一个了吗，web端没同步」] 对齐桌面
     * CycleInstanceDialog 组装序：**自动循环区排卡片第一小节**（模式块
     * 之前）——页内目录的三级条目顺序跟随 DOM 顺序，「自动循环（组合
     * 模式「自动」）」目录项也随之排第一。function 声明有提升，此处
     * 调用先于定义合法。 */
    autoCardBody.push(buildCycleSection());
    modesList.forEach(function (m) {
      if (m.id === "auto") return;        /* 组合模式不进配置块（参考同款） */
      var blk = buildModeBlock(m.id, m.name, devicesList);
      modeBlocks.push(blk);
      autoCardBody.push(blk.root);
    });
    applyStirMax();
    /* [PID 全局化 2026-12-09 用户「PID 不用每个模式都设置，挪出去单独
       设置，每个模式只要选择即可」] 全局 PID 区放**模式块之后**；
       控件在 buildGlobalPidSection 里已进 cfgControls（无管理权限随
       整卡置灰，与按钮灯区同款）。 */
    globalPidEd = buildGlobalPidSection();
    autoCardBody.push(globalPidEd.root);
    autoCardBody.push(buildLightsSection());
    var btnAutoApply = HSF.el("button.btn", {
      type: "button", text: "应用自动配置（需管理员）",
    });
    btnAutoApply.title = "一次性提交四个模式（产水/反洗/顺洗/放水）的设备/" +
      "转速/方向/阀复位设置，按钮灯闪烁的亮/灭毫秒，以及自动循环的实例列表" +
      "（顺序、各实例的切换条件/设备/转速/方向/加速度/阀复位/换相策略）";
    cfgControls.push(btnAutoApply);       /* 无管理权限随整卡置灰（参考同款） */
    autoCardBody.push(HSF.el("div.form-row", null, [btnAutoApply]));
    var cardAutoCfg = HSF.el("div.card", null, autoCardBody);
    if (!want("自动模式配置")) cardAutoCfg = null;

    /* ---- 卡 4：连接信息 ---- */
    var connLabel = HSF.el("div", { text: "--" });
    var cardConn = HSF.el("div.card", null, [
      HSF.el("div.card-title", { text: "连接信息" }), connLabel]);
    if (!want("连接信息")) cardConn = null;

    /* ---- 卡 5：采集配置 ---- */
    /* [串口设置区 2026-12-07] 5 列模板（原 6 列的「波特率/端口」列随逐行
     * 波特率一起取消）：设备/采集/周期/串口|IP/站号|端口。
     * theme.css 的 .cfg-grid 仍是六列共享模板（变频器参数表等还在用）⇒
     * 采集卡用 .collect-grid 类覆写列模板。
     * [2026-12-14 手机档错排实锅] 原来用**内联 style** 覆写 template ——
     * 内联优先级高于样式表 ⇒ ≤700px 断点的窄模板（4 列 + 隐藏站号列）
     * 对本表**失效**，5 列宽模板挤进 ~400px 手机视口 ⇒ grid 自动折到
     * 隐式行，标签/复选框/周期/串口全部错排（用户手机截图即此）。
     * 改为类模板后，宽屏 5 列与窄屏断点都由 theme.css 单源接管。 */
    var grid = HSF.el("div.cfg-grid.collect-grid");
    grid.appendChild(HSF.el("span.cfg-head", { text: "设备" }));
    grid.appendChild(HSF.el("span.cfg-head", { text: "采集" }));
    grid.appendChild(HSF.el("span.cfg-head", { text: "周期" }));
    /* [串口设置区 2026-12-07] 第 4 列 = 串口（485 行）/IP（TCP 行），
     * 第 5 列 = 站号（485 行）/端口（TCP 行）。 */
    grid.appendChild(HSF.el("span.cfg-head", { text: "串口/IP" }));
    grid.appendChild(HSF.el("span.cfg-head.unit-head", { text: "站号/端口" }));
    /* [2026-12-03 逐台行·动态追加在「数字量」行之后] GET items 到几台渲染
     * 几行（名称 + 启用 + 周期框，与既有 7 行同款三列格式）；缺节/未到达
     * ⇒ 这 N 行不存在，其余 7 行照常。 */
    COLLECT_ROWS.forEach(function (def) {
      /* [加药两行 2026-12-03] 行定义可带独立周期范围（def[3]）——
       * 加药两行 200~60000，其余沿用 POLL 50~60000。 */
      var rng = def[3] || POLL;
      /* [2026-12-14 板端标签叠印] 设备标签加 .cfg-name：theme.css 里
       * nowrap + 显式行高 —— 板端 chromium 在列宽临界时换行 + 行高异常
       * 曾把「加药计量泵」几行字叠印在一起（本机各宽度不复现，属板端
       * 字体/布局环境差异）；nowrap 后列宽 auto 上限自动扩列，不裁字。 */
      grid.appendChild(HSF.el("span.cfg-name", { text: def[0] }));
      var cb = HSF.el("input.check", { type: "checkbox" });
      grid.appendChild(cb);
      var spin = numInput(rng.min, rng.max, 50, 200, true);
      /* 单位后缀在框内（参考 spin.setSuffix(" ms")，pages_other.py:5117）。 */
      grid.appendChild(HSF.el("span.spin-unit", null, [
        spin, HSF.el("span.spin-suffix", { text: " ms" })]));
      /* [下拉不是手输 2026-12-04 用户口径「串口和波特率用下拉框更合适吧」]
       * [串口设置区 2026-12-07] 485 行 = 串口 <select>（候选 = GET
       * serialPorts + 当前生效口）+ 站号框；波特率下拉取消（随所选串口
       * 走，见顶部「串口设置」小节）。TCP 行 = IP + 端口（不变）。
       * 行数组仍是 9 位：485 行 w2=null、TCP 行 w3=null（占位不进格子）。 */
      var conn = def[4] || null;
      var w1 = null;
      var w2 = null;
      var w3 = null;
      if (conn && conn[0] === "serial") {
        w1 = HSF.el("select.input.conn-input.conn-select", null, []);
        w3 = HSF.el("input.input.unit-input", {
          type: "text", inputmode: "numeric", placeholder: "站号",
        });
      } else {
        w1 = HSF.el("input.input.conn-input", {
          type: "text", placeholder: "192.168.x.x",
        });
        w2 = HSF.el("input.input.conn-input", {
          type: "text", inputmode: "numeric", placeholder: "502",
        });
        /* [IP 失焦校验 2026-12-04 用户口径「ip 和端口输入后要验证是否
         * 合法」] 非法格式描红；提交时 applyCollect 再拦一次。 */
        w1.addEventListener("change", function () {
          var v = String(w1.value || "").trim();
          var ok = !v || validHost(v);
          w1.classList.toggle("conn-invalid", !ok);
          if (!ok) {
            HSF.statusMessage("采集配置：" + def[0] +
              " 的 IP/主机名格式不合法（" + v + "）");
          }
        });
      }
      w1.title = conn && conn[0] === "serial"
        ? "该设备的 485 串口号（候选 = 服务端枚举的本机串口）；波特率按" +
          "串口在上方「串口设置」里统一设置"
        : "TCP 模块 IP 或主机名（IPv4/域名）";
      if (w2) w2.title = "TCP 端口（1~65535，常见 502）";
      if (w3) w3.title = "Modbus 从站站号（1~247；同一总线不允许重复）";
      grid.appendChild(w1);
      if (w2) grid.appendChild(w2);
      if (w3) grid.appendChild(w3);
      collectRows.push([def[1], cb, def[2], spin, rng, conn, w1, w2, w3]);
      cfgControls.push(cb, spin, w1);
      if (w2) cfgControls.push(w2);
      if (w3) cfgControls.push(w3);
    });
    /* [串口/IP、波特率/端口、站号 连接键 seen 集合] 老服务端 GET 不带这些
     * 键 ⇒ 应用不随发（整包拒纪律）。键名 → true。 */
    var connSeen = {};
    var unitSeen = {};

    /* ==================== 串口设置小节（2026-12-07 v2 手动添加模式） ====================
     * 485 总线同口同波特率是物理约束（服务端 config.baud_conflicts 对
     * 「同口两种波特率」整包拒）⇒ 波特率在采集卡顶部的「串口设置」小节按
     * 串口统一设；设备行的 <dev>Baudrate 协议键照发，值 = 所选口在这里的
     * 值（键名不变，纯 UI 改造）。
     * [v2 口径] 初始行 = **设备行实际引用的口的并集**（主表 485 行 +
     * 逐台执行器行；每口波特率取该口第一台设备的现值）；不再「没用过的口
     * 自动补 9600」。要加新口点「+ 添加串口」：口下拉候选 = 服务端枚举
     * serialPorts 里尚未添加的口，波特率缺省 9600，行尾「移除」。被任何
     * 设备引用的行不可移除（钮置灰 + tooltip「该串口正被设备使用」）。
     * 未被设备选用的手动口**不产生任何协议键、保存后不保留**。
     * 设备行串口下拉候选 = 已添加的口 ∪ 该行当前生效口（GET 回显兜底）。 */
    var serialPortsCache = null;  /* GET collect.serialPorts（null=老服务端没枚举） */
    var serialPortRows = {};      /* 口名 → {root, sel, rmBtn, portSel, lbl, cap} */
    var serialPortOrder = [];     /* 行顺序：设备引用口在前 + 手动口在后 */
    var manualSerialPorts = [];   /* 「+ 添加串口」加的口（GET 回显会清空） */
    var manualSerialBauds = {};   /* 手动口 → 未应用时的波特率（重建保留） */
    var collectBaudGet = {};      /* <dev>Baudrate 键 → 最近一次 GET 回显值（兜底） */
    var svBaudGet = null;         /* itemBaudrates 最近一次 GET 数组（兜底） */
    var serialSetup = HSF.el("div.serial-setup");
    var serialSetupTitle = HSF.el("div.card-title",
      { text: "串口设置（485 总线）" });
    var btnAddSerial = HSF.el("button.btn", {
      type: "button", text: "+ 添加串口",
    });
    btnAddSerial.title = "从服务端枚举的本机串口里选一个尚未添加的口";
    cfgControls.push(btnAddSerial);
    var serialSetupRoot = HSF.el("div", null, [
      serialSetupTitle,
      caption("485 是总线：同一串口上的所有设备必须用同一波特率（服务端" +
              "强校验，同口两种波特率直接拒绝）。波特率在这里按串口设置，" +
              "各设备行只选串口与站号——设备行波特率随所选串口自动带出。" +
              "初始只列设备行实际引用的口；点「+ 添加串口」手动加口。" +
              "未被设备选用的串口保存后不保留（服务端也不会打开未使用的串口）。"),
      serialSetup,
      HSF.el("div.form-row", null, [btnAddSerial]),
    ]);
    /* 老服务端没枚举 serialPorts ⇒ 整个小节隐藏（设备行波特率走 GET 兜底
     * 值，协议键照发——不因界面缺小节而丢配置）。 */
    serialSetupRoot.style.display = "none";

    /** 该口当前应显示的波特率（回显用）：该口第一台设备行的现值
     *  （不一致取第一台；设备现值还没回显过时给缺省值做编辑起点）。 */
    function portBaudNow(port) {
      var hit = scanPortBaud(port, undefined);
      return hit === null ? SERIAL_BAUD_DEF : hit;
    }

    /** 按「主表 485 行 → 逐台执行器行」顺序找第一个用 port 的设备，取其
     *  最近一次 GET 的波特率值（键在 collectBaudGet / 数组 svBaudGet）。
     *  svIdx 给定时优先取逐台行下标 svIdx 的 itemBaudrates 值。
     *  拿不到回 null（调用方决定兜底/跳过——不编造值）。 */
    function scanPortBaud(port, svIdx) {
      var p = String(port || "").trim();
      if (!p) return null;
      if (svIdx !== undefined && Array.isArray(svBaudGet) &&
          svIdx < svBaudGet.length) {
        var b0 = parseInt(svBaudGet[svIdx], 10);
        if (!isNaN(b0) && b0 >= BAUD_MIN && b0 <= BAUD_MAX) return b0;
      }
      var found = null;
      collectRows.forEach(function (row) {
        var conn = row[5];
        if (!conn || conn[0] !== "serial" || found !== null) return;
        if (String(row[6].value || "").trim() !== p) return;
        var b = parseInt(collectBaudGet[conn[2]], 10);
        if (!isNaN(b) && b >= BAUD_MIN && b <= BAUD_MAX) found = b;
      });
      if (found === null) {
        svCollectRows.forEach(function (r, i) {
          if (found !== null) return;
          if (String(r.w1.value || "").trim() !== p) return;
          var b = parseInt(Array.isArray(svBaudGet) ? svBaudGet[i] : NaN, 10);
          if (!isNaN(b) && b >= BAUD_MIN && b <= BAUD_MAX) found = b;
        });
      }
      return found;
    }

    /** 应用侧取值：设备行 baudrate 键 = 所选口在串口设置区的值；
     *  设置区缺席（老服务端没枚举 serialPorts）⇒ 兜底该口最近一次 GET 的
     *  值；再拿不到 ⇒ null（调用方跳过该键，不编造）。 */
    function baudForPort(port, svIdx) {
      var p = String(port || "").trim();
      var hit = serialPortRows[p];
      if (hit) {
        var v = parseInt(String(hit.sel.value || "").trim(), 10);
        if (!isNaN(v) && v >= BAUD_MIN && v <= BAUD_MAX) return v;
      }
      return scanPortBaud(p, svIdx);
    }

    /** 当前被任何设备行（主表 485 行 + 逐台执行器行）引用的口集合。 */
    function serialPortsInUse() {
      var used = {};
      collectRows.forEach(function (row) {
        var conn = row[5];
        if (!conn || conn[0] !== "serial") return;
        var p = String(row[6].value || "").trim();
        if (p) used[p] = true;
      });
      svCollectRows.forEach(function (r) {
        var p = String(r.w1.value || "").trim();
        if (p) used[p] = true;
      });
      return used;
    }

    /** 服务端枚举里还没加成行的口（口下拉候选 / 添加按钮.enable 判据）。 */
    function serialPortsRemaining() {
      var out = [];
      if (!Array.isArray(serialPortsCache)) return out;
      var used = serialPortsInUse();
      serialPortsCache.forEach(function (p) {
        var port = String(p || "").trim();
        if (port && !serialPortRows[port] && !used[port] &&
            out.indexOf(port) < 0) {
          out.push(port);
        }
      });
      return out;
    }

    /** 已添加口的当前顺序（设备引用口在前、手动口在后）。 */
    function addedSerialPorts() {
      return serialPortOrder.filter(function (p) { return !!serialPortRows[p]; });
    }

    /** 设备行串口下拉候选 = 已添加的口 ∪ 该行当前生效口（GET 回显兜底，
     *  防止老配置的口不在枚举里时被丢掉）。 */
    function refreshDevicePortChoices() {
      var added = addedSerialPorts();
      if (!added.length) return;               /* 一行都没有 ⇒ 不动设备行 */
      function apply(list) {
        var cur = String(list.value || "").trim();
        var cand = added.slice();
        if (cur && cand.indexOf(cur) < 0) cand.push(cur);
        fillSelect(list, cand, cur);
        /* 空口（未配置/老服务端）保持空选，不被浏览器默认选中第一项
         * 冒充「已选用某口」（那会让未使用的口被误判为「正被设备使用」）。 */
        if (!cur && list.options.length) list.selectedIndex = -1;
      }
      collectRows.forEach(function (row) {
        var conn = row[5];
        if (conn && conn[0] === "serial") apply(row[6]);
      });
      svCollectRows.forEach(function (r) { apply(r.w1); });
    }

    /** 移除钮置灰规则 + 添加按钮的全加完置灰 + 权限闸复刷。
     *  必须在 refreshBeat 通用置灰之后调用（同 cycleApplyGate 纪律）。 */
    function syncSerialGates() {
      var used = serialPortsInUse();
      var can = canCfg();
      Object.keys(serialPortRows).forEach(function (p) {
        var row = serialPortRows[p];
        var inUse = !!used[p];
        setEnabled(row.rmBtn, can && !inUse);
        row.rmBtn.title = inUse ? "该串口正被设备使用"
          : "移除未被设备引用的串口（保存后不保留）";
        setText(row.cap, inUse ? "bps · 该口所有 485 设备共用"
                               : "bps · 未选用：保存后不保留");
        if (row.portSel) setEnabled(row.portSel, can);
      });
      var left = serialPortsRemaining();
      setEnabled(btnAddSerial, can && left.length > 0);
      btnAddSerial.title = left.length
        ? "从服务端枚举的串口里选一个尚未添加的口（剩 " + left.length + " 个）"
        : (Array.isArray(serialPortsCache)
           ? "服务端枚举的串口已全部添加" : "服务端未枚举到可用串口");
    }

    /** 生成一行：口（设备引用口=只读标签；手动口=未添加口的下拉）+ 波特率
     *  下拉 + 说明 + 行尾「移除」。控件都进权限置灰名单，行销毁时摘除。 */
    function appendSerialRow(port, inUse, baud, manual) {
      var sel = HSF.el("select.input.conn-select", null, []);
      SERIAL_BAUD_CHOICES.forEach(function (b) {
        sel.appendChild(HSF.el("option", {
          value: String(b), text: String(b) }));
      });
      selectOrAdd(sel, baud);
      sel.setAttribute("aria-label", port + " 波特率");
      sel.title = "串口 " + port + " 的 485 波特率（1200~921600）；" +
        "该口所有设备共用，改完随「应用采集配置」一起下发";
      var portSel = null;
      var lbl = null;
      if (manual) {
        /* 手动行：口下拉候选 = 服务端枚举里尚未添加的口（含本行现值）。
         * 排除其它手动行已占的口（它们即将/已经有自己的行），避免选到
         * 别人占用的口产生重复行。 */
        var cand = [];
        if (Array.isArray(serialPortsCache)) {
          serialPortsCache.forEach(function (p) {
            var cp = String(p || "").trim();
            if (!cp || cp === port) return;
            if (serialPortRows[cp] || serialPortsInUse()[cp]) return;
            if (manualSerialPorts.indexOf(cp) >= 0) return;
            if (cand.indexOf(cp) < 0) cand.push(cp);
          });
        }
        if (cand.indexOf(port) < 0) cand.unshift(port);
        portSel = HSF.el("select.input.conn-select", null, []);
        fillSelect(portSel, cand, port);
        portSel.setAttribute("aria-label", "待添加串口");
        portSel.title = "从服务端枚举的本机串口里选一个尚未添加的口";
        portSel.addEventListener("change", function () {
          var np = String(portSel.value || "").trim();
          if (!np || np === port) return;
          /* 换口：整节重建（保留未应用的波特率），重排设备行候选与置灰。 */
          var i = manualSerialPorts.indexOf(port);
          if (i >= 0) manualSerialPorts[i] = np;
          manualSerialBauds[np] = String(sel.value || SERIAL_BAUD_DEF);
          delete manualSerialBauds[port];
          rebuildSerialSection();
        });
      } else {
        lbl = HSF.el("span.lbl", { text: port });
      }
      var cap = HSF.el("span.caption", {
        text: inUse ? "bps · 该口所有 485 设备共用" : "bps · 未选用：保存后不保留",
      });
      var rmBtn = HSF.el("button.btn", {
        type: "button", text: "移除",
      });
      rmBtn.setAttribute("aria-label", "移除串口 " + port);
      rmBtn.addEventListener("click", function () {
        if (serialPortsInUse()[port]) return;   /* 被设备引用 ⇒ 双保险不放行 */
        var i = manualSerialPorts.indexOf(port);
        if (i >= 0) manualSerialPorts.splice(i, 1);
        delete manualSerialBauds[port];
        rebuildSerialSection();
      });
      var kids = [portSel || lbl, sel, cap, rmBtn];
      var root = HSF.el("div.form-row.serial-port-row", null, kids);
      serialSetup.appendChild(root);
      cfgControls.push(sel, rmBtn);
      if (portSel) cfgControls.push(portSel);
      serialPortRows[port] = { root: root, sel: sel, rmBtn: rmBtn,
                               portSel: portSel, lbl: lbl, cap: cap };
      serialPortOrder.push(port);
    }

    /** 重建串口小节行：初始行 = 设备行实际引用的口（顺序同设备行，
     *  每口波特率取该口第一台设备现值），其后接手动添加的口（缺省 9600，
     *  未应用改动重建时保留）。只在 populate 带了 collect 或 smart_valves
     *  节时调用——局部应答（登录/存储等）不冲小节里未应用的修改。
     *  [GET 回显覆盖] 服务端快照重铺 ⇒ 手动添加但未被选用的口清空（它们
     *  不产生任何协议键，服务端不保留）。 */
    function rebuildSerialSection() {
      var olds = [];
      Object.keys(serialPortRows).forEach(function (p) {
        var row = serialPortRows[p];
        olds.push(row.sel, row.rmBtn);
        if (row.portSel) olds.push(row.portSel);
        if (row.root.parentNode) row.root.parentNode.removeChild(row.root);
      });
      if (olds.length) cfgControlsRemove(olds);
      serialPortRows = {};
      serialPortOrder = [];
      while (serialSetup.firstChild) {
        serialSetup.removeChild(serialSetup.firstChild);
      }
      if (!Array.isArray(serialPortsCache)) {
        serialSetupRoot.style.display = "none";
        return;
      }
      serialSetupRoot.style.display = "";
      var used = serialPortsInUse();
      /* 设备引用口按设备行顺序（主表 → 逐台）去重。 */
      var usedPorts = [];
      function collectUsed(p) {
        var port = String(p || "").trim();
        if (port && used[port] && usedPorts.indexOf(port) < 0) {
          usedPorts.push(port);
        }
      }
      collectRows.forEach(function (row) {
        var conn = row[5];
        if (conn && conn[0] === "serial") collectUsed(row[6].value);
      });
      svCollectRows.forEach(function (r) { collectUsed(r.w1.value); });
      usedPorts.forEach(function (port) {
        appendSerialRow(port, true, portBaudNow(port), false);
      });
      /* 手动口：清掉已被设备引用的（已在上面按设备口行渲染）。 */
      manualSerialPorts = manualSerialPorts.filter(function (port) {
        return !used[port];
      });
      manualSerialPorts.forEach(function (port) {
        if (usedPorts.indexOf(port) >= 0) return;
        var b = parseInt(manualSerialBauds[port], 10);
        if (isNaN(b) || b < BAUD_MIN || b > BAUD_MAX) b = SERIAL_BAUD_DEF;
        appendSerialRow(port, false, b, true);
      });
      if (!serialPortOrder.length) {
        serialSetup.appendChild(caption("服务端未枚举到可用串口，" +
          "且没有设备行使用串口；可点「+ 添加串口」手动添加"));
      }
      refreshDevicePortChoices();
      syncSerialGates();
    }

    btnAddSerial.addEventListener("click", function () {
      var left = serialPortsRemaining();
      if (!left.length) return;
      var port = left[0];
      manualSerialPorts.push(port);
      manualSerialBauds[port] = SERIAL_BAUD_DEF;
      rebuildSerialSection();
    });
    /* [智能执行器逐台行 2026-12-03] 行控件挂在数组里，重铺前先从权限置灰
     * 名单（cfgControls）摘除——populate 会被反复调（入页 GET/刷新/每次
     * 应用），不摘会攒一批僵尸控件（cfgControlsRemove 同款纪律）。 */
    var svCollectRows = [];       /* [{cb, spin, name, root}]（与 items 同序） */
    var svCollectItems = [];      /* 最近一次 GET 的 items（空=未收到） */
    /* [逐台周期口径 2026-12-03] 200~60000 / 步 100 / 缺省 500——与
     * server_py proto 的 SMART_VALVE_POLL_MS_MIN/MAX/DEF 同值（写入口
     * itemPollMs 数组，逐项同范围）。 */
    var SV_POLL = { min: 200, max: 60000 };
    var SV_POLL_DEF = 500;
    /** 按服务端 items 逐台渲染采集卡行（名称 + 启用 + 周期框）。
     *  [非数组=未收到] null/undefined ⇒ 只清掉已有动态行（缺节时行不存在，
     *  其余 7 行照常——不闪变）；items 是数组才重建。 */
    function renderSvCollectRows(items, ports, bauds, units) {
      cfgControlsRemove(svCollectRows.map(function (r) { return r.cb; }));
      cfgControlsRemove(svCollectRows.map(function (r) { return r.spin; }));
      cfgControlsRemove(svCollectRows.map(function (r) { return r.w1; }));
      cfgControlsRemove(svCollectRows.map(function (r) { return r.w3; }));
      while (svCollectRows.length) {
        var row = svCollectRows.pop();
        if (row.root && row.root.parentNode)
          row.root.parentNode.removeChild(row.root);
      }
      if (!Array.isArray(items)) return;
      svCollectItems = items;
      /* [串口设置区 2026-12-07] GET 真带过 itemBaudrates 才缓存（老服务端
       * 局部数组 ⇒ 不发该键的判据之一；逐台行不再有波特率下拉，该数组同时
       * 是串口设置区回显的兜底源）。 */
      if (Array.isArray(bauds)) svBaudGet = bauds;
      items.forEach(function (it, i) {
        if (!it || typeof it !== "object") return;
        var nm = String(it.name || "?");
        var cb = HSF.el("input.check", { type: "checkbox" });
        cb.checked = it.enabled !== false;
        cb.setAttribute("aria-label", nm + " 采集");
        cb.title = "勾选 = " + nm + " 参与轮询与远程控制；不勾 = 已停用" +
          "（不采集、控制被拒；健康显示「已停用」）";
        var spin = numInput(SV_POLL.min, SV_POLL.max, 100, SV_POLL_DEF, true);
        spin.setAttribute("aria-label", nm + " 轮询周期");
        spin.title = nm + " 的 485 轮询周期（200~60000ms）；" +
          "未接线/停用的台建议放大以减少总线占用；改完下拍生效";
        /* [逐台连接参数 2026-12-04 → 串口设置区 2026-12-07] 与主表 485 行
         * 同款两格（串口下拉 + 站号）；波特率下拉取消——该台波特率随所选
         * 串口走（顶部「串口设置」小节），协议键 itemBaudrates 照发
         * （值 = 所选口的设置区值）。 */
        var w1 = HSF.el("select.input.conn-input.conn-select", null, []);
        w1.setAttribute("aria-label", nm + " 串口号");
        var w3 = HSF.el("input.input.unit-input", {
          type: "text", inputmode: "numeric", placeholder: "站号",
        });
        w3.setAttribute("aria-label", nm + " 站号");
        var pv = (Array.isArray(ports) && i < ports.length) ? ports[i] : "";
        var uv = (Array.isArray(units) && i < units.length)
          ? units[i] : it.unit;
        selectOrAdd(w1, pv);
        w3.value = (uv === null || uv === undefined) ? "" : String(uv);
        var root = HSF.el("div.sv-collect-row", null, [
          HSF.el("span", { text: nm }),
          cb,
          HSF.el("span.spin-unit", null, [
            spin, HSF.el("span.spin-suffix", { text: " ms" })]),
          w1, w3,
        ]);
        root.setAttribute("data-sv-name", nm);
        grid.appendChild(root);
        cfgControls.push(cb, spin, w1, w3);
        svCollectRows.push({ cb: cb, spin: spin, name: nm, root: root,
                             w1: w1, w3: w3 });
      });
    }
    /* [itemsEnabled/itemPollMs 与台位一一对位] 载荷按**本行数组**序发
     * （与 GET items 同序）；行数与快照数一致才随发（populate 与 apply
     * 之间快照可能已更新，错位写回 = 给错误的台下开关/周期）。 */
    function svCollectPayloads() {
      if (!Array.isArray(svCollectItems) || svCollectItems.length === 0 ||
          svCollectRows.length !== svCollectItems.length) return null;
      var en = svCollectRows.map(function (r) { return !!r.cb.checked; });
      var polls = svCollectRows.map(function (r) {
        return clampInt(r.spin, SV_POLL_DEF, SV_POLL.min, SV_POLL.max);
      });
      var out = { itemsEnabled: en, itemPollMs: polls };
      /* [逐台连接参数 2026-12-04] GET 带过数组才随发；服务端逐台校验
       * （空串/越界整包拒，文案带台号）。 */
      if (svConnSeen) {
        out.itemSerialPorts = svCollectRows.map(function (r) {
          return String(r.w1.value || "").trim();
        });
        /* [串口设置区 2026-12-07] itemBaudrates = 各台所选串口在「串口
         * 设置」小节的波特率（同口同波特率，服务端同口一致性强校验）；
         * GET 没带过 itemBaudrates（局部老服务端）⇒ 不发该键；某台拿不到
         * 值 ⇒ 整组不发（半发对不齐台位，宁可不发不写错台）。 */
        if (Array.isArray(svBaudGet)) {
          var _svBws = svCollectRows.map(function (r, i) {
            return baudForPort(r.w1.value, i);
          });
          var _svBwOk = _svBws.every(function (v) { return v !== null; });
          if (_svBwOk) out.itemBaudrates = _svBws;
        }
        /* [逐台站号 2026-12-04] 服务端逐项校验 1~247 + 同总线重复。 */
        out.itemUnits = svCollectRows.map(function (r) {
          return parseInt(String(r.w3.value || "").trim(), 10);
        });
      }
      return out;
    }
    /* [滤速 2026-11-25 用户「增加滤速显示，单位 m/h，公式瞬时流量/面积」]
     * 过滤面积（m²）在远端设置这里配；0 = 未设置（首页滤速 --）。 */
    var filterArea = fixedInput(0, 10000, 0, 3, false);
    var filterAreaRow = HSF.el("div.form-row", null, [
      HSF.el("span.lbl", { text: "滤速计算面积" }),
      HSF.el("span.spin-unit", null, [filterArea,
        HSF.el("span.spin-suffix", { text: " m²" })]),
      HSF.el("span.caption", { text: "滤速 = 瞬时流量 ÷ 面积（0 = 不计算）" }),
    ]);
    cfgControls.push(filterArea);
    var btnCollectRefresh = HSF.el("button.btn", { type: "button", text: "刷新" });
    var btnCollectApply = HSF.el("button.btn", { type: "button", text: "应用（需管理员）" });
    cfgControls.push(btnCollectApply);
    /* [拆卡 2026-12-05 用户「允许你动边界」] 模拟量通道量程与显示渐变
     * 独立成卡，自己一个应用按钮（载荷仍走 collect 节，只发本卡管的键）。 */
    var btnAnalogRefresh = HSF.el("button.btn", { type: "button", text: "刷新" });
    var btnAnalogApply = HSF.el("button.btn", {
      type: "button", text: "应用模拟量与显示（需管理员）" });
    cfgControls.push(btnAnalogApply);
    /* ---- 模拟量通道与量程（2026-11-20·对齐桌面客户端；二改：量程=下限~上限）----
     * 模拟量模块挂两台传感器：压差计（缺省 CH0，铭牌 0~1 MPa）+ 电机温度
     * 传感器（缺省 CH1，0~100 ℃）。现场维护更换传感器（换通道接线/换量程
     * 不同的表头）不用改代码。
     * [量程=下限~上限 2026-11-20 用户口径「只要填上限和下限即可」]
     * 4mA → 下限、20mA → 上限（服务端 lowValue 承载），「温度满量程」废弃。
     * [压差计负压口径] 4mA 以下按线性继续显示负压（既有特殊处理保留）。 */
    /* [通道号用下拉 2026-11-20 用户口径「是不是用下拉框更合适」] 通道是
     * 离散选择（0..模块路数-1），数字框一格格点很难受；条目数随 GET 回的
     * analogChannels 重建（缺键回落 8 路），保留选中值。 */
    var anChannels = 8;
    /* [CH0 是合法值 2026-11-24 独立复核实锅] `parseInt(x) || 1` 把合法的
     * 温度通道 CH0 吞成 CH1（回显错通道；点应用会把服务端 temp_channel
     * 从 0 静默改回 1）。只把 NaN / 缺键当缺省。 */
    function channelOr(raw, def) {
      var v = parseInt(raw, 10);
      return isNaN(v) ? def : v;
    }
    function fillChannelSelect(sel, keep) {
      var cur = (keep !== undefined) ? keep : sel.value;
      var count = Math.max(1, anChannels);
      while (sel.firstChild) sel.removeChild(sel.firstChild);
      for (var ch = 0; ch < count; ch++) {
        var opt = HSF.el("option", { text: "CH" + ch });
        opt.value = String(ch);
        sel.appendChild(opt);
      }
      sel.value = String(cur === undefined || cur === null ? 0 : cur);
      if (sel.value === "" || sel.selectedIndex < 0) sel.value = "0";
    }
    /* [统一通道下拉 2026-11-23 用户口径「通道选择都用统一的下拉框」]
     * 四台传感器（压差计/温度/压力1/压力2）的通道一律经本函数构造：
     * 同一个 <select class="input"> + fillChannelSelect（选项
     * CH0..CH{analogChannels-1}，缺省 8 路 ⇒ CH0..CH7）；不再有数字微调框。 */
    function newChannelSelect(ariaLabel, tip, keep) {
      var sel = HSF.el("select.input");
      sel.setAttribute("aria-label", ariaLabel);
      sel.title = tip;
      fillChannelSelect(sel, keep);
      return sel;
    }
    /* [压差来源 2026-11-30] 压差值从哪来：analog=压差计直读（缺省）；
     * difference=进水压力−出水压力（现场没装压差计时用两路压力算差值）。
     * 差值口径下任一路压力读不到 ⇒ 首页压差显示 --（服务端负责判定）。
     * 协议键 collect.pressSource（0x0116/0x0117，camelCase），
     * 值 analog / difference，缺省 analog（与服务端一致）。 */
    var pressSource = HSF.el("select.input");
    pressSource.setAttribute("aria-label", "压差来源");
    pressSource.title =
      "压差值从哪来：\n" +
      "直接取模拟量压差值（压差计）：按压差计通道的 4~20mA 换算；\n" +
      "进水压力−出水压力：不接压差计时用两路压力传感器算差值，" +
      "任一路读不到时首页压差显示 --";
    [["analog", "直接取模拟量压差值（压差计）"],
     ["difference", "进水压力−出水压力"]].forEach(function (p) {
      var opt = HSF.el("option", { text: p[1] });
      opt.value = p[0];
      pressSource.appendChild(opt);
    });
    pressSource.value = "analog";
    var pressSourceRow = HSF.el("div.form-row", null, [
      HSF.el("span.lbl", { text: "压差来源" }), pressSource]);
    cfgControls.push(pressSource);
    var anPressCh = newChannelSelect("压差计通道",
      "压差计接在模拟量模块的第几路（4~20mA）；换接线后在这里改", 0);
    var anPressLow = numInput(-10, 100, 0.1, 0, false);
    anPressLow.setAttribute("aria-label", "压差下限");
    anPressLow.title = "压差计量程下限（MPa）：4mA 对应的值；低于它的电流按线性继续显示为负压";
    var anPressLowWrap = HSF.el("span.spin-unit", null, [
      anPressLow, HSF.el("span.spin-suffix", { text: " MPa" })]);
    var anPressHigh = numInput(0.01, 100, 0.1, 1, false);
    anPressHigh.setAttribute("aria-label", "压差上限");
    anPressHigh.title = "压差计量程上限（MPa）：20mA 对应的值（铭牌量程，常见 1.0）";
    var anPressHighWrap = HSF.el("span.spin-unit", null, [
      anPressHigh, HSF.el("span.spin-suffix", { text: " MPa" })]);
    var anTempCh = newChannelSelect("温度传感器通道",
      "电机温度传感器接在第几路（缺省 CH1）；与压差计同一通道时温度判定失效", 1);
    /* [web 对齐桌面 2026-12-18] 定点 1 位小数框（桌面 setDecimals(1)
     * 同款，可设 75.5 这类半度值；此前 numInput+clampInt 整数口径把
     * 小数截掉）。载荷/回显同步走浮点（clampFloat / toFixed(1)）。 */
    var anTempLow = fixedInput(-100, 100, 0, 1, false);
    anTempLow.setAttribute("aria-label", "温度下限");
    anTempLow.title = "温度传感器量程下限（℃）：4mA 对应的值";
    var anTempLowWrap = HSF.el("span.spin-unit", null, [
      anTempLow, HSF.el("span.spin-suffix", { text: " ℃" })]);
    var anTempHigh = fixedInput(-50, 500, 100, 1, false);
    anTempHigh.setAttribute("aria-label", "温度上限");
    anTempHigh.title = "温度传感器量程上限（℃）：20mA 对应的值";
    var anTempHighWrap = HSF.el("span.spin-unit", null, [
      anTempHigh, HSF.el("span.spin-suffix", { text: " ℃" })]);
    /* ---- 压力1 / 压力2（2026-11-23 用户口径：新增两台压力传感器，MPa）----
     * 与压差计同一套口径：通道号（模拟量模块第几路）+ 量程下限/上限
     * （4mA→下限、20mA→上限）+ 4mA 以下是否有效（缺省 **false**，与服务端
     * 缺省一致）。协议键（collect 节，0x0116/0x0117，camelCase）：
     *   press1Channel / press1LowMpa / press1HighMpa / press1Below4Valid
     *   press2Channel / press2LowMpa / press2HighMpa / press2Below4Valid
     * 缺省通道 2/3、量程 0.0~1.0 MPa（服务端同一缺省 ⇒ 客户端不改服务端
     * 也能直接显示）。 */
    var PRESS_SENSOR_DEF = {
      press1Channel: 2, press1LowMpa: 0, press1HighMpa: 1,
      press2Channel: 3, press2LowMpa: 0, press2HighMpa: 1,
    };
    var anPress1Ch = newChannelSelect(PRESS1_LABEL + "通道",
      PRESS1_LABEL + "接在模拟量模块的第几路（4~20mA）；换接线后在这里改",
      PRESS_SENSOR_DEF.press1Channel);
    var anPress2Ch = newChannelSelect(PRESS2_LABEL + "通道",
      PRESS2_LABEL + "接在模拟量模块的第几路（4~20mA）；换接线后在这里改",
      PRESS_SENSOR_DEF.press2Channel);
    /* [通道互斥 2026-11-23 用户「会不会选择到同一个通道…互斥做了吗」]
     * 四路模拟量共用同一个模块，两个传感器选同一路 = 后建的换算表覆盖前者
     * （界面上刚配好的那台"消失"）。服务端只对压力1/压力2 挪进占用通道
     * 显式拒绝（压差计/温度沿用既有"后配置者赢"）⇒ 客户端在这里做**互斥**：
     * 其它三路已占用的 CH 在本下拉里 disabled（鼠标/键盘都选不到）；每个
     * 下拉的**当前项永远可用**（老配置若已撞号仍如实显示）；任一路改选 ⇒
     * 四路一起重算（腾出来的通道立刻可选）。 */
    var CHANNEL_SENSORS = [
      { sel: anPressCh, name: "压差计" },
      { sel: anTempCh, name: "温度传感器" },
      { sel: anPress1Ch, name: PRESS1_LABEL },
      { sel: anPress2Ch, name: PRESS2_LABEL },
    ];
    function refreshChannelExclusivity() {
      var chosen = CHANNEL_SENSORS.map(function (e) {
        return String(e.sel.value);
      });
      CHANNEL_SENSORS.forEach(function (entry, idx) {
        var opts = entry.sel.options;
        for (var k = 0; k < opts.length; k++) {
          var opt = opts[k];
          var taken = false;
          for (var j = 0; j < chosen.length; j++) {
            if (j !== idx && chosen[j] === opt.value) { taken = true; break; }
          }
          /* 选中项永远可用（否则显示在框里的值会被置灰/回退） */
          opt.disabled = taken && !opt.selected;
        }
      });
    }
    CHANNEL_SENSORS.forEach(function (entry) {
      entry.sel.addEventListener("change", refreshChannelExclusivity);
    });
    refreshChannelExclusivity();
    var anPress1Low = numInput(-10, 100, 0.1, PRESS_SENSOR_DEF.press1LowMpa, false);
    anPress1Low.setAttribute("aria-label", PRESS1_LABEL + "下限");
    anPress1Low.title = PRESS1_LABEL + "量程下限（MPa）：4mA 对应的值";
    var anPress1LowWrap = HSF.el("span.spin-unit", null, [
      anPress1Low, HSF.el("span.spin-suffix", { text: " MPa" })]);
    var anPress1High = numInput(0.01, 100, 0.1, PRESS_SENSOR_DEF.press1HighMpa, false);
    anPress1High.setAttribute("aria-label", PRESS1_LABEL + "上限");
    anPress1High.title = PRESS1_LABEL + "量程上限（MPa）：20mA 对应的值（铭牌量程，常见 1.0）";
    var anPress1HighWrap = HSF.el("span.spin-unit", null, [
      anPress1High, HSF.el("span.spin-suffix", { text: " MPa" })]);
    var anPress2Low = numInput(-10, 100, 0.1, PRESS_SENSOR_DEF.press2LowMpa, false);
    anPress2Low.setAttribute("aria-label", PRESS2_LABEL + "下限");
    anPress2Low.title = PRESS2_LABEL + "量程下限（MPa）：4mA 对应的值";
    var anPress2LowWrap = HSF.el("span.spin-unit", null, [
      anPress2Low, HSF.el("span.spin-suffix", { text: " MPa" })]);
    var anPress2High = numInput(0.01, 100, 0.1, PRESS_SENSOR_DEF.press2HighMpa, false);
    anPress2High.setAttribute("aria-label", PRESS2_LABEL + "上限");
    anPress2High.title = PRESS2_LABEL + "量程上限（MPa）：20mA 对应的值（铭牌量程，常见 1.0）";
    var anPress2HighWrap = HSF.el("span.spin-unit", null, [
      anPress2High, HSF.el("span.spin-suffix", { text: " MPa" })]);
    var anPress1Below4Row = checkRow(PRESS1_LABEL + " 4mA 以下有效（线性延续）",
      false, "勾选：低于 4mA 的电流也按线性换算（0~4mA 段有输出的传感器）；不勾：按欠量程钳到量程下限");
    var anPress2Below4Row = checkRow(PRESS2_LABEL + " 4mA 以下有效（线性延续）",
      false, "勾选：低于 4mA 的电流也按线性换算（0~4mA 段有输出的传感器）；不勾：按欠量程钳到量程下限");
    /* [4mA 以下有效 2026-11-20 用户口径「增加 0-4 有效选项」] 开=0~4 段
     * 按线性延续（压差计的负压特殊处理就是它）；关=欠量程钳到下限。
     * 压差计缺省开（4mA 以下是真负压）；温度缺省关。 */
    var anPressBelow4Row = checkRow("压差计 4mA 以下有效（负压线性延续）",
      true, "勾选：低于 4mA 的电流按线性继续显示负压（铭牌 0~1 的表可显示吸力）；不勾：按欠量程钳到量程下限");
    var anTempBelow4Row = checkRow("温度 4mA 以下有效（线性延续）",
      false, "勾选：低于 4mA 的电流按线性继续算温度（适配 0~4 段有输出的传感器）；不勾：按欠量程钳到量程下限（超温保护不会误动作）");
    /* [一台传感器一块 2026-11-23 用户口径「一堆混在一起了，一个设备一行
     * 尝试下，竖屏下再调整下都一个控件一行」] 压差计/温度/压力1/压力2
     * 各成一块 .press-cfg-dev：块头是设备名（视觉边界），块内四个控件
     * 成对排（通道下拉 / 下限 / 上限 / 「4mA 以下有效」）。
     * 宽屏块内同行（空间不足自然折行）；≤700px 每个控件独占一行、左对齐
     * （见 theme.css 的 .press-cfg-dev 规则）。 */
    function buildSensorBlock(title, chSel, lowWrap, highWrap, below4Row) {
      return HSF.el("div.press-cfg-dev", null, [
        HSF.el("div.press-cfg-dev-title", { text: title }),
        HSF.el("div.press-cfg-fields", null, [
          HSF.el("span.cfg-pair", null, [
            HSF.el("span.lbl", { text: "通道" }), chSel]),
          HSF.el("span.cfg-pair", null, [
            HSF.el("span.lbl", { text: "下限" }), lowWrap]),
          HSF.el("span.cfg-pair", null, [
            HSF.el("span.lbl", { text: "上限" }), highWrap]),
          below4Row.row,
        ]),
      ]);
    }
    cfgControls.push(anPressCh, anPressLow, anPressHigh,
                     anTempCh, anTempLow, anTempHigh,
                     anPress1Ch, anPress1Low, anPress1High,
                     anPress2Ch, anPress2Low, anPress2High,
                     anPressBelow4Row.cb, anTempBelow4Row.cb,
                     anPress1Below4Row.cb, anPress2Below4Row.cb);
    /* ---- 显示渐变范围（2026-11-24 用户「两个浊度仪的范围是不一样的，要
     * 支持在远端设置；温度和压力也支持下渐变」）----
     * 首页数值按「蓝 → 绿 → 橙 → 红」着色。这里配没有工程量程的三路：
     * 进水/出水浊度（NTU，逐台不同）+ 电箱温度（℃）；压力/电机温度沿用
     * 上面「模拟量通道与量程」的下限/上限，不重复配。
     * 只影响显示，不是报警阈值；下限必须小于上限（服务端整包校验拒绝）。 */
    function displayRangeRow(label, min, max, step, defMin, defMax, unit) {
      var cb = HSF.el("input.check", { type: "checkbox" });
      cb.checked = true;
      cb.title = "勾选=" + label + "按渐变上色；不勾=单色";
      var lo = numInput(min, max, step, defMin, false);
      lo.setAttribute("aria-label", label + "渐变下限");
      lo.title = label + "渐变下限：读数≤它显示蓝色";
      var hi = numInput(min, max, step, defMax, false);
      hi.setAttribute("aria-label", label + "渐变上限");
      hi.title = label + "渐变上限：读数≥它显示红色";
      var loWrap = HSF.el("span.spin-unit", null, [
        lo, HSF.el("span.spin-suffix", { text: " " + unit })]);
      var hiWrap = HSF.el("span.spin-unit", null, [
        hi, HSF.el("span.spin-suffix", { text: " " + unit })]);
      cfgControls.push(cb, lo, hi);
      return {
        cb: cb, lo: lo, hi: hi,
        row: HSF.el("div.form-row", null, [
          cb, HSF.el("span.lbl", { text: label }),
          HSF.el("span.cfg-pair", null, [
            HSF.el("span.lbl", { text: "下限" }), loWrap]),
          HSF.el("span.cfg-pair", null, [
            HSF.el("span.lbl", { text: "上限" }), hiWrap]),
        ]),
      };
    }
    /* [老服务端兼容] GET 里从没出现过显示渐变键 ⇒ 不随 collect 下发：
     * 旧服务端把未知键当整包错误，连采集开关一起存不上。 */
    var displayRangeSeen = false;
    /* [2026-12-03 重排] 四个 null-poll 开关行已删 ⇒ 旧的「GET 带过才随包
     * 下发」门与其载荷/回显一并摘除（服务端键保留，仅界面不再提供）。 */
    var turb1Range = displayRangeRow("进水浊度仪", 0, 1000, 0.1, 0, 20, "NTU");
    var turb2Range = displayRangeRow("出水浊度仪", 0, 1000, 0.1, 0, 20, "NTU");
    var thTempRange = displayRangeRow("电箱温度", -40, 125, 0.5, 0, 60, "℃");
    var vfdSpeedRange = displayRangeRow("电机转速", 0, 100000, 10, 0, 1440,
                                        "rpm");
    var vfdMtempRange = displayRangeRow("电机温度", -40, 300, 0.5, 0, 100,
                                        "℃");
    /* [浊度仪水温渐变 2026-12-09 用户「用自己的，新增下」] 水温是浊度仪
     * 随帧带的温度（不是模拟量通道）⇒ 渐变范围单独一档（两台共用，同一
     * 张表带的温度同一工艺），不借电箱温度的配置。恒渐变（无逐项开关）。
     * displayRangeRow 自带勾选，这里没有对应键 ⇒ 自建行（不带勾选）。 */
    var turbTempRange = (function () {
      var lo = numInput(-10, 200, 0.5, 0, false);
      lo.setAttribute("aria-label", "浊度仪水温渐变下限");
      lo.title = "浊度仪水温渐变下限：读数≤它显示蓝色";
      var hi = numInput(-10, 200, 0.5, 50, false);
      hi.setAttribute("aria-label", "浊度仪水温渐变上限");
      hi.title = "浊度仪水温渐变上限：读数≥它显示红色";
      cfgControls.push(lo, hi);
      return { lo: lo, hi: hi,
               row: HSF.el("div.form-row", null, [
                 HSF.el("span.lbl", { text: "浊度仪水温" }),
                 HSF.el("span.cfg-pair", null, [
                   HSF.el("span.lbl", { text: "下限" }), lo]),
                 HSF.el("span.cfg-pair", null, [
                   HSF.el("span.lbl", { text: "上限" }), hi]),
               ]) };
    })();
    /* [浊度仪水温渐变 2026-12-09 用户「用自己的，新增下」] 水温是浊度仪
     * 随帧带的温度（不是模拟量通道）⇒ 渐变范围单独一档（两台共用，同一
     * 张表带的温度同一工艺），不借电箱温度的配置。恒渐变（无逐项开关）。
     * displayRangeRow 自带勾选，这里没有对应键 ⇒ 自建行（不带勾选）。 */
    var turbTempRange = (function () {
      var lo = numInput(-10, 200, 0.5, 0, false);
      lo.setAttribute("aria-label", "浊度仪水温渐变下限");
      lo.title = "浊度仪水温渐变下限：读数≤它显示蓝色";
      var hi = numInput(-10, 200, 0.5, 50, false);
      hi.setAttribute("aria-label", "浊度仪水温渐变上限");
      hi.title = "浊度仪水温渐变上限：读数≥它显示红色";
      cfgControls.push(lo, hi);
      return { lo: lo, hi: hi,
               row: HSF.el("div.form-row", null, [
                 HSF.el("span.lbl", { text: "浊度仪水温" }),
                 HSF.el("span.cfg-pair", null, [
                   HSF.el("span.lbl", { text: "下限" }), lo]),
                 HSF.el("span.cfg-pair", null, [
                   HSF.el("span.lbl", { text: "上限" }), hi]),
               ]) };
    })();
    /* [渐变逐项开关 2026-11-24 用户「每一个都可以单独设置」] 压力三项没有
     * 范围控件（量程沿用模拟量），单独一行三个勾选。 */
    function gradToggle(label, key) {
      var cb = HSF.el("input.check", { type: "checkbox" });
      cb.checked = true;
      cb.title = "勾选=" + label + "按渐变上色；不勾=单色";
      cfgControls.push(cb);
      return { key: key, cb: cb };
    }
    var pressGrad = gradToggle("压差", "pressGradientEnabled");
    var press1Grad = gradToggle(PRESS1_LABEL, "press1GradientEnabled");
    var press2Grad = gradToggle(PRESS2_LABEL, "press2GradientEnabled");
    var pressGradRow = HSF.el("div.form-row", null, [
      HSF.el("span.lbl", { text: "压力渐变" }),
      HSF.el("span.lbl", { text: "压差" }), pressGrad.cb,
      HSF.el("span.lbl", { text: PRESS1_LABEL }), press1Grad.cb,
      HSF.el("span.lbl", { text: PRESS2_LABEL }), press2Grad.cb,
    ]);
    /* [2026-12-14 实机小屏显示不全] 采集表 5 列最小 ~520px，两列布局的
     * 窄列装不下 ⇒ 采集卡自身横向滚动兜底（内容可达，触摸可滑），配合
     * 下方 TWO_COL_MIN 上调（窄右区直接回单列全宽）。 */
    var cardCollect = HSF.el("div.card", { style: { overflowX: "auto" } }, [
      HSF.el("div.card-title", { text: "采集配置" }),
      /* [串口设置区 2026-12-07] 小节在卡顶（口名只读 + 每口一个波特率
       * 下拉）；老服务端没枚举 serialPorts ⇒ 整节隐藏（行内波特率走
       * GET 兜底值，协议键照发）。 */
      serialSetupRoot,
      grid,
      filterAreaRow,
      caption("流量计/两台浊度仪各按自己的周期采集（共用 485 但节拍互" +
              "不影响）；两台浊度仪是两台独立设备，采集开关各自独立。" +
              "进水调节阀逐台一行（启用 + 周期）：停用的台不参与轮询、" +
              "远程控制被拒（自动模式工艺序列不受影响），健康显示" +
              "「已停用」。改开关立即生效，改周期下一拍生效。"),
      HSF.el("div.form-row", null, [btnCollectRefresh, btnCollectApply]),
    ]);
    if (!want("采集配置")) cardCollect = null;
    /* [拆卡 2026-12-05] 压差来源 / 模拟量通道量程 / 显示渐变独立成卡：
     * 它们不是"采集哪些设备、多快采"，混在采集卡里位置不合理。 */
    var cardAnalog = HSF.el("div.card", null, [
      HSF.el("div.card-title", { text: "模拟量与显示" }),
      HSF.el("div.card-title", { text: "压差来源与模拟量通道" }),
      pressSourceRow,
      buildSensorBlock("压差计", anPressCh, anPressLowWrap, anPressHighWrap,
                       anPressBelow4Row),
      buildSensorBlock("温度传感器", anTempCh, anTempLowWrap, anTempHighWrap,
                       anTempBelow4Row),
      buildSensorBlock(PRESS1_LABEL, anPress1Ch, anPress1LowWrap, anPress1HighWrap,
                       anPress1Below4Row),
      buildSensorBlock(PRESS2_LABEL, anPress2Ch, anPress2LowWrap, anPress2HighWrap,
                       anPress2Below4Row),
      HSF.el("div.card-title", { text: "显示渐变范围（蓝 → 绿 → 红）" }),
      turb1Range.row, turb2Range.row, thTempRange.row, vfdSpeedRange.row,
      vfdMtempRange.row, turbTempRange.row, pressGradRow,
      caption("只影响首页数值的渐变色，不是报警阈值。" +
              PRESS1_LABEL + "/" + PRESS2_LABEL + "/压差直接" +
              "沿用上面「模拟量通道与量程」的下限/上限；" +
              "下限必须小于上限。"),
      HSF.el("div.form-row", null, [btnAnalogRefresh, btnAnalogApply]),
    ]);
    if (!want("模拟量与显示")) cardAnalog = null;

    /* ---- 卡 6：数据存储 ---- */
    var stEnable = checkRow("启用落盘", true);
    var stPath = HSF.el("input.input", {
      type: "text", style: { flex: "1", minWidth: "220px" },
      placeholder: "空 = 服务端程序目录\\hsf_data.db；相对路径也按程序目录展开",
    });
    var stSample = numInput(STORAGE.sampleMin, STORAGE.sampleMax, 1000,
                            STORAGE.sampleDef, true);
    /* 单位后缀在框内（参考 QSpinBox.setSuffix(" ms")，pages_other.py:5161）。 */
    var stSampleWrap = HSF.el("span.spin-unit", null, [
      stSample, HSF.el("span.spin-suffix", { text: " ms" })]);
    var stTrigger = selectEl(HISTORY_TRIGGERS,
      "持续采集入库：只要落盘开着就一直按周期记历史；\n" +
      "仅自动运行时入库：只有自动模式在跑时才记（停机期间不记）",
      "入库触发");
    var stMax = numInput(STORAGE.maxMin, STORAGE.maxMax, 50, STORAGE.maxDef, true);
    stMax.title = "0 = 不限；库达到上限后按下方策略处理";
    var stMaxWrap = HSF.el("span.spin-unit", null, [
      stMax, HSF.el("span.spin-suffix", { text: " MB" })]);
    var stMaxHint = HSF.el("span.caption", { text: "" });
    var stPolicy = selectEl(STORAGE_POLICIES, null, "写满后");
    var stKeep = numInput(1, 99, 1, STORAGE.keepDef);
    stKeep.title = "仅「分段滚动」策略用：总上限会均分到各段";
    var stPolicyHint = caption("");
    var usageFill = HSF.el("div.usage-fill");
    var usageBar = HSF.el("div.usage-bar", null, [usageFill]);
    var usageLabel = HSF.el("div.usage-label", { text: "用量：--" });
    /* [.path] 绝对路径没有折行点（无空格）⇒ 窄屏会顶出卡片与视口
     * （2026-11-20 实测：390px 下 scrollWidth=855 / clientWidth=354）。
     *   ⇒ 路径标签单独挂 .path（CSS 里给 break-all）⇒ 长路径折成多行。
     *   用量标签不挂：它是「用量：12.3 MB / 50 MB」这种按空格折行的文案。 */
    var dbPathLabel = HSF.el("div.usage-label.path", { text: "当前库文件：--" });
    var btnStorageSave = HSF.el("button.btn", { type: "button", text: "保存（需管理员）" });
    /* [长期累计 2026-12-15 用户口径] 数据存储卡底部「运行统计」：三个长期
     * 累计当前值（0x0127 读；三个分别可清）——产水量/清洗量清零出口放这里
     * （加药量清零保留在「加药计量泵参数」卡）；清零 = 服务端清对应累计 +
     * cfg runtime 写 0 落盘（另两项不变），前端 confirm 二次确认。 */
    var statProd = HSF.el("div.caption", { text: "产水量：--" });
    var statClean = HSF.el("div.caption", { text: "清洗量：--" });
    var statDose = HSF.el("div.caption", { text: "加药量：--" });
    var btnStatProdReset = HSF.el("button.btn",
      { type: "button", text: "产水量清零（危险）" });
    var btnStatCleanReset = HSF.el("button.btn",
      { type: "button", text: "清洗量清零（危险）" });
    var statStatus = caption("");
    cfgControls.push(stEnable.cb, stPath, stSample, stTrigger, stMax,
                     stPolicy, stKeep, btnStorageSave,
                     btnStatProdReset, btnStatCleanReset);
    var cardStorage = HSF.el("div.card", null, [
      HSF.el("div.card-title", { text: "数据存储（SQLite：历史/日志/报警）" }),
      stEnable.row,
      HSF.el("div.form-row", null, [
        HSF.el("span.lbl", { text: "库文件路径" }), stPath]),
      HSF.el("div.form-row", null, [
        HSF.el("span.lbl", { text: "入库周期" }), stSampleWrap]),
      HSF.el("div.form-row", null, [
        HSF.el("span.lbl", { text: "入库触发" }), stTrigger]),
      /* [label+控件成对 2026-11-24 目视实锅] 原来是 6 个裸 flex 子项，
       * 1280 档换行把「保留分段」留在行末、数字框甩到下一行最左（标签与
       * 控件分离 640px）⇒ 每对包 .cfg-pair，只整对换行。 */
      HSF.el("div.form-row", null, [
        HSF.el("span.cfg-pair", null, [
          HSF.el("span.lbl", { text: "容量上限" }), stMaxWrap]),
        stMaxHint,
        HSF.el("span.cfg-pair", null, [
          HSF.el("span.lbl", { text: "写满后" }), stPolicy]),
        HSF.el("span.cfg-pair", null, [
          HSF.el("span.lbl", { text: "保留分段" }), stKeep])]),
      stPolicyHint,
      usageBar, usageLabel, dbPathLabel,
      HSF.el("div.form-row", null, [btnStorageSave]),
      /* [不进目录三级] 用 .valve-sub-title（样式同 .sec-title 但
       * settings_toc.js 不扫它）-> 数据存储卡保持无三级小节（页 23 断言
       * 「恰好 1 个卡按钮、无三级」）。 */
      HSF.el("div.valve-sub-title", { text: "运行统计（长期累计）" }),
      statProd, statClean, statDose,
      caption("产水量/清洗量/加药量三个长期累计持久化在服务端 cfg 的" +
        " runtime 节；清零只清对应一项（另外两项不变）并立即落盘；" +
        "历史表照常记录（审计）。"),
      HSF.el("div.form-row", null,
             [btnStatProdReset, btnStatCleanReset]),
      statStatus,
    ]);
    if (!want("数据存储")) cardStorage = null;
    function syncPolicyUi() {
      var key = stPolicy.value || "ring";
      setText(stPolicyHint, STORAGE_POLICY_HINTS[key] || "");
      setEnabled(stKeep, canCfg() && key === "rotate");
    }
    function syncMaxHint() {
      var unlimited = clampInt(stMax, 0, 0, STORAGE.maxMax) === 0;
      setText(stMaxHint, unlimited ? "（0 = 不限）" : "");
    }
    stPolicy.addEventListener("change", syncPolicyUi);
    stMax.addEventListener("input", syncMaxHint);
    syncMaxHint();

    /* ---- 卡 6-2：运行保护（2026-11-15·对齐桌面客户端）----
     * 进水泵开着、流量计仍报「空管」持续到设定时长 ⇒ 按配置动作（停设备 /
     * 只报警）。时长 0 = 关闭该保护（缺省不启用：现场流量计的空管位可能
     * 长期挂着，缺省启用会"每次开泵一分钟就停线"）。
     * [2026-12-03] 卡末并入「智能执行器（485 阀位式）」小节（原独立卡
     * 删除）——故障停机复选框/只读 items 行共用卡底同一个应用按钮。 */
    var protectStop = checkRow("超时后停止设备", true,
      "勾选：超时后停变频器/进水泵并关阀；不勾：只报警、不动设备");
    var protectTimeout = numInput(0, 3600, 10, 0, false);
    protectTimeout.title = "进水泵开着且流量计报空管，持续这么久后动作；0 = 关闭该保护";
    var protectTimeoutWrap = HSF.el("span.spin-unit", null, [
      protectTimeout, HSF.el("span.spin-suffix", { text: " 秒" })]);

    /* [流量计报警位去抖 2026-11-30 用户「第三项可以做下」] 报警位连续挂
     * 这么久才进报警页（毛刺降噪，板端空管位会瞬时抖动）；0 = 立即上报。
     * 恢复仍立即显示。界面秒、协议毫秒（与服务端/桌面同口径）。
     * [web 对齐桌面 2026-12-18] min 5→0 补「0=立即上报」档（桌面
     * setSpecialValueText("立即上报") 同款：值 0 时框内显示特殊文本，
     * 聚焦清空可直接输入，失焦回写——与实例卡加速度「跟随变频器」同一
     * 套做法）。载荷读 fmDebounceValue()：特殊文本按 0 计。 */
    var protectFmDebounce = numInput(0, 600, 1, 5, false);
    protectFmDebounce.title = "流量计报警位连续挂这么久才进报警页（毛刺降噪）；0 = 立即上报。报警恢复仍立即显示";
    var FM_DEBOUNCE_SPECIAL = "立即上报";
    function fmDebounceValue() {
      if (protectFmDebounce.value === FM_DEBOUNCE_SPECIAL) return 0;
      return clampInt(protectFmDebounce, 5, 0, 600);
    }
    function syncFmDebounceSpecial() {
      var v = fmDebounceValue();
      protectFmDebounce.value =
        v <= 0 ? FM_DEBOUNCE_SPECIAL : String(v);
    }
    protectFmDebounce.addEventListener("focus", function () {
      if (protectFmDebounce.value === FM_DEBOUNCE_SPECIAL) {
        protectFmDebounce.value = "0";
      }
      try { protectFmDebounce.select(); } catch (e) { /* 不可选就算了 */ }
    });
    protectFmDebounce.addEventListener("blur", syncFmDebounceSpecial);
    syncFmDebounceSpecial();
    var protectFmDebounceWrap = HSF.el("span.spin-unit", null, [
      protectFmDebounce, HSF.el("span.spin-suffix", { text: " 秒" })]);
    /* ---- 压差过大保护（2026-11-15·对齐桌面客户端）----
     * 压差连续超上限约 2 秒 ⇒ 触发（滤芯堵塞/水路异常时泵在憋压）。
     * 上限与现场工艺强相关 ⇒ 缺省不启用，由现场自己定阈值。
     * [界面用 kPa、协议用 MPa] 800 kPa = 0.8 MPa（正常运行约 500 kPa）。 */
    var pressHighEnable = checkRow("启用压差过大保护", false,
      "不勾 = 不判压差（保护关闭）");
    var pressHighLimit = numInput(0, 10000, 10, 800, false);
    pressHighLimit.title = "压差上限（kPa）：800 kPa = 0.8 MPa";
    var pressHighStop = checkRow("触发后停止设备", true,
      "勾选：触发后停变频器/进水泵并关阀；不勾：只报警、不动设备");
    /* ---- 电机超温保护（2026-11-20·对齐桌面客户端）----
     * 电机温度（模拟量，通道在采集配置里配）连续超阈值约 2 秒 ⇒ 触发：
     * 报警（进报警表）+ 按配置停设备；锁存 —— 温度回落后也需人工复位。
     * 缺省不启用（阈值与现场电机强相关，写死必误动作）。 */
    var motorTempEnable = checkRow("启用电机超温保护", false,
      "不勾 = 不判电机温度（保护关闭）");
    /* [web 对齐桌面 2026-12-18] 定点 1 位小数框（桌面 _protect_motor_limit
     * 的 setDecimals(1) 同款，可设 75.5℃）；载荷走 clampFloat 保小数。 */
    var motorTempLimit = fixedInput(0, 200, 75, 1, false);
    motorTempLimit.title = "电机超温阈值（℃）：温度连续超过它约 2 秒即触发";
    var motorTempLimitWrap = HSF.el("span.spin-unit", null, [
      motorTempLimit, HSF.el("span.spin-suffix", { text: " ℃" })]);
    var motorTempStop = checkRow("触发后停止设备", true,
      "勾选：触发后停变频器/进水泵并关阀；不勾：只报警、不动设备");
    /* ---- 电箱超温保护（2026-11-25·对齐桌面客户端）----
     * 电箱温度来自温湿度变送器；判据/去抖/锁存与电机超温同款。
     * 缺省不启用（阈值按现场电箱散热条件定）。 */
    var boxTempEnable = checkRow("启用电箱超温保护", false,
      "不勾 = 不判电箱温度（保护关闭）");
    /* [web 对齐桌面 2026-12-18] 定点 1 位小数框（桌面 _protect_box_limit
     * 的 setDecimals(1) 同款）。 */
    var boxTempLimit = fixedInput(0, 200, 60, 1, false);
    boxTempLimit.title = "电箱超温阈值（℃）：温度连续超过它约 2 秒即触发";
    var boxTempLimitWrap = HSF.el("span.spin-unit", null, [
      boxTempLimit, HSF.el("span.spin-suffix", { text: " ℃" })]);
    var boxTempStop = checkRow("触发后停止设备", true,
      "勾选：触发后停变频器/进水泵并关阀；不勾：只报警、不动设备");
    /* ---- 压力1 / 压力2 过高保护（2026-11-25·对齐桌面客户端）----
     * 两路压力（模拟量，通道在采集配置里配）连续超上限约 2 秒 ⇒ 触发：
     * 报警（进报警表）+ 按配置停设备；锁存 —— 压力回落后也需人工复位。
     * 读不到数据时不判定；缺省不启用（阈值由现场定）。
     * [界面用 kPa、协议用 MPa] 1000 kPa = 1.0 MPa。 */
    var press1HighEnable = checkRow("启用" + PRESS1_LABEL + "过高保护", false,
      "不勾 = 不判压力1（保护关闭）");
    var press1HighLimit = numInput(0, 10000, 10, 1000, false);
    press1HighLimit.title = "压力1上限（kPa）：1000 kPa = 1.0 MPa";
    var press1HighStop = checkRow("触发后停止设备", true,
      "勾选：触发后停变频器/进水泵并关阀；不勾：只报警、不动设备");
    var press2HighEnable = checkRow("启用" + PRESS2_LABEL + "过高保护", false,
      "不勾 = 不判压力2（保护关闭）");
    var press2HighLimit = numInput(0, 10000, 10, 1000, false);
    press2HighLimit.title = "压力2上限（kPa）：1000 kPa = 1.0 MPa";
    var press2HighStop = checkRow("触发后停止设备", true,
      "勾选：触发后停变频器/进水泵并关阀；不勾：只报警、不动设备");
    var btnWaterApply = HSF.el("button.btn", { type: "button",
      text: "应用水路保护（需管理员）" });
    var btnDeviceApply = HSF.el("button.btn", { type: "button",
      text: "应用温度与设备保护（需管理员）" });
    /* ---- 智能执行器小节（2026-12-03 并入运行保护卡·对齐桌面客户端）----
     * 485 阀位式执行器故障时上报具体故障码（E01 堵转/E04 过力矩…）并
     * **始终锁存**（须人工复位）；faultStop 决定要不要同时停设备：
     * 勾 = 报警+锁存+停机，不勾 = 只报警+锁存。
     * [items 只读] 台名/总线/站号来自服务端配置（0x0116 的 items 只给
     * 界面展示，0x0117 不收它——发了会被 fail-closed 拒）。
     * [逐台行已搬 2026-12-03 采集配置卡重排·逐字执行] 逐台启用/逐台周期
     * 行改在**采集配置卡主表**（renderSvCollectRows；载荷 itemsEnabled/
     * itemPollMs 随采集卡「应用」链下发）；本卡只留 faultStop 复选框。
     * [应用按钮] **不设独立应用按钮**：沿用卡底「应用运行保护（需管理员）」
     * 一次提交——先 POST protect 成功后再 POST smart_valves（仅当已收到
     * smart_valves 快照，svConfigSeen；没收到 = 老服务端，只发 protect）。 */
    var svFaultStop = checkRow("故障时停止设备", true,
      "勾选：任一调节阀（进水调节阀/加药调节阀）故障时停止设备" +
      "（报警+锁存+停机）；不勾：只报警+锁存（需人工复位后才能再启动）");
    /* ---- 设备掉线保护（自动模式）小节（2026-12-03·对齐桌面客户端）----
     * 12 个设备 × 两复选框（掉线停机 / 禁止自动启动），载荷 device_guard
     * 节（整节下发）。[快照门 dgConfigSeen] GET 带过该节才发（老服务端
     * 不认识 ⇒ 发了整包被拒，protect/智能执行器两节不受牵连——链式提交
     * 各节各发各的）。 */
    var dgConfigSeen = false;
    var dgRows = {};              /* devKey → {stop, block} 复选框 */
    var dgGrid = HSF.el("div.cfg-grid.dg-grid");
    dgGrid.appendChild(HSF.el("span.cfg-head", { text: "设备" }));
    dgGrid.appendChild(HSF.el("span.cfg-head", { text: "掉线停机" }));
    dgGrid.appendChild(HSF.el("span.cfg-head", { text: "禁止自动启动" }));
    DG_DEVICES.forEach(function (def) {
      var stop = HSF.el("input.check", { type: "checkbox" });
      stop.setAttribute("aria-label", def[1] + "掉线停机");
      stop.title = "勾选：自动模式下" + def[1] + "掉线立即停止设备并锁存" +
        "（人工复位后才能再启动）；不勾：只报警不停机";
      var block = HSF.el("input.check", { type: "checkbox" });
      block.setAttribute("aria-label", def[1] + "禁止自动启动");
      block.title = "勾选：" + def[1] + "掉线期间不允许启动自动模式";
      cfgControls.push(stop, block);
      dgRows[def[0]] = { stop: stop, block: block };
      dgGrid.appendChild(HSF.el("span", { text: def[1] }));
      dgGrid.appendChild(stop);
      dgGrid.appendChild(block);
    });
    cfgControls.push(protectStop.cb, protectTimeout, protectFmDebounce,
                     btnWaterApply, btnDeviceApply,
                     pressHighEnable.cb, pressHighLimit, pressHighStop.cb,
                     motorTempEnable.cb, motorTempLimit, motorTempStop.cb,
                     boxTempEnable.cb, boxTempLimit, boxTempStop.cb,
                     press1HighEnable.cb, press1HighLimit, press1HighStop.cb,
                     press2HighEnable.cb, press2HighLimit, press2HighStop.cb,
                     svFaultStop.cb);
    var cardProtect = HSF.el("div.card", null, [
      HSF.el("div.card-title", { text: "水路保护" }),
      HSF.el("div.card-title", { text: "进水泵空管保护" }),
      caption("进水泵开启后，若流量计仍报「空管」并持续到设定时长，说明水路没通" +
              "（或流量计异常）：可只报警留记录，也可直接停止设备。"),
      protectStop.row,
      HSF.el("div.form-row", null, [
        HSF.el("span.lbl", { text: "空管判定时长" }), protectTimeoutWrap,
        HSF.el("span.lbl", { text: "流量计报警去抖" }), protectFmDebounceWrap,
        HSF.el("span.caption", { text: "（0 = 关闭该保护）" })]),
      HSF.el("div.card-title", { text: "压差过大保护" }),
      caption("压差连续超过上限并持续约 2 秒即触发（滤芯堵塞/水路异常时泵会" +
              "憋压，继续跑会伤设备）。上限与现场工艺相关，请按实际情况设定；" +
              "不启用则不判。"),
      pressHighEnable.row,
      HSF.el("div.form-row", null, [
        HSF.el("span.lbl", { text: "压差上限" }),
        HSF.el("span.spin-unit", null, [pressHighLimit,
          HSF.el("span.spin-suffix", { text: " kPa" })])]),
      pressHighStop.row,
      HSF.el("div.card-title", { text: PRESS1_LABEL + "过高保护" }),
      caption("压力1连续超过上限并持续约 2 秒即触发：报警（记录到报警表）" +
              "并可停止设备。压力传感器接在哪一路、量程多少，在「采集配置 →" +
              " 模拟量通道与量程」里配。读不到数据时不判定。不启用则不判。"),
      press1HighEnable.row,
      HSF.el("div.form-row", null, [
        HSF.el("span.lbl", { text: PRESS1_LABEL + "上限" }),
        HSF.el("span.spin-unit", null, [press1HighLimit,
          HSF.el("span.spin-suffix", { text: " kPa" })])]),
      press1HighStop.row,
      HSF.el("div.card-title", { text: PRESS2_LABEL + "过高保护" }),
      caption("压力2连续超过上限并持续约 2 秒即触发：报警（记录到报警表）" +
              "并可停止设备。压力传感器接在哪一路、量程多少，在「采集配置 →" +
              " 模拟量通道与量程」里配。读不到数据时不判定。不启用则不判。"),
      press2HighEnable.row,
      HSF.el("div.form-row", null, [
        HSF.el("span.lbl", { text: PRESS2_LABEL + "上限" }),
        HSF.el("span.spin-unit", null, [press2HighLimit,
          HSF.el("span.spin-suffix", { text: " kPa" })])]),
      press2HighStop.row,
      HSF.el("div.form-row", null, [btnWaterApply]),
    ]);
    if (!want("水路保护")) cardProtect = null;

    var cardDevice = HSF.el("div.card", null, [
      HSF.el("div.card-title", { text: "温度与设备保护" }),
      HSF.el("div.card-title", { text: "电机超温保护" }),
      caption("电机温度连续超过阈值并持续约 2 秒即触发：报警（记录到报警表）" +
              "并可停止设备。报警锁存 —— 温度回落后也需人工复位才能再启动。" +
              "温度传感器接在哪一路、量程多少，在「采集配置 → 模拟量通道与" +
              "量程」里配。不启用则不判。"),
      motorTempEnable.row,
      HSF.el("div.form-row", null, [
        HSF.el("span.lbl", { text: "超温阈值" }), motorTempLimitWrap]),
      motorTempStop.row,
      HSF.el("div.card-title", { text: "电箱超温保护" }),
      caption("电箱温度（温湿度变送器）连续超过阈值并持续约 2 秒即触发：" +
              "报警（记录到报警表）并可停止设备。报警锁存 —— 温度回落后也" +
              "需人工复位才能再启动。不启用则不判。"),
      boxTempEnable.row,
      HSF.el("div.form-row", null, [
        HSF.el("span.lbl", { text: "超温阈值" }), boxTempLimitWrap]),
      boxTempStop.row,
      HSF.el("div.card-title", { text: "设备掉线保护（自动模式）" }),
      caption("设备掉线 = 采不到数据（离线或数据过期）。勾选「掉线停机」：" +
              "自动模式下该设备掉线立即停止设备并锁存（人工复位后才能再" +
              "启动）；勾选「禁止自动启动」：该设备掉线期间不允许启动自动" +
              "模式。缺省都不勾。被禁用（未勾采集）的设备不算掉线。"),
      dgGrid,
      HSF.el("div.card-title", { text: "调节阀故障保护" }),
      caption("进水调节阀（485 阀位式）与加药调节阀（RS485 比例阀）故障时" +
              "上报具体故障并锁存；勾选则同时停止设备，不勾只报警+锁存" +
              "（需人工复位）。启用与轮询周期在「采集配置」卡里配。"),
      svFaultStop.row,
      HSF.el("div.form-row", null, [btnDeviceApply]),
    ]);
    if (!want("温度与设备保护")) cardDevice = null;

    /* ---- 卡 6-3：相机（2026-11-19·对齐桌面客户端）----
     * 服务端自己去拉相机的 RTSP、解码、抽帧；客户端在「相机」页看画面。
     * [帧率档跟随相机自身] 实测本相机能力表的帧率只有 1/10/15/20（码值
     * 65536+fps）⇒ 下拉给这四档 + 2/5（低于相机帧率，服务端抽帧）；
     * **没有 25/30 档**（相机本身就没有）。
     * [口令不回显] 服务端只回 hasPassword、不回明文 ⇒ 留空 = 不改。 */
    var camEnabled = checkRow("启用相机", false,
      "勾选：服务端开始拉流；不勾：服务端不采集");
    /* [连接方式 + 地址框两用 2026-11-20 用户口径「mac 和 ip 合并成一个
     * 输入框，根据下拉是 ip 或 mac」] 切下拉时框内容/占位符跟着换，
     * 两边的值都留在缓存里（切来切去不丢）；协议仍是 ip/mac 两键各发各的。 */
    var camAddrIp = "";
    var camAddrMac = "";
    var camResolve = selectEl(
      [["ip", "按 IP 连接"], ["mac", "按 MAC 连接（相机动态 IP）"]],
      "按 MAC：服务端每次连接前把 MAC 解析成当前 IP（先查本机 ARP，" +
      "查不到对网段探测一轮再查）——相机换了 DHCP 地址也能自动跟上",
      "相机连接方式");
    var camAddr = HSF.el("input.input", { type: "text", value: "",
      placeholder: "相机 IP，如 192.168.1.181" });
    camAddr.setAttribute("aria-label", "相机地址（IP 或 MAC）");
    camAddr.title = "按 IP 连接时填相机 IP；按 MAC 连接时填相机 MAC" +
      "（冒号/连字符/裸 hex 都认，相机标签或路由器 DHCP 列表里能查到）";
    function syncCamAddr() {
      if (camResolve.value === "mac") {
        camAddr.placeholder = "相机 MAC，如 AA:BB:CC:DD:EE:FF";
        camAddr.value = camAddrMac;
      } else {
        camAddr.placeholder = "相机 IP，如 192.168.1.181";
        camAddr.value = camAddrIp;
      }
    }
    camResolve.addEventListener("change", function () {
      if (camResolve.value === "mac") {
        camAddrIp = String(camAddr.value || "").trim();
      } else {
        camAddrMac = String(camAddr.value || "").trim();
      }
      syncCamAddr();
    });
    var camPort = numInput(1, 65535, 1, 554, false);
    camPort.setAttribute("aria-label", "相机端口");
    var camReconnect = checkRow("断线重连", true,
      "勾选：断线后每隔「重连间隔」自动重试；不勾：断线后停在错误提示上，重新点「应用」才再试");
    var camReconnectS = numInput(1, 3600, 5, 5, true);
    camReconnectS.setAttribute("aria-label", "重连间隔");
    camReconnectS.title = "断线后每隔多少秒重试一次（1~3600 秒）";
    var camReconnectSWrap = HSF.el("span.spin-unit", null, [
      camReconnectS, HSF.el("span.spin-suffix", { text: " 秒" })]);
    var camUser = HSF.el("input.input", { type: "text", value: "admin" });
    camUser.setAttribute("aria-label", "相机账号");
    var camPass = HSF.el("input.input", { type: "password", value: "" });
    camPass.setAttribute("aria-label", "相机口令");
    camPass.placeholder = "留空 = 不改";
    var camStream = selectEl(
      [["main", "主码流（高分辨率）"], ["minor", "子码流（低分辨率，推荐）"]],
      "取哪一路码流", "相机码流");
    var camFps = selectEl(
      [["1", "1 fps"], ["2", "2 fps（抽帧）"], ["5", "5 fps（抽帧）"],
       ["10", "10 fps"], ["15", "15 fps"], ["20", "20 fps"]],
      "跟随相机自身档位（1/10/15/20）；2/5 为服务端抽帧", "相机帧率");
    var camWidth = numInput(128, 4096, 64, 704, false);
    camWidth.setAttribute("aria-label", "画面宽度");
    var camQuality = numInput(1, 100, 10, 80, false);
    camQuality.setAttribute("aria-label", "相机画质");
    /* [相机三键 2026-11-21] 传输/编码/本端解码——桌面端同款三项，
     * 缺省值照 proto CAMERA_*_DEF（stream / h264 / auto）。 */
    var camTransport = selectEl(CAM_TRANSPORTS,
      "画面直传=服务端不解码直接转发编码流（20fps，省 CPU）；" +
      "JPEG 转发=老路（排查兜底用）", "相机传输方式");
    var camCodec = selectEl(CAM_CODECS,
      "H.264 全端可解；H.265 带宽减半但需浏览器/终端支持", "相机编码");
    var camHw = selectEl(CAM_HW_DECODES,
      "本端（浏览器）解码方式；服务端直传时本项只影响画面显示端",
      "本端解码");
    var camState = HSF.el("span.caption", { text: "" });
    var btnCamApply = HSF.el("button.btn", { type: "button",
      text: "应用相机配置（需管理员）" });
    btnCamApply.addEventListener("click", applyCamera);
    cfgControls.push(camEnabled.cb, camAddr, camPort, camUser, camPass,
                     camStream, camFps, camWidth, camQuality,
                     camTransport, camCodec, camHw,
                     camResolve, camReconnect.cb, camReconnectS,
                     btnCamApply);
    var cardCamera = HSF.el("div.card", null, [
      HSF.el("div.card-title", { text: "相机" }),
      caption("服务端连接网络相机并采集画面，客户端在「相机」页观看。" +
              "帧率跟随相机自身能力（1/10/15/20 fps）；画质越大越清晰、" +
              "画面越大、占用带宽越多。"),
      camEnabled.row,
      HSF.el("div.form-row", null, [
        HSF.el("span.lbl", { text: "连接方式" }), camResolve,
        HSF.el("span.lbl", { text: "地址" }), camAddr,
        HSF.el("span.lbl", { text: "端口" }), camPort,
        /* [2026-11-22 触达] 用 label 行（带「断线重连」文字）而不是裸
         * checkbox：裸框命中区只有 22px，触摸下难点；label 整行 ≥44px。 */
        camReconnect.row, camReconnectSWrap]),
      HSF.el("div.form-row", null, [
        HSF.el("span.lbl", { text: "账号" }), camUser,
        HSF.el("span.lbl", { text: "口令" }), camPass]),
      HSF.el("div.form-row", null, [
        HSF.el("span.lbl", { text: "码流" }), camStream,
        HSF.el("span.lbl", { text: "帧率" }), camFps,
        HSF.el("span.lbl", { text: "画面宽度" }), camWidth,
        HSF.el("span.lbl", { text: "画质" }), camQuality]),
      /* [相机三键 2026-11-21] 三项单独一行——塞进上行在窄窗会被压窄裁字。 */
      HSF.el("div.form-row", null, [
        HSF.el("span.lbl", { text: "传输" }), camTransport,
        HSF.el("span.lbl", { text: "编码" }), camCodec,
        HSF.el("span.lbl", { text: "本端解码" }), camHw]),
      HSF.el("div.form-row", null, [btnCamApply, camState]),
    ]);
    if (!want("相机")) cardCamera = null;

    /* ---- 卡 7：变频器参数（0x011B 读真实值/写/回读刷新）----
     * 显示值一律是**服务端从驱动器回读**的工程值（应答 params[].value）——
     * 绝不显示提交值；写后用应答的 params 刷新（「已写入并回读确认」才算
     * 成功）。读 = 登录即可；写 = 管理员（输入框随管理权限置灰，照本页
     * 「改了应用不上就别让人误以为生效」的口径）。 */
    var vfdGrid = HSF.el("div.cfg-grid");
    var vfdStateLabel = caption("变频器：--");
    var vfdStatus = caption("尚未读取（连上服务端后自动读取一次，" +
                            "或点「刷新（读真实值）」）");
    var btnVfdRefresh = HSF.el("button.btn",
                               { type: "button", text: "刷新（读真实值）" });
    var btnVfdApply = HSF.el("button.btn",
                             { type: "button", text: "应用到变频器（需管理员）" });
    btnVfdApply.title = "把「写入值」逐项写进变频器，并按应答的回读值刷新显示";
    cfgControls.push(btnVfdApply);
    var cardVfdParams = HSF.el("div.card", null, [
      HSF.el("div.card-title", { text: "变频器参数" }),
      caption("P1 电机铭牌组（0xF100~0xF105）。当前值是服务端刚从变频器回读" +
              "的真实值（不是本地缓存的提交值）；写入后自动回读确认。变频器" +
              "运行中服务端拒绝写参数（RunLocked：请先停止再写）。"),
      vfdStateLabel,
      vfdGrid,
      vfdStatus,
      HSF.el("div.form-row", null, [btnVfdRefresh, btnVfdApply]),
    ]);
    if (!want("变频器参数")) cardVfdParams = null;

    /* ---- 卡：加药流量计参数（0x0122 写 K24 寄存器 / 485 校时；2026-12-13
     * 三端补齐）---- 单价/单位/系数/校正脉冲/时间单位逐项发一条 op
     * （服务端逐项 fail-closed）；「485 校时」把服务端当前时间写进表内；
     * 清总累计是**危险操作**（前端二次确认）。写=PERM_DEVICE_CONTROL
     * （操作者及以上，与桌面/服务端同闸；服务端终审）。 */
    var dfpPrice = fixedInput(0, 655.35, 0, 2);
    dfpPrice.title = "寄存器 0x0011（/100）；写后回读确认";
    var dfpUnit = selectEl(
      [[1, "夸脱 QTS"], [2, "品脱 PTS"], [3, "升 L"], [4, "加仑 GAL"],
       [5, "压强 PA"], [6, "立方米 m³"], [7, "千克 KG"]],
      "寄存器 0x0012 单位码；写后回读确认", "K24 单位");
    var dfpCoeff = fixedInput(0.001, 65.535, 1, 3);
    dfpCoeff.title = "寄存器 0x0013（/1000）；1000=1.000 不修正";
    var dfpPulse = numInput(0, 65535, 1, 0);
    dfpPulse.title = "寄存器 0x0014 校正脉冲数；写后回读确认";
    var dfpTunit = selectEl([[0, "分钟"], [1, "小时"]],
      "寄存器 0x0019；平均流速/时间戳的时间单位", "K24 时间单位");
    var dfpState = caption("加药流量计：--");
    var dfpStatus = caption("尚未读取（进页会自动拉一次快照）");
    var btnDfpRefresh = HSF.el("button.btn",
                               { type: "button", text: "回读当前参数" });
    var btnDfpApply = HSF.el("button.btn",
                             { type: "button", text: "应用参数（需操作者及以上）" });
    var btnDfpSync = HSF.el("button.btn",
                            { type: "button", text: "485 校时（需操作者及以上）" });
    var btnDfpClear = HSF.el("button.btn",
                             { type: "button", text: "清总累计（危险）" });
    var cardDosingFlowParams = HSF.el("div.card", null, [
      HSF.el("div.card-title", { text: "加药流量计参数" }),
      caption("单价/单位/系数/校正脉冲/时间单位写仪表寄存器（写后自动回" +
              "读，显示的始终是回读值）；「485 校时」把服务端当前时间写" +
              "进流量计。清总累计会抹掉表内总累计读数（不可恢复）。"),
      dfpState,
      HSF.el("div.form-row", null, [
        HSF.el("span.lbl", { text: "单价" }), dfpPrice,
        HSF.el("span.caption", { text: "元" })]),
      HSF.el("div.form-row", null, [
        HSF.el("span.lbl", { text: "单位" }), dfpUnit]),
      HSF.el("div.form-row", null, [
        HSF.el("span.lbl", { text: "系数" }), dfpCoeff]),
      HSF.el("div.form-row", null, [
        HSF.el("span.lbl", { text: "校正脉冲" }), dfpPulse]),
      HSF.el("div.form-row", null, [
        HSF.el("span.lbl", { text: "时间单位" }), dfpTunit]),
      dfpStatus,
      HSF.el("div.form-row", null,
             [btnDfpRefresh, btnDfpApply, btnDfpSync]),
      HSF.el("div.form-row", null, [btnDfpClear]),
    ]);
    if (!want("加药流量计参数")) cardDosingFlowParams = null;

    /* ---- 卡：加药计量泵参数（0x0124 快照 / 0x0125 写；2026-12-12）----
     * maxFlowLpm / maxFreq 是服务端配置（不是泵寄存器，FC06 改不到），自动
     * 模式按 flowSet(L/h) / maxFlowLpm(L/h) × maxFreq 公式给泵频率（服务端
     * 算，界面只显示；2026-12-15 计量泵最大流量改 L/h，键名沿用）。
     * [回读不撒谎] 进页自动拉一次快照（dppFetched 闸），显示值取应答键面。 */
    var dppMaxFlow = HSF.el("input.ctrl", {
      type: "number", min: "0.1", max: "1000", step: "0.001", value: "10" });
    dppMaxFlow.title = "最大流量 L/h（服务端配置，0.1~1000）";
    /* [最大频率 2026-12-14] 满标频率原始值（int 1~180，缺省 180；
     * 180=固件实测满量程，受控写 200 被固件钳到 180）。 */
    var dppMaxFreq = HSF.el("input.ctrl", {
      type: "number", min: "1", max: "180", step: "1", value: "180" });
    dppMaxFreq.title = "满标频率原始值（1~180，缺省 180）";
    /* [百分比换算系数 2026-12-14] 厂家说 200=100% 未必准 ⇒ 系数修正
     * 设备原始码↔百分比换算（缺省 1.0=老口径）。 */
    var dppPctFactor = HSF.el("input.ctrl", {
      type: "number", min: "0.1", max: "10", step: "0.1", value: "1" });
    dppPctFactor.title = "百分比换算系数（0.1~10，缺省 1.0）";
    var dppState = caption("加药计量泵：--");
    var dppStatus = caption("尚未读取（进页会自动拉一次快照）");
    var btnDppRefresh = HSF.el("button.btn",
                               { type: "button", text: "回读当前参数" });
    var btnDppApply = HSF.el("button.btn",
                             { type: "button", text: "应用参数（需管理员）" });
    /* [加药量清零 2026-12-15] 危险钮（与「清总累计」同款二次确认模式）：
     * 服务端往历史表插 0 基准行 + 显示锚定态复位，不动 K24 仪表。 */
    var btnDppReset = HSF.el("button.btn",
                             { type: "button", text: "加药量清零（危险）" });
    /* [2026-12-12 权限闸] 输入框 + 应用 + 回读钮全部随管理权限置灰
     * （对齐桌面 A6vc6z 全页只读审计口径，不漏新增控件）。 */
    cfgControls.push(dppMaxFlow, dppPctFactor, dppMaxFreq,
                     btnDppApply, btnDppRefresh, btnDppReset);
    var cardDosingPumpParams = HSF.el("div.card", null, [
      HSF.el("div.card-title", { text: "加药计量泵参数" }),
      caption("最大流量与最大频率（原始值，缺省 180）是服务端配置，写后" +
              "落盘；自动模式按 flowSet / 最大流量 × 最大频率 的公式给泵" +
              "频率。在线状态来自设备采集，改动需管理员。"),
      dppState,
      HSF.el("div.form-row", null, [
        HSF.el("span.lbl", { text: "最大流量" }), dppMaxFlow,
        HSF.el("span.caption", { text: "L/h" })]),
      HSF.el("div.form-row", null, [
        HSF.el("span.lbl", { text: "最大频率" }), dppMaxFreq]),
      HSF.el("div.form-row", null, [
        HSF.el("span.lbl", { text: "换算系数" }), dppPctFactor,
        HSF.el("span.caption", { text: "缺省 1.0" })]),
      dppStatus,
      HSF.el("div.form-row", null, [btnDppRefresh, btnDppApply]),
      HSF.el("div.form-row", null, [btnDppReset]),
    ]);
    if (!want("加药计量泵参数")) cardDosingPumpParams = null;

    /* ---- 卡 8：登录策略 ---- */
    var loginAnon = checkRow("允许匿名登录（只读）", false);
    var loginConcur = checkRow("允许同账并发（同账户多端在线）", false);
    var loginMax = numInput(0, 256, 1, 0, true);   /* 初值 0=不限（参考 QSpinBox min 起步） */
    loginMax.title = "0 = 不限";
    /* 单位后缀在框内（参考 QSpinBox.setSuffix(" 个")，pages_other.py:5268）。 */
    var loginMaxWrap = HSF.el("span.spin-unit", null, [
      loginMax, HSF.el("span.spin-suffix", { text: " 个" })]);
    var btnLoginSave = HSF.el("button.btn", { type: "button", text: "应用登录策略（需管理员）" });
    cfgControls.push(loginAnon.cb, loginConcur.cb, loginMax, btnLoginSave);
    var cardLogin = HSF.el("div.card", null, [
      HSF.el("div.card-title", { text: "登录策略（账号）" }),
      loginAnon.row, loginConcur.row,
      HSF.el("div.form-row", null, [
        HSF.el("span.lbl", { text: "会话上限" }), loginMaxWrap,
        HSF.el("span.caption", { text: "（0 = 不限）" })]),
      caption("写入立即对下一次登录生效并落盘 hsf_login_policy.json；" +
              "已在线会话不受影响（关闭同账并发不会踢人）。"),
      HSF.el("div.form-row", null, [btnLoginSave]),
    ]);
    if (!want("登录策略")) cardLogin = null;

    /* ==================== 页内导航（TOC）+ 宽屏两列 ====================
     * [2026-11-22 用户口径] PC 横屏此前只有 980px 上限（1600×900 下右侧
     * 空 400+px），且 10 张顶层卡没有页内导航。这里只加**表现层**：
     *   · TOC 条目 = 10 张顶层卡（卡内子标题「模拟量通道与量程/压差过大
     *     保护/电机超温保护」不进 TOC）；
     *   · ≥1100px：左 TOC sticky + 右侧卡片两列（按实测高度切分，保住
     *     卡片顺序）；右侧不足两列宽（≈880px）时回落单列，避免表单挤爆；
     *   · <1100px：.settings-toc 隐藏、.settings-cards/.settings-col 走
     *     display:contents ⇒ 卡片仍是 .settings-page 的直接 flex 子项，
     *     原单列布局与顺序不变（两列切分始终是「前缀/后缀」且按原顺序
     *     回填 DOM ⇒ 窄屏 DOM 顺序 = 原 0..10，不靠 order 兜底）。
     * 滚动容器是 .page-host（不是 window）⇒ 全部滚动/监听都对 host 做。 */
    var tocItems = [
      { label: "运行模式", card: cardMode },
      { label: "自动运行", card: cardAutoRun },
      { label: "自动模式配置", card: cardAutoCfg },
      { label: "连接信息", card: cardConn },
      { label: "采集配置", card: cardCollect },
      { label: "模拟量与显示", card: cardAnalog },
      /* [拆卡 2026-12-05 用户「允许你动边界」] 原「运行保护」一张卡拆成
       * 水路保护 / 温度与设备保护，各有自己的应用按钮。 */
      { label: "水路保护", card: cardProtect },
      { label: "温度与设备保护", card: cardDevice },
      { label: "数据存储", card: cardStorage },
      { label: "相机", card: cardCamera },
      { label: "变频器参数", card: cardVfdParams },
      { label: "加药流量计参数", card: cardDosingFlowParams },
      { label: "加药计量泵参数", card: cardDosingPumpParams },
      { label: "登录策略", card: cardLogin },
    ];
    /* [拆 6 页 2026-12-11] 只留本页要建的卡（**不出现 card:null 的条目**：
     * 空条目会让页内目录出现点不动的条目、scrollspy 拿 null 去量高度）。
     * cards=null ⇒ 12 条全留（页 14 单页形态 / 旧调用逐字不变）。 */
    tocItems = tocItems.filter(function (it) {
      return it.card && (wantAll || want(it.label));
    });

    var colLeft = HSF.el("div.settings-col");
    var colRight = HSF.el("div.settings-col");
    var cardsWrap = HSF.el("div.settings-cards", null, [colLeft, colRight]);
    tocItems.forEach(function (it) { colLeft.appendChild(it.card); });

    /* [2026-11-30 二级折叠目录] 平铺目录改「一级分组按钮（展开/收起，
     * 默认全收起）+ 二级卡片按钮（点击定位）」；工厂在 settings_toc.js
     * （与页 13 本地设置共用一份）。tocGo/tocItems 逻辑原样保留。
     * [拆 6 页 2026-12-11] 页内目录的组按**本页实际留着的卡**过滤
     * （REMOTE_TOC_GROUPS 是六组全集；本页只有 1~4 张卡）：
     *   · 只剩一组 ⇒ 二级按钮**平铺**（组名仍作一级标题语义，但不再
     *     要求先展开——单组折叠等于整列空白，用户要的是"导航看得见"）；
     *   · 多组 ⇒ 照工厂的折叠原样。
     * 组名与组内 label 一个都不删（labels 仍按精确匹配）。 */
    var tocGroups = REMOTE_TOC_GROUPS.map(function (g) {
      var kept = g[1].filter(function (label) {
        return tocItems.some(function (it) { return it.label === label; });
      });
      return [g[0], kept];
    }).filter(function (g) { return g[1].length > 0; });

    /* [单组平铺 2026-12-11] 拆页后本页只剩一个导航组（19：运行控制 4 张 /
     * 20：采集与显示 2 张 / 21：运行保护 2 张 / 22：设备参数 2 张 /
     * 23·24：各 1 张）⇒ 「组名 + 先展开」在这一页没有分组信息量，只让
     * 用户多点一次。改用工厂的 **flatSingle** 选项：不渲染组按钮，直接
     * 平铺该组每张卡；卡片按钮走**完整的**二级/三级逻辑（卡名 + 三级小节
     * 箭头）——与桌面端 SettingsToc 的单组平铺逐项同口径。
     *
     * [为什么不能「每卡一组」] 那条路让每张卡自成一组的直达按钮（工厂
     * 「组名==卡名 ⇒ 直达」规则），该分支在扫描小节**之前 return** ⇒
     * 卡按钮没有 toc-arrow、没有三级容器，自动模式配置卡的 9 个小节整片
     * 丢失（真浏览器实测：页 19 只出 4 个直达）。 */
    var flatSingle = (tocGroups.length === 1);

    var toc = HSF.buildSettingsToc({
      cards: tocItems.map(function (it) {
        return { label: it.label, card: it.card };
      }),
      groups: tocGroups,
      flatSingle: flatSingle,
      host: host,
      minWidth: 1100,
      onJump: function (card, idx) { tocGo(idx); },
    });
    var tocRoot = toc.root;

    var page = HSF.el("div.settings-page.settings-page--toc", null, [
      HSF.el("div.settings-head", null, [
        HSF.el("span.page-head-title", { text: pageTitle || "远端设置" }),
        HSF.el("span.page-head-sub.caption", {
          text: pageSubtitle || "服务端运行模式与连接信息",
        }),
      ]),
      tocRoot, cardsWrap,
    ]);
    HSF.replaceChildren(host);
    host.appendChild(page);

    /* ==================== TOC 滚动 / 高亮 / 两列分配 ====================
     * [offset] 目标卡顶端留 10px（页头滚动出去后，卡片标题贴在 TOC 同一
     * 水平线附近；不是 0 ⇒ 不被 .page-host 的上内边距/滚动条压住标题）。
     * [高亮] 滚动事件 rAF 节流（root 是 .page-host）；取「顶端已越过视口
     * 参考线且 top 最大」的那张卡 = 最近刚开始的那张，单列时就是常见的
     * scrollspy，两列时取更靠下开始的一张；点击后先立即置高亮，并在
     * 平滑滚动窗口内抑制滚动重算（否则会一路闪过高亮）。 */
    var SCROLL_OFFSET = 10;
    var wideMq = window.matchMedia("(min-width: 1100px)");
    /* [2026-12-14 实机小屏显示不全] 880 → 1160：板端 1356 触摸屏右区
     * ≈950px，旧阈值走两列各 ≈470px，采集表（5 列最小 ~520px）被裁
     * （「串口/IP」截断、站号列不可见）。1160 ⇒ 窄右区回单列全宽；
     * 1920 宽屏右区 ≈1560 仍两列各 ≈775，不受影响。 */
    var TWO_COL_MIN = 1160;       /* 两列各 ≈575px（卡内 ≈550px）；再窄
                                     「采集配置」的 cfg-grid（最小 ≈394px）
                                     会横向溢出 ⇒ 回落单列 */
    var lastWrapW = 0;
    var resizeTimer = 0;
    var spyRaf = 0;
    var clickGuardUntil = 0;

    function cardTopInHost(card) {
      return card.getBoundingClientRect().top - host.getBoundingClientRect().top +
             host.scrollTop;
    }

    function setTocActive(idx) {
      /* [2026-11-30 折叠目录] 高亮委托给工厂：二级按钮从组件拿
       * （toc.childButtons），且**只高亮可见按钮**（组收起时不点亮
       * 看不见的条目）。 */
      toc.applyCurrent(idx);
    }

    function tocGo(idx) {
      var top = cardTopInHost(tocItems[idx].card) - SCROLL_OFFSET;
      if (top < 0) top = 0;
      clickGuardUntil = Date.now() + 700;
      setTocActive(idx);
      if (typeof host.scrollTo === "function") {
        host.scrollTo({ top: top, behavior: "smooth" });
      } else {
        host.scrollTop = top;
      }
    }

    function updateTocFromScroll() {
      if (!wideMq.matches) return;
      var line = host.getBoundingClientRect().top + SCROLL_OFFSET;
      var best = -1;
      var bestTop = -Infinity;
      tocItems.forEach(function (it, i) {
        var t = it.card.getBoundingClientRect().top;
        if (t <= line + 1 && t > bestTop) { bestTop = t; best = i; }
      });
      /* 滚到底时末张卡的顶端到不了参考线 ⇒ 直接高亮最后一条。
         只在真的有滚动余量时生效：内容整页放得下时不算「到底」。 */
      if (host.scrollHeight - host.clientHeight > 8 &&
          host.scrollTop + host.clientHeight >= host.scrollHeight - 4) {
        best = tocItems.length - 1;
      }
      if (best < 0) best = 0;
      setTocActive(best);
    }

    function onHostScroll() {
      if (spyRaf) return;
      spyRaf = requestAnimationFrame(function () {
        spyRaf = 0;
        if (Date.now() < clickGuardUntil) return;
        updateTocFromScroll();
      });
    }

    /* 按实测卡高**贪心**分两列：每张放进当前累计高较矮的一列
     * （HSF.balanceColumns）。比前缀/后缀切一刀更稳：
     *   · 卡片高度差极大（自动模式配置 vs 连接信息），前缀切法总量虽
     *     接近，但矮列会提前结束 ⇒ 滚到下半屏时半屏空白（2026-11-22
     *     真机实拍）；
     *   · 贪心把两列高差压在「最高一张卡」以内，两列基本同时结束。
     * [窄屏必须并回左列] 贪心会改变 DOM 顺序（display:contents 下直接
     * 反映为视觉顺序）⇒ 窄屏所有卡按原顺序回左列，移动端顺序与改造前
     * 完全一致（右列留空、display:contents 展平不影响）。 */
    var cardList = tocItems.map(function (it) { return it.card; });

    function restoreCardOrder() {
      cardList.forEach(function (c) { colLeft.appendChild(c); });
    }

    function layoutCardColumns(force) {
      if (!wideMq.matches) {
        cardsWrap.classList.remove("cols-2");
        cardsWrap.classList.add("cols-1");
        restoreCardOrder();
        lastWrapW = 0;                 /* 回窄屏后下次进来必须重新量 */
        return;
      }
      var w = cardsWrap.clientWidth;
      var two = w >= TWO_COL_MIN;
      /* 宽度变化 <80px 且列数没变 ⇒ 不必重排（拖动窗口时不抖）。 */
      if (!force && two === cardsWrap.classList.contains("cols-2") &&
          Math.abs(w - lastWrapW) < 80) return;
      lastWrapW = w;
      cardsWrap.classList.remove("cols-1");
      if (!two) {
        cardsWrap.classList.add("cols-1");
        restoreCardOrder();
        return;
      }
      cardsWrap.classList.add("cols-2");
      HSF.balanceColumns(cardList, colLeft, colRight);
    }

    /* [异步填充后必须重量 2026-11-22 实拍] 远端设置的卡是配置 GET 回来
     * 才填满的：挂载那一刻卡是空的 ⇒ 首量高度偏小、分栏切点失真；数据
     * 到达后卡长高，用户的观感就是"下半屏一边空、一边全是卡"。
     * ResizeObserver 盯每张卡的尺寸（宽不变只长高），200ms 防抖后按
     * 最终高度重分一次。移动卡本身不改卡尺寸 ⇒ 不会自激。 */
    var cardObserver = null;
    var rebalanceTimer = 0;
    if (typeof ResizeObserver === "function") {
      cardObserver = new ResizeObserver(function () {
        clearTimeout(rebalanceTimer);
        rebalanceTimer = setTimeout(function () {
          layoutCardColumns(true);
          if (Date.now() >= clickGuardUntil) updateTocFromScroll();
        }, 200);
      });
      cardList.forEach(function (c) { cardObserver.observe(c); });
    }

    function onWindowResize() {
      clearTimeout(resizeTimer);
      resizeTimer = setTimeout(function () { layoutCardColumns(false); }, 200);
    }

    host.addEventListener("scroll", onHostScroll, { passive: true });
    window.addEventListener("resize", onWindowResize);
    layoutCardColumns(true);
    updateTocFromScroll();        /* 入页即按当前滚动位给首条高亮 */

    /* ==================== 模式块 / 循环节 ==================== */
    /* ---- 按钮灯闪烁（2026-11-24 用户定案）----
     * 三盏灯各自亮/灭毫秒；auto 节的 lights 子节（服务端 tick ~100ms）。
     * 只影响灯，不影响启停逻辑。 */
    function buildLightsSection() {
      var rows = [caption("自动模式下：切到自动且可启动、或停稳后，启动灯闪（提示可启动）；" +
        "下发停止后 VFD 减速或阀门未关完期间停止灯闪，全部停稳后常亮；" +
        "需要复位时复位灯闪。下列为各灯" +
        "「亮 / 灭」毫秒（服务端节拍约 100ms）。")];
      autoLights = {};
      BLINK_LIGHTS.forEach(function (row) {
        var on = numInput(BLINK.min, BLINK.max, BLINK.step, BLINK.onDef);
        var off = numInput(BLINK.min, BLINK.max, BLINK.step, BLINK.offDef);
        on.title = "亮多少毫秒（" + BLINK.min + "~" + BLINK.max + "）";
        off.title = "灭多少毫秒（" + BLINK.min + "~" + BLINK.max + "）";
        /* 行首是 span 不是 <label> ⇒ 显式给无障碍名（同 selectEl 口径）。 */
        on.setAttribute("aria-label", row[1] + "亮（毫秒）");
        off.setAttribute("aria-label", row[1] + "灭（毫秒）");
        cfgControls.push(on, off);      /* 无管理权限随整卡置灰 */
        autoLights[row[0]] = { on: on, off: off };
        rows.push(HSF.el("div.form-row", null, [
          HSF.el("span.lbl", { text: row[1] }),
          HSF.el("span.lbl", { text: "亮" }), on,
          HSF.el("span.lbl", { text: "灭" }), off,
          HSF.el("span.lbl", { text: "ms" }),
        ]));
      });
      return HSF.el("div", null,
        [HSF.el("div.sec-title", { text: "按钮灯闪烁" })].concat(rows));
    }

    /* [调节阀自动整定 2026-12-05] 与桌面客户端同款两步协议：
     * start 立即回包 → 1s 一次 status（轮询兼保活）→ done 回填 Kp/Ki/Kd。
     * 整定本身不落盘：用户确认后按「应用自动配置」保存。
     * 服务端闸：必须手动模式、自动运行已停止、没有别的整定在跑。
     * [PID 全局化 2026-12-09] 整定入口随 Kp/Ki/Kd 挪到全局 PID 区
     * （buildGlobalPidSection）；模式块/循环实例不再有整定按钮。 */
    function autoTuneRegulator(rid, nm, w) {
      if (!linkReady()) {
        HSF.statusMessage("未连接服务端，无法自动整定");
        return;
      }
      if (!app.canPerm(PERM.AUTO_CONTROL)) {
        HSF.statusMessage("权限不足：自动整定需要管理员账户");
        return;
      }
      var m = store.get("mode") || {};
      if (m.known && m.auto) {
        HSF.statusMessage("自动模式下不允许整定（先切换到手动）");
        return;
      }
      if (m.autoRunning === true) {
        HSF.statusMessage("自动运行中不允许整定（先停止自动运行）");
        return;
      }
      if (w.tuning || w.tune.disabled) return;
      w.tuning = true;
      w.tune.disabled = true;
      w.tune.textContent = "整定中…";
      setText(w.hint, "正在阶跃整定（约 10~15 秒）…");
      w.hintRow.style.display = "";
      var polls = 0;
      var timer = null;

      function finish(ok, doc) {
        if (!w.tuning) return;
        w.tuning = false;
        if (timer !== null) {
          window.clearInterval(timer);
          timer = null;
        }
        w.tune.textContent = "自动整定";
        w.tune.disabled = false;
        if (ok) {
          var kp = parseFloat(doc.kp);
          var ki = parseFloat(doc.ki);
          var kd = parseFloat(doc.kd);
          var gain = parseFloat(doc.gain);
          var u0 = parseFloat(doc.u0);
          var u1 = parseFloat(doc.u1);
          if (!isNaN(kp)) w.kp.value = kp.toFixed(2);
          if (!isNaN(ki)) w.ki.value = ki.toFixed(2);
          if (!isNaN(kd)) w.kd.value = kd.toFixed(2);
          var text = nm + " 整定完成：Kp=" + (isNaN(kp) ? "?" : kp.toFixed(2))
            + " Ki=" + (isNaN(ki) ? "?" : ki.toFixed(2))
            + (isNaN(gain) ? "" : "（增益 " + gain.toFixed(4))
            + (isNaN(u0) || isNaN(u1) ? "" : "，开度 " + u0.toFixed(1)
               + "→" + u1.toFixed(1) + "%")
            + (isNaN(gain) ? "" : "）")
            + "；按「应用自动配置」保存";
          setText(w.hint, text);
          HSF.statusMessage(text);
        } else {
          var err = (doc && (doc.err || doc.message)) || "未知";
          setText(w.hint, nm + " 整定失败：" + err);
          HSF.statusMessage(nm + " 整定失败：" + err);
        }
      }

      function poll() {
        polls += 1;
        if (polls > 40) {
          finish(false, { err: "整定超时（>40 秒）" });
          return;
        }
        withTimeout(HSF.api.valveAutotune({ device: rid, action: "status" }),
                    "整定状态查询").then(function (doc) {
          if (!doc) {
            finish(false, { err: "服务端应答为空" });
          } else if (doc.ok === false) {
            finish(false, doc);
          } else if (doc.done) {
            finish(true, doc);
          }
        });
      }

      withTimeout(HSF.api.valveAutotune({ device: rid, action: "start" }),
                  "启动自动整定").then(function (doc) {
        if (!doc || doc.ok === false) {
          finish(false, doc || { err: "服务端应答为空" });
          return;
        }
        timer = window.setInterval(poll, 1000);
        poll();
      });
    }

    /* [调节阀控制组件 2026-12-05] 单模式块与循环实例卡**共用**：
     * 两台阀各自「控制方式（固定开合度/流量闭环）+ 对应工艺参数」。
     * [PID 全局化 2026-12-09 用户「PID 不用每个模式都设置，挪出去单独
     * 设置，每个模式只要选择即可」] Kp/Ki/Kd 输入、「自动整定」与
     * 「同步 PID」按钮从本组件删除（整定入口挪全局 PID 区
     * buildGlobalPidSection）；载荷只发工艺三键 mode/openPct/flowSet。
     * vcDoc 可空（全部缺省）；返回 {root, vc, controls, values()}。
     * 固定开度与流量设定两套控件按控制方式互斥显示（控制方式恒在）。 */
    function buildValveControls(vcDoc) {
      var root = HSF.el("div");
      var vc = {};
      var controls = [];
      /* [闭环口径 2026-12-07 用户订正] 进水调节阀闭环稳定的是**瞬时流量**
       * （m³/h，与主流量计同单位）——不是滤速；过滤面积只服务首页
       * 「滤速显示」（滤速=流量÷面积的显示换算项，与闭环无关）。 */
      /* [停用计量泵呈现 2026-12-15] 加药流量计与加药调节阀都停用后，
       * 原 dosingValve 项物理上已变成计量泵供电频率控制 ⇒ 统一呈现
       * 「加药计量泵」/「频率控制」（值 1~180）/设定 L/h；配置键与
       * 数值语义不改（fixed 档存的就是泵频率原始值）。与桌面
       * _ValveControlEditor 同口径。 */
      [["inletValve", "进水调节阀", " m³/h", 10],
       ["dosingValve", "加药计量泵", " L/h", 2]].forEach(function (spec) {
        var rid = spec[0];
        var nm = spec[1];
        var suffix = spec[2];
        var defSet = spec[3];
        var isDosing = rid === "dosingValve";
        var sub = (vcDoc && typeof vcDoc === "object" && vcDoc[rid]) || {};
        var mode = HSF.el("select.input", null, [
          HSF.el("option", { value: "fixed",
                             text: isDosing ? "频率控制" : "固定开合度" }),
          HSF.el("option", { value: "flow", text: "流量闭环" }),
        ]);
        mode.value = sub.mode === "flow" ? "flow" : "fixed";
        mode.title = isDosing
          ? "频率控制：直接给到泵频率（流量闭环：按 K24 实测流量用 PID " +
            "自动调节频率，设定 L/h 内部换算对齐）"
          : "固定开合度：直接给到设定开度；流量闭环：按测量值用 " +
            "PID 自动调节开度";
        var openp = isDosing
          ? fixedInput(1, 180, 50, 0, false)
          : fixedInput(0, 100, 50, 1, false);
        if (isFinite(parseFloat(sub.openPct))) {
          openp.value = isDosing
            ? String(parseInt(parseFloat(sub.openPct), 10))
            : parseFloat(sub.openPct).toFixed(1);
        }
        openp.title = isDosing
          ? "频率控制模式下的泵频率（1~180，180=满量程）"
          : "固定开合度模式下的阀开度（0~100%）";
        var flow = fixedInput(0, 100000, defSet, 2, false);
        if (isFinite(parseFloat(sub.flowSet))) {
          flow.value = parseFloat(sub.flowSet).toFixed(2);
        }
        flow.title = "流量闭环设定值（进水=瞬时流量 m³/h，与主流量计同单位；" +
          "加药=计量泵目标流量 L/h，K24 实测 L/min 内部换算对齐）";
        /* [PID 全局化 2026-12-09] 原模式块里的 Kp/Ki/Kd 输入、「自动
         * 整定」与「同步 PID」按钮已删——PID 全局一份（auto 节
         * valvePid 子节），见 buildGlobalPidSection。 */
        var openLbl = HSF.el("span.lbl", {
          text: isDosing ? "频率" : "固定开度" });
        var openWrap = HSF.el("span.spin-unit", null, [
          openp, HSF.el("span.spin-suffix",
                        { text: isDosing ? "" : " %" })]);
        var modeRow = HSF.el("div.form-row", null, [
          HSF.el("span.lbl", { text: "控制方式" }), mode, openLbl, openWrap]);
        var flowRow = HSF.el("div.form-row", null, [
          HSF.el("span.lbl", { text: "流量设定" }),
          HSF.el("span.spin-unit", null, [
            flow, HSF.el("span.spin-suffix", { text: suffix })]),
        ]);
        function syncRows() {
          var flowMode = mode.value === "flow";
          openLbl.style.display = flowMode ? "none" : "";
          openWrap.style.display = flowMode ? "none" : "";
          flowRow.style.display = flowMode ? "" : "none";
        }
        mode.addEventListener("change", syncRows);
        syncRows();
        /* [2026-12-14 用户「导航树里这些阀子项不用显示」] 调节阀子标题
         * 用 .valve-sub-title（样式同 .sec-title）而不是 .sec-title ——
         * settings_toc.js 只扫描 .sec-title/.press-cfg-dev-title 生成
         * 页内目录，换类后这些"进水/加药调节阀"子项不再挤进导航树。 */
        root.appendChild(HSF.el("div.valve-sub-title", { text: nm }));
        root.appendChild(modeRow);
        root.appendChild(flowRow);
        controls.push(mode, openp, flow);
        var vcRef = { mode: mode, open: openp, flow: flow,
                      sync: syncRows };
        vc[rid] = vcRef;
      });
      return {
        root: root,
        vc: vc,
        controls: controls,
        values: function () {
          /* [PID 全局化 2026-12-09] 工艺三键（kp/ki/kd 走全局 valvePid）。 */
          var out = {};
          ["inletValve", "dosingValve"].forEach(function (rid) {
            var w = vc[rid];
            var openp = parseFloat(w.open.value);
            var flow = parseFloat(w.flow.value);
            out[rid] = {
              mode: w.mode.value === "flow" ? "flow" : "fixed",
              openPct: isNaN(openp) ? 50 : Math.max(0, Math.min(100, openp)),
              flowSet: isNaN(flow) ? 0 : Math.max(0, Math.min(100000, flow)),
            };
          });
          return out;
        },
      };
    }

    /* [PID 全局化 2026-12-09 用户「PID 不用每个模式都设置，挪出去单独
     * 设置，每个模式只要选择即可」] 全局 PID 区（自动配置卡内、模式块
     * 之后）：两台调节阀**各一套** Kp/Ki/Kd（auto 节顶层 valvePid 子节，
     * 键名与 server_py proto.AUTO_PID_KEY/AUTO_VC_DEVICES 逐字同值；
     * 缺省 5/1/0、范围 0~1000，与 proto.AUTO_VC_{KP,KI,KD}_DEF 同口径）。
     * 「自动整定」沿用既有 0x0123 两步接线（start 立即回包 + 1s 轮询
     * status，autoTuneRegulator 原样复用），结果只回填这里的框，按
     * 「应用自动配置」保存；模式块/循环实例只配工艺三键。
     * 返回 {root, pid, controls}；pid[阀id] = {kp,ki,kd,tune,hint,
     * hintRow,tuning}（autoTuneRegulator 的 w 形状）。 */
    function buildGlobalPidSection() {
      var inner = HSF.el("div");
      var pid = {};
      var controls = [];
      [["inletValve", "进水调节阀"],
       ["dosingValve", "加药调节阀"]].forEach(function (spec) {
        var rid = spec[0];
        var nm = spec[1];
        var kp = fixedInput(0, 1000, 5, 2, false);
        var ki = fixedInput(0, 1000, 1, 2, false);
        var kd = fixedInput(0, 1000, 0, 2, false);
        kp.title = ki.title = kd.title =
          "全局流量闭环 PID 参数（输出=开度%，误差=工程单位；" +
          "所有模式与循环实例共用这一套）";
        var tuneBtn = HSF.el("button.btn", {
          type: "button", text: "自动整定" });
        tuneBtn.title = "按当前流量闭环做阶跃试算并估算 Kp/Ki/Kd" +
          "（约 10~15 秒；需手动模式、自动运行已停止）；" +
          "结果只回填，按「应用自动配置」保存";
        var tuneHint = HSF.el("span.caption", { text: "" });
        var hintRow = HSF.el("div.form-row", null, [tuneHint]);
        hintRow.style.display = "none";
        var ref = { kp: kp, ki: ki, kd: kd,
                    tune: tuneBtn, hint: tuneHint, hintRow: hintRow,
                    tuning: false };
        tuneBtn.addEventListener("click", function () {
          autoTuneRegulator(rid, nm, ref);
        });
        pid[rid] = ref;
        controls.push(kp, ki, kd, tuneBtn);
        cfgControls.push(kp, ki, kd, tuneBtn);   /* 无管理权限随整卡置灰 */
        inner.appendChild(HSF.el("div.form-row", null, [
          HSF.el("span.lbl", { text: nm }),
          HSF.el("span.lbl", { text: "Kp" }), kp,
          HSF.el("span.lbl", { text: "Ki" }), ki,
          HSF.el("span.lbl", { text: "Kd" }), kd,
          tuneBtn,
        ]));
        inner.appendChild(hintRow);
      });
      /* [流量闭环自学习 2026-12-10 用户「阈值可以在远端设置」] 只暴露
       * 跃迁阈值；学习表是服务端产物（GET 回显样本数，只读）。
       * [逐阀 2026-12-10 用户「这个跃迁值是进水流量吧，那加药呢」] 两台
       * 阀量纲不同（进水 m³/h / 加药 L/h，缺省跃迁阈值 0.3——原值口径，
       * 2026-12-15 仅订正单位标签）⇒ 阈值逐阀一份、各带单位。 */
      var learnJumps = {};
      var learnRow = HSF.el("div", null, null);
      [["inletValve", "进水调节阀", "m³/h", 1.0],
       ["dosingValve", "加药计量泵", "L/h", 0.3]].forEach(function (sp) {
        var rid = sp[0];
        var j = fixedInput(0.1, 100, sp[3], 2, false);
        j.title = "闭环设定与实测流量偏差超过该值才用自学习预测值跃迁" +
          "（0.1~100 " + sp[2] + "，缺省 " + sp[3].toFixed(2) +
          "）；范围内偏差仍由 PID 逐拍调整";
        learnJumps[rid] = j;
        controls.push(j);
        cfgControls.push(j);   /* 无管理权限随整卡置灰 */
        learnRow.appendChild(HSF.el("div.form-row", null, [
          HSF.el("span.lbl", { text: sp[1] + " 跃迁阈值" }),
          HSF.el("span.spin-unit", null, [j,
            HSF.el("span.spin-suffix", { text: " " + sp[2] })]),
        ]));
      });
      var learnHint = HSF.el("span.caption", { text: "" });
      learnRow.appendChild(HSF.el("div.form-row", null, [learnHint]));
      return {
        root: HSF.el("div", null, [
          HSF.el("div.sec-title", { text: "调节阀 PID（全局）" }),
          caption("PID 不逐模式配：两台调节阀各一套 Kp/Ki/Kd，所有模式与" +
                  "循环实例共用；模式块与循环实例只选控制方式、固定开度" +
                  "与流量设定。改完按卡底「应用自动配置」保存。"),
          inner,
          HSF.el("div.sec-title", { text: "流量闭环自学习" }),
          caption("服务端运行期自动学习「阀门开度 → 流量」对照表（每台" +
                  "调节阀一本，随运行时间滚动更新）。偏差超过跃迁阈值时" +
                  "直接跳到查表预测开度，再由 PID 细调。"),
          learnRow,
        ]),
        pid: pid,
        controls: controls,
        jumps: learnJumps,
        learnHint: learnHint,
      };
    }

    function buildModeBlock(modeId, modeName, devs) {
      var names = devs.map(function (d) { return d.name; });
      var devCombo = HSF.multiCheckCombo(names, {
        /* [禁用设备过滤 2026-12-18] values = 业务 id（勾选态由 populate
         * 回显；禁用过滤在 populateAuto 按快照 setItems 重建条目）。 */
        values: devs.map(function (d) { return d.id; }),
        allText: "全部设备", emptyText: "未选择",
        initial: "none", minChecked: 0,
        tip: "勾选该模式要启动的设备（可多选；点外面收起）",
      });
      var rpm = numInput(RPM.min, RPM.max, 1, RPM.def);
      /* 单位后缀在框内（参考 rpm.setSuffix(" rpm")，pages_other.py:5287）。 */
      var rpmSuffix = HSF.el("span.spin-suffix", { text: " rpm" });
      var rpmWrap = HSF.el("span.spin-unit", null, [rpm, rpmSuffix]);
      var hzHint = HSF.el("span.caption", { text: "" });
      function syncHz() {
        var v = clampInt(rpm, RPM.def, RPM.min, RPM.max);
        /* 折算：参考端 "折算 ≈ %.1f Hz" % (v/额定rpm*额定hz)
         * （pages_other.py:5390-5392）——用 round-half-even（HSF.
         * fmtFixedHalfEven）而不是 toFixed，否则 900rpm 这类「正好一半」
         * 的档位两端会差 0.1Hz（参考 31.2 / web 31.3）。 */
        setText(hzHint, "折算 ≈ " +
          HSF.fmtFixedHalfEven(v / RPM.ratedRpm * RPM.ratedHz, 1) + " Hz");
      }
      rpm.addEventListener("input", syncHz);
      syncHz();
      /* [2026-11-25 用户「搅拌机变频器增加加速度设置，用指定的加速度加速
       * 到设定转速」] 加速度 rpm/s；0=跟随变频器当前加速时间。
       * 从 0 到本模式设定转速约 stirRpm / stirAccelRpmS 秒。 */
      var accel = numInput(ACCEL.min, ACCEL.max, 10, ACCEL.def);
      var accelWrap = HSF.el("span.spin-unit", null, [
        accel, HSF.el("span.spin-suffix", { text: " rpm/s" })]);
      var accelHint = HSF.el("span.caption", { text: "" });
      function syncAccel() {
        var a = clampInt(accel, ACCEL.def, ACCEL.min, ACCEL.max);
        var r = clampInt(rpm, RPM.def, RPM.min, RPM.max);
        setText(accelHint, a <= 0
          ? ""
          : "≈ " + HSF.fmtFixedHalfEven(r / a, 1) + " 秒");
      }
      accel.addEventListener("input", syncAccel);
      rpm.addEventListener("input", syncAccel);
      syncAccel();
      var reverse = selectEl([["0", "正转"], ["1", "反转"]], null, "方向");
      var rstStop = checkRow("停止时关阀复位", true,
        "停止自动运行时：勾选=把电动球阀关回原位；不勾=阀保持现状");
      var rstEstop = checkRow("急停时关阀复位", false,
        "急停时：勾选=把电动球阀关回原位；不勾=阀保持现状（缺省，急停只停泵与变频器）");
      /* [换相策略 2026-11-26 实例化] 两个策略下拉从**单模式块**搬进了
         下方「自动循环」的**实例设置卡**（策略逐实例可配）——单模式块
         不再有它们（服务端对 modes 里的旧策略键是「忽略不报错」）。 */
      cfgControls.push(devCombo.root, rpm, reverse, accel,
                       rstStop.cb, rstEstop.cb);
      var root = HSF.el("div.auto-block", null, [
        HSF.el("div.sec-title", { text: modeName }),
        HSF.el("div.form-row", null, [
          HSF.el("span.lbl", { text: "启动设备" }), devCombo.root]),
        HSF.el("div.form-row", null, [
          HSF.el("span.lbl", { text: "搅拌电机" }), rpmWrap, hzHint,
          HSF.el("span.lbl", { text: "方向" }), reverse]),
        HSF.el("div.form-row", null, [
          HSF.el("span.lbl", { text: "加速度" }), accelWrap, accelHint]),
        HSF.el("div.form-row", null, [
          HSF.el("span.lbl", { text: "阀复位" }), rstStop.row, rstEstop.row]),
      ]);
      /* [调节阀控制 2026-12-05 用户口径] 两台调节阀各自可配「固定开合
       * 度」或「流量闭环（PID）」：
       *   · 进水调节阀：闭环量 = 瞬时流量（m³/h，与主流量计同单位；
       *     过滤面积只服务首页滤速显示换算，与闭环无关 [2026-12-07 订正]）
       *   · 加药调节阀：闭环量 = 加药流量计瞬时值（与快照同单位）
       * 未选中该阀时服务端把它关回（AutoController._step_regulators）。 */
      var vcEditor = buildValveControls(null);
      root.appendChild(vcEditor.root);
      var vc = vcEditor.vc;
      cfgControls.push.apply(cfgControls, vcEditor.controls);

      return { id: modeId, devCombo: devCombo, rpm: rpm, reverse: reverse,
               accel: accel, accelHint: accelHint, syncAccel: syncAccel,
               rstStop: rstStop.cb, rstEstop: rstEstop.cb, root: root, vc: vc };
    }

    /* ==================== 自动循环（组合模式「自动」·实例列表） ====================
     *
     * [实例化契约 2026-11-26 用户定案] cycle.instances = 有序数组，每个
     * 元素一个「模式实例」，顺序＝循环顺序（第一个＝起始实例，末位回绕
     * 首位）；**同一模式可重复出现多次**，实例之间互不相干、各自带全套
     * 参数（四触发/设备/转速/方向/加速度/阀复位/换相策略）。
     * [载荷] 本页只发 {enabled, instances}；旧键（cycleModes/stageCfg/六
     * 扁平键）是服务端的派生兼容视图，不再从本页提交。
     * [老服务端] GET 缺 instances ⇒ 用旧键派生视图合成**只读**显示
     * （编辑控件禁用 + 状态行提示），**绝不发送 instances 键**——旧版
     * 服务端对未知键是整包拒，发了会把同包的 modes/lights 一起搭进去。
     *
     * [结构] 一行 = 一个实例：序号标题（「产水模式1」/「产水模式2」，titles
     * 规则）+「设置」（展开该实例设置卡）+上移/下移/删除；列表上方的
     * 「添加实例」= 模式下拉 +「添加」按钮（同模式可重复添加；达
     * AUTO_CYCLE_INSTANCES_MAX ⇒ 置灰 + tooltip「最多 32 个实例」）。
     */
    function buildCycleSection() {
      cycle.enabled = checkRow("启用自动循环模式", CYCLE.enabledDef);
      window.__cycLog = window.__cycLog || [];
      window.__cycLog.push({ what: "buildCycleSection" });
      cycle.list = [];              /* 实例行对象数组（顺序＝循环顺序） */
      /* 服务端回显里出现过的键（老服务端没有 ⇒ 不发，免得整包被拒）。 */
      cycle.serverKeys = {};
      cycle.readOnly = true;        /* 回显到 instances 前按老服务端只读 */
      cycle.updating = false;
      /* [顶层总循环次数 2026-11-27] 用户动过才发（老服务端对未知键整包拒；
         服务端回显过该键 ⇒ 也可以发）。 */
      cycle.topRepeatDirty = false;
      cycle.topRepeat = numInput(CYCLE.topRepeatMin, CYCLE.topRepeatMax, 1,
                                 CYCLE.topRepeatDef);
      cycle.topRepeat.title =
        "整个循环计划完整跑完几轮后自动停止（" + CYCLE.topRepeatMin + "~" +
        CYCLE.topRepeatMax + "；0 = 一直循环）";
      cycle.topRepeat.setAttribute("aria-label", "总循环次数");
      cycle.topRepeat.addEventListener("input", function () {
        cycle.topRepeatDirty = true;
        /* [web 对齐桌面 2026-12-18] 与实例列表共用「有未应用的修改」提示
         * （桌面 _on_cycle_top_changed 同款：同一次「应用自动配置」下发）。 */
        cycleMarkDirty();
      });
      var topRepeatRow = HSF.el("div.form-row", null, [
        HSF.el("span.lbl", { text: "总循环次数" }),
        HSF.el("span.spin-unit", null, [cycle.topRepeat,
          HSF.el("span.spin-suffix", { text: " 轮" })]),
        HSF.el("span.caption", { text:
          "0 = 一直循环；N≥1 = 展开计划完整跑完 N 轮后自动停止" +
          "（启动时生效，运行中改要停止再启动）" })]);
      cycle.listBox = HSF.el("div.cycle-list");
      /* 添加实例：下拉（四个单模式 + 「组合」）+ 添加按钮。
         [组合 2026-11-27] value="group" 的一行是**容器**（递归嵌套，最多
         CYCLE_GROUP.depthMax 层组）；组内子实例不在顶层列表展开。 */
      cycle.addSel = selectEl(CYCLE_INSTANCE_POOL,
        "选择要追加的循环实例（同一模式可重复添加，各自独立配置；" +
        "「组合」= 组内可再嵌套多个模式并设定循环次数）",
        "添加实例的模式");
      cycle.addBtn = HSF.el("button.btn", { type: "button", text: "添加" });
      cycle.addBtn.title =
        "把下拉里的模式/组合追加为新的循环实例（同一模式可重复添加）";
      cycle.addBtn.setAttribute("aria-label", "添加循环实例");
      cycle.addBtn.addEventListener("click", cycleAddInstance);
      cycle.readHint = caption("");
      /* [web 对齐桌面 2026-12-18] 「⚠ 有未应用的修改」常驻脏提示行（桌面
       * _cycle_state_hint 同款——2026-11-27 工作流实证：用户改完实例没点
       * 「应用自动配置」→ 服务端根本没收到，是「设置没生效」的真实原因）。
       * 干净时空文本（:empty 隐藏，不占行高）；置脏黄字警示。 */
      cycle.dirtyHint = HSF.el("div.caption.cycle-dirty-hint");
      /* 实例行内的任何控件改动（勾选/阈值/方向/设备多选/策略…）都冒泡到
       * listBox ⇒ 一处监听全覆盖；结构操作（增删/移位）不产生 input/change
       * ⇒ 在各自函数里显式 markDirty。回显期间（cycle.updating）不算用户
         动作，不置脏。 */
      ["input", "change"].forEach(function (ev) {
        cycle.listBox.addEventListener(ev, function () {
          if (!cycle.updating) cycleMarkDirty();
        });
      });
      cycle.enabled.cb.addEventListener("change", cycleMarkDirty);
      cfgControls.push(cycle.enabled.cb, cycle.topRepeat, cycle.addSel,
                       cycle.addBtn);
      var sec = HSF.el("div", null, [
        HSF.el("div.sec-title", { text: "自动循环（组合模式「自动」）" }),
        /* [web 对齐桌面 2026-12-18] 切换条件清单补「浊度」（桌面
         * hint_cycle：「压差 / 进水压力 / 出水压力 / 浊度 / 定时，
         * 至少启用其一」——此前漏了浊度两路）。 */
        caption("循环按下面实例列表的顺序跑：第一个是起始实例，最后一个的" +
                "下一个回到第一个（闭环）；同一模式可以出现多次（例如两段" +
                "产水夹一段反洗）。每个实例点「设置」展开各自的切换条件" +
                "（压差/" + PRESS1_LABEL + "/" + PRESS2_LABEL + "/浊度/定时，先到先切）与设备/转速/方向/" +
                "加速度/阀复位/换相策略；「上移/下移」调顺序，「删除」移除。" +
                "「组合」是容器：组内可再加模式或子组合，并可设定该组序列" +
                "的循环次数（展开 = 组内顺序 × 次数，最多 " +
                CYCLE_GROUP.depthMax + " 层嵌套）。"),
        cycle.dirtyHint,
        cycle.enabled.row,
        topRepeatRow,
        HSF.el("div.form-row", null, [
          HSF.el("span.lbl", { text: "添加实例" }),
          cycle.addSel, cycle.addBtn]),
        cycle.readHint,
        cycle.listBox,
      ]);
      window.__cycLog.push({ what: "builtRows", rows: cycle.list.length });
      cycleRenderOrder();
      return sec;
    }

    /** 把若干控件从通用权限闸名单（cfgControls）里摘除——行销毁时调用，
     *  否则重铺一遍就攒一批僵尸控件（refreshBeat 会对它们反复 setEnabled）。 */
    function cfgControlsRemove(els) {
      for (var i = cfgControls.length - 1; i >= 0; i--) {
        if (els.indexOf(cfgControls[i]) >= 0) cfgControls.splice(i, 1);
      }
    }

    /** 顶层行入口（cycle.list）：组合 ⇒ 组行；单模式 ⇒ 普通实例行。 */
    function cycleAppendRow(inst) {
      if (inst && inst.mode === CYCLE_GROUP.mode) {
        return cycleAppendGroupRow(inst, null);
      }
      return cycleMakeInstanceRow(inst, null);
    }

    /** 组内追加一行（进 parentGroup.children）：组合可再嵌套（递归，
     *  层数由 CYCLE_GROUP.depthMax 兜住——组分发器自己判深度）。 */
    function cycleAppendChildRow(parentGroup, inst) {
      if (inst && inst.mode === CYCLE_GROUP.mode) {
        return cycleAppendGroupRow(inst, parentGroup);
      }
      return cycleMakeInstanceRow(inst, parentGroup);
    }

    /* [web 对齐桌面 2026-12-18] 「⚠ 有未应用的修改」脏标志（桌面
     * _cycle_set_dirty/_cycle_mark_dirty 同款）。函数声明提升 ⇒ 建卡前
     * 被调也安全（dirtyHint 未建时只记账不刷文本）。 */
    function cycleMarkDirty() { cycleSetDirty(true); }
    function cycleSetDirty(dirty) {
      cycle.dirty = !!dirty;
      if (cycle.dirtyHint) {
        setText(cycle.dirtyHint, cycle.dirty
          ? "⚠ 有未应用的修改：点底部「应用自动配置」才会下发；" +
            "若自动循环正在运行，需停止后重新启动才使用新参数。"
          : "");
      }
    }

    /** 建一个**实例行**（顶层行与组内子行**共用同一份渲染**）：
     *  序号 + 名称 + （子行带触发摘要）+ 设置/上移/下移/删除 + 设置卡。
     *  parentGroup=null ⇒ 顶层（进 cycle.list；上移/下移在顶层序列里换位）；
     *  否则进 parentGroup.children（顺序在组内）。
     *  inst 是 normalizeCycleInstance 规整过的对象。 */
    function cycleMakeInstanceRow(inst, parentGroup) {
      /* ---- 头行：序号 / 名称 / 触发摘要（子行）/ 设置 / 上移 / 下移 / 删除 ---- */
      var order = HSF.el("span.cycle-order", { text: "1" });
      var name = HSF.el("span.cycle-name", { text: "" });
      var summary = parentGroup
        ? HSF.el("span.caption.cycle-summary", { text: "" }) : null;
      if (summary) {
        /* [几何稳定] 摘要文字可变但按钮位置不动：摘要用 nowrap+省略，
           右侧按钮由 grow 撑到行尾（不随摘要宽度移动）。 */
        summary.style.whiteSpace = "nowrap";
        summary.style.marginLeft = "8px";
        summary.style.overflow = "hidden";
        summary.style.textOverflow = "ellipsis";
        summary.style.minWidth = "0";
      }
      var toggleBtn = HSF.el("button.btn", { type: "button", text: "设置" });
      toggleBtn.title = "展开/收起该实例的设置（名称/切换条件/设备/转速/方向/" +
                        "加速度/阀复位/换相策略）";
      toggleBtn.setAttribute("aria-label", "实例设置");
      var up = HSF.el("button.btn", { type: "button", text: "上移" });
      var down = HSF.el("button.btn", { type: "button", text: "下移" });
      var del = HSF.el("button.btn", { type: "button", text: "删除" });
      up.title = "在循环顺序里往前挪一位（序号 1 ＝ 起始实例）";
      down.title = "在循环顺序里往后挪一位";
      del.title = "从循环里移除该实例（其余实例的序号自动重算）";
      var head = HSF.el("div.form-row", null, parentGroup
        ? [order, name, summary, HSF.el("span.grow"), toggleBtn, up, down, del]
        : [order, name, HSF.el("span.grow"), toggleBtn, up, down, del]);
      /* ---- 设置卡：该实例的全套参数 ---- */
      var controls = [];
      function push() {
        for (var i = 0; i < arguments.length; i++) {
          controls.push(arguments[i]);
          cfgControls.push(arguments[i]);
        }
      }
      /* [名称 2026-11-27] 实例自定义名称（用户可改名）：添加时已给默认名
         （模式显示名/组合 + 同层重名数字后缀），留空 ⇒ 保存时自动补默认名。
         输入只改本行标题文本，**不重建列表**（重建会抢焦点）。 */
      var titleInput = HSF.el("input.input", { type: "text" });
      titleInput.value = inst.title || "";
      titleInput.setAttribute("maxlength", String(CYCLE_GROUP.titleMax));
      titleInput.placeholder = "留空＝自动命名（同层重名自动加序号）";
      titleInput.title = "该实例在循环里的名称（最多 " +
        CYCLE_GROUP.titleMax + " 个字；留空＝按模式名自动命名）";
      titleInput.setAttribute("aria-label", "实例名称");
      push(titleInput);
      /* 启动设备（多选，与单模式块同一只 multiCheckCombo）。
       * [禁用设备过滤 2026-12-18] 条目 = 未禁用设备 + 配置里已勾选的
       * 禁用存量（置灰锁定占位）；勾选态随条目方案一次成型（不再走
       * setCheckedIndexes 回显——那会按"全表下标"铺，对过滤后的列表
       * 错位）。顶层实例行与组内子行共用本函数 ⇒ 两处同口径。 */
      var devPlan = deviceComboPlan(inst.devices);
      var devCombo = HSF.multiCheckCombo(
        devPlan.labels, {
          values: devPlan.values,
          checked: devPlan.checked,
          locked: devPlan.locked,
          allText: "全部设备", emptyText: "未选择",
          initial: "none", minChecked: 0,
          tip: "勾选循环跑到该实例时要启动的设备（可多选；点外面收起）",
          /* [前提联动 2026-12-17] 勾选变化刷新搅拌延迟/时长的可用性
           * （stirPrereqSync 在下方三组时间控件建成后赋值；此刻为 null
           *  ——回显 setCheckedIndexes 触发的 onChange 守卫住不做事）。
           * [脏提示 2026-12-18] 多选浮层挂在 body、change 事件冒泡不进
           * cycle.listBox ⇒ 设备勾选变化的置脏只能在回调里补。 */
          onChange: function () {
            if (stirPrereqSync) stirPrereqSync();
            cycleMarkDirty();
          },
        });
      push(devCombo.root);
      /* 压差切换：定点 3 位小数 MPa（与压差计/桌面 QDoubleSpinBox 同口径）。 */
      var pressEnable = HSF.el("input.check", { type: "checkbox" });
      pressEnable.checked = !!inst.pressEnabled;
      var pressTh = fixedInput(0, CYCLE.pressMax, inst.pressThreshold, 3, true);
      pressTh.title = "压差阈值（MPa）：压差计读数越过这个值时切到下一实例";
      var pressCmp = selectEl(PRESS_COMPARE,
        "压差大于阈值才切换，还是小于阈值才切换", "压差比较方向");
      pressCmp.value = inst.pressCompare === "lt" ? "lt" : "gt";
      /* [持续（秒）2026-12-01] 条件连续满足去抖：界面秒、协议毫秒
         （pressHoldMs，提交 ×1000；0=立即；上限 CYCLE.holdMaxS=600s
         与 server_py proto.AUTO_CYCLE_HOLD_MS_MAX=600000ms 同值）。
         [web 对齐桌面 2026-12-18] 启用勾选联动阈值/方向/持续的置灰
         （桌面 _press_group 的 en.toggled.connect 同款）——旧口径
         「恒可编辑」已作废，联动见下方 condGroups。 */
      var pressHold = numInput(0, CYCLE.holdMaxS, 5,
                               Math.round((inst.pressHoldMs || 0) / 1000));
      pressHold.title = "条件连续满足这么久才切换（滤除瞬时误差值）；0 = 立即";
      pressHold.setAttribute("aria-label", "压差持续（秒）");
      var pressHoldWrap = HSF.el("span.spin-unit", null, [
        pressHold, HSF.el("span.spin-suffix", { text: " 秒" })]);
      /* 压力1 / 压力2 切换：界面 kPa 整数、提交 ÷1000（与运行保护同款）；
         提示「与压力过高保护同通道共存」的口径（两端口径一致）。 */
      function pressN() {
        var enable = HSF.el("input.check", { type: "checkbox" });
        var kpa = numInput(CYCLE_PRESS12.kpaMin, CYCLE_PRESS12.kpaMax, 10,
                           CYCLE_PRESS12.kpaDef);
        var wrap = HSF.el("span.spin-unit", null, [
          kpa, HSF.el("span.spin-suffix", { text: " kPa" })]);
        var cmp = selectEl(PRESS_COMPARE, "", "比较方向");
        var hold = numInput(0, CYCLE.holdMaxS, 5, 0);
        var holdWrap = HSF.el("span.spin-unit", null, [
          hold, HSF.el("span.spin-suffix", { text: " 秒" })]);
        return { enable: enable, kpa: kpa, wrap: wrap, cmp: cmp,
                 hold: hold, holdWrap: holdWrap };
      }
      var p1 = pressN();
      var p2 = pressN();
      var pressRows = [
        { label: PRESS1_LABEL, c: p1, enabled: inst.press1Enabled,
          kpa: inst.press1Threshold, cmp: inst.press1Compare,
          hold: inst.press1HoldMs },
        { label: PRESS2_LABEL, c: p2, enabled: inst.press2Enabled,
          kpa: inst.press2Threshold, cmp: inst.press2Compare,
          hold: inst.press2HoldMs },
      ];
      pressRows.forEach(function (pr) {
        pr.c.enable.checked = !!pr.enabled;
        pr.c.kpa.value = String(Math.round(
          Math.max(CYCLE_PRESS12.kpaMin,
                   Math.min(CYCLE_PRESS12.kpaMax,
                            (parseFloat(pr.kpa) || 0) * 1000))));
        pr.c.cmp.value = pr.cmp === "lt" ? "lt" : "gt";
        pr.c.kpa.title = pr.label + "阈值（kPa）：" + pr.label +
          "读数越过这个值时切到下一实例（1000 kPa = 1.0 MPa）";
        pr.c.cmp.title = pr.label + "大于阈值才切换，还是小于阈值才切换";
        pr.c.enable.setAttribute("aria-label", pr.label + "切换");
        pr.c.kpa.setAttribute("aria-label", pr.label + "阈值（kPa）");
        /* [持续（秒）2026-12-01] 毫秒回显 → 秒显示（提交再 ×1000）。 */
        pr.c.hold.value = String(Math.round((parseFloat(pr.hold) || 0)
                                            / 1000));
        pr.c.hold.title = pr.label + "条件连续满足这么久才切换" +
          "（滤除瞬时误差值）；0 = 立即";
        pr.c.hold.setAttribute("aria-label", pr.label + "持续（秒）");
      });
      /* [浊度切换 2026-11-27 用户「切换条件增加出水浊度」+「进水浊度
       * 也加进去」] 单位 NTU，两位小数，原值提交（不换算）。 */
      function turbN() {
        var enable = HSF.el("input.check", { type: "checkbox" });
        var ntu = fixedInput(0, 100, 1, 2, false);
        var wrap = HSF.el("span.spin-unit", null, [
          ntu, HSF.el("span.spin-suffix", { text: " NTU" })]);
        var cmp = selectEl(PRESS_COMPARE, "", "比较方向");
        var hold = numInput(0, CYCLE.holdMaxS, 5, 0);
        var holdWrap = HSF.el("span.spin-unit", null, [
          hold, HSF.el("span.spin-suffix", { text: " 秒" })]);
        return { enable: enable, ntu: ntu, wrap: wrap, cmp: cmp,
                 hold: hold, holdWrap: holdWrap };
      }
      var t1 = turbN();
      var t2 = turbN();
      var turbRows = [
        { label: TURB1_LABEL, c: t1, enabled: inst.turb1Enabled,
          ntu: inst.turb1Threshold, cmp: inst.turb1Compare,
          hold: inst.turb1HoldMs },
        { label: TURB2_LABEL, c: t2, enabled: inst.turb2Enabled,
          ntu: inst.turb2Threshold, cmp: inst.turb2Compare,
          hold: inst.turb2HoldMs },
      ];
      turbRows.forEach(function (tr) {
        tr.c.enable.checked = !!tr.enabled;
        tr.c.ntu.value = (parseFloat(tr.ntu) || 0).toFixed(2);
        tr.c.cmp.value = tr.cmp === "lt" ? "lt" : "gt";
        tr.c.ntu.title = tr.label + "阈值（NTU）：" + tr.label +
          "读数越过这个值时切到下一实例";
        tr.c.cmp.title = tr.label + "大于阈值才切换，还是小于阈值才切换";
        tr.c.enable.setAttribute("aria-label", tr.label + "切换");
        tr.c.ntu.setAttribute("aria-label", tr.label + "阈值（NTU）");
        /* [持续（秒）2026-12-01] 毫秒回显 → 秒显示（提交再 ×1000）。 */
        tr.c.hold.value = String(Math.round((parseFloat(tr.hold) || 0)
                                            / 1000));
        tr.c.hold.title = tr.label + "条件连续满足这么久才切换" +
          "（滤除瞬时误差值）；0 = 立即";
        tr.c.hold.setAttribute("aria-label", tr.label + "持续（秒）");
      });
      /* [web 对齐桌面 2026-12-18] 五组触发条件（压差/压力1/压力2/浊度1/
       * 浊度2）的「启用」勾选联动阈值/方向/持续的置灰（桌面 _press_group
       * 的 en.toggled.connect 三连同款）：勾上才可编辑、取消即置灰
       * （值保留，不清）。refreshCondLinks 会被 cycleApplyGate 在通用
       * 权限闸**之后**重挂——否则每拍整卡点亮会把这里的置灰抹平
       * （同 gateChildren「之后再刷」的既有口径）。 */
      var condGroups = [
        { enable: pressEnable, th: pressTh, cmp: pressCmp, hold: pressHold },
        { enable: p1.enable, th: p1.kpa, cmp: p1.cmp, hold: p1.hold },
        { enable: p2.enable, th: p2.kpa, cmp: p2.cmp, hold: p2.hold },
        { enable: t1.enable, th: t1.ntu, cmp: t1.cmp, hold: t1.hold },
        { enable: t2.enable, th: t2.ntu, cmp: t2.cmp, hold: t2.hold },
      ];
      function syncCondGroup(g) {
        var on = !!g.enable.checked;
        g.th.disabled = !on;
        g.cmp.disabled = !on;
        g.hold.disabled = !on;
      }
      function refreshCondLinks() {
        condGroups.forEach(syncCondGroup);
      }
      condGroups.forEach(function (g) {
        g.enable.addEventListener("change", function () { syncCondGroup(g); });
      });
      refreshCondLinks();
      var protectNote = PRESS1_LABEL + "/" + PRESS2_LABEL +
        "与「运行保护」的压力过高保护读同一通道：同通道若启用了压力过高保护，" +
        "超限会先停机并锁存（循环不再切相）";
      /* 定时切换（2026-12-18 支持秒/分钟切换）。
       * [同款交互] 复用下方 stirTimingCtl 构造器（函数声明提升 ⇒ 先建行
       * 后定义也能调）：勾选「定时」+ 单位下拉（秒/分钟）+ 定点小数框
       * （**必须 fixedInput/toFixed 口径**，不能 numInput+clampInt——
       * 1.5 分钟会被截成 1）。[回显兼容] 老配置只有 timerMinutes ⇒
       * normalizeCycleInstance 已迁移成 值=分钟数/单位 m。 */
      var timerSw = stirTimingCtl(
        !!inst.timerEnabled, inst.timerValue, inst.timerUnit,
        "勾上＝本实例到点就切下一实例。时长可切秒/分钟、支持小数" +
        "（90 秒 = 1.5 分钟）；老配置的整分钟数按分钟回显。");
      var timerEnable = timerSw.enable;
      var timerMin = timerSw.val;
      var timerUnit = timerSw.unitSel;
      /* 搅拌电机：转速（Hz 折算提示）+ 方向 + 加速度（秒折算提示）。 */
      var rpm = numInput(RPM.min, RPM.max, 1, inst.stirRpm);
      /* [2026-11-27 工作流] 实例转速框跟随「搅拌最高转速」全局上限，
       * 否则用户填 1440 会被服务端静默夹到上限（界面零提示）。
       * [web 对齐桌面 2026-12-18] 建行即按**当前 stirMax** 收口（桌面
       * CycleInstanceDialog 的 rpm.setRange 上限随 stir_max 同款）——
       * 此前写死 RPM.max，改「搅拌最高转速」后已打开的实例卡不跟随；
       * 现由 applyStirMax 回扫所有已建行（含组内子行）。存量值超新上限
       * 时同步夹值（QSpinBox.setRange 的自动夹值行为）。 */
      rpm.max = String(stirMaxCap());
      if ((parseInt(rpm.value, 10) || 0) > stirMaxCap()) {
        rpm.value = String(stirMaxCap());
      }
      var rpmWrap = HSF.el("span.spin-unit", null, [
        rpm, HSF.el("span.spin-suffix", { text: " rpm" })]);
      var hzHint = HSF.el("span.caption", { text: "" });
      var accel = numInput(ACCEL.min, ACCEL.max, 10, inst.stirAccelRpmS);
      /* [加速度 0 呈现统一 2026-12-17] 桌面用 setSpecialValueText 在
       * 框内显示「跟随变频器」⇒ 网页同款：0 时框内显示特殊文本（载荷/
       * 摘要读数走 clampInt 的 NaN→缺省 兜底，特殊文本按 0 计），聚焦
       * 清空可直接输入，失焦回写。 */
      var ACCEL_SPECIAL = "跟随变频器";
      var accelWrap = HSF.el("span.spin-unit", null, [
        accel, HSF.el("span.spin-suffix", { text: " rpm/s" })]);
      var accelHint = HSF.el("span.caption", { text: "" });
      function accelValue() {
        return clampInt(accel, ACCEL.def, ACCEL.min, ACCEL.max);
      }
      function syncAccelSpecial() {
        accel.value = accelValue() <= 0 ? ACCEL_SPECIAL : String(accelValue());
      }
      accel.addEventListener("focus", function () {
        if (accel.value === ACCEL_SPECIAL) {
          accel.value = "";
        }
        try { accel.select(); } catch (e) { /* 不可选就算了 */ }
      });
      accel.addEventListener("blur", syncAccelSpecial);
      syncAccelSpecial();
      function syncInstAccel() {
        var v = clampInt(rpm, RPM.def, RPM.min, RPM.max);
        setText(hzHint, "折算 ≈ " +
          HSF.fmtFixedHalfEven(v / RPM.ratedRpm * RPM.ratedHz, 1) + " Hz");
        var a = accelValue();
        setText(accelHint, a <= 0 ? "" :
          "≈ " + HSF.fmtFixedHalfEven(v / a, 1) + " 秒");
      }
      rpm.addEventListener("input", syncInstAccel);
      accel.addEventListener("input", syncInstAccel);
      syncInstAccel();
      var reverse = selectEl([["0", "正转"], ["1", "反转"]], null, "方向");
      reverse.value = inst.stirReverse ? "1" : "0";
      /* [搅拌电机扩展 + 强制运行时间 2026-12-17 任务C] 三组「勾选启用 +
       * 单位下拉（秒/分钟，缺省秒）+ 数值」：延迟启动 / 启动时长（前提=
       * 勾了搅拌泵）与实例级强制运行时间（挡全部触发；≤定时的
       * fail-closed 校验在服务端 SET）。
       * [小数必须定点框] 数值用 toFixed(2) 定点框（失焦回写），**不能**
       * numInput+clampInt——那会把 1.5 分钟截成 1 分钟（整数口径）。
       * [单位切换联动换算] 切单位把数值换到新单位（同一时长不丢），
       * 上限随单位收（24h 毫秒上限：秒 2678400 / 分钟 44640）。
       * [勾选联动置灰] 取消启用 ⇒ 单位/数值 disabled（对齐桌面）。 */
      function stirTimingCtl(enabled, value, unit, tip) {
        var enable = HSF.el("input.check", { type: "checkbox" });
        enable.checked = !!enabled;
        if (tip) enable.title = tip;
        enable.setAttribute("aria-label", "启用");
        var unitSel = selectEl(TIME_UNIT.labels, tip, "单位");
        var curUnit = unit === TIME_UNIT.m ? TIME_UNIT.m : TIME_UNIT.def;
        unitSel.value = curUnit;
        var inp = HSF.el("input.input.num", {
          type: "text", inputmode: "decimal",
        });
        if (tip) inp.title = tip;
        inp.setAttribute("aria-label", "数值");
        function unitMax() {
          return TIME_UNIT.msMax / TIME_UNIT.factorMs[curUnit];
        }
        function applyFix() {
          var v = parseFloat(inp.value);
          if (isNaN(v)) v = 0;
          v = Math.max(0, Math.min(unitMax(), v));
          inp.value = v.toFixed(2);
        }
        inp.value = String(Math.max(0, Math.min(
          TIME_UNIT.msMax / TIME_UNIT.factorMs[curUnit],
          parseFloat(value) || 0)));
        applyFix();
        inp.max = String(unitMax());
        inp.addEventListener("focus", function () {
          try { inp.select(); } catch (e) { /* 不可选就算了 */ }
        });
        inp.addEventListener("change", applyFix);
        unitSel.addEventListener("change", function () {
          var nu = unitSel.value === TIME_UNIT.m ? TIME_UNIT.m
            : TIME_UNIT.def;
          if (nu === curUnit) return;
          var ms = (parseFloat(inp.value) || 0)
            * TIME_UNIT.factorMs[curUnit];       /* 归一毫秒 */
          curUnit = nu;
          var v = Math.max(0, Math.min(
            TIME_UNIT.msMax / TIME_UNIT.factorMs[nu],
            ms / TIME_UNIT.factorMs[nu]));
          inp.value = v.toFixed(2);
          inp.max = String(TIME_UNIT.msMax / TIME_UNIT.factorMs[nu]);
        });
        function syncEnabled() {
          var on = !!enable.checked;
          inp.disabled = !on;
          unitSel.disabled = !on;
        }
        enable.addEventListener("change", syncEnabled);
        syncEnabled();
        return {
          enable: enable, unitSel: unitSel, val: inp, syncEnabled: syncEnabled,
          /** 载荷用：当前单位的值（两位小数收敛；钳位在当前单位上限）。 */
          readValue: function () {
            var v = parseFloat(inp.value);
            if (isNaN(v)) v = 0;
            return Math.round(Math.max(0, Math.min(unitMax(), v)) * 100)
              / 100;
          },
          readUnit: function () { return curUnit; },
        };
      }
      var stirDelay = stirTimingCtl(
        !!inst.stirDelayEnabled, inst.stirDelayValue, inst.stirDelayUnit,
        "勾选后：进入本实例运行相，搅拌机延迟设定时长才真正启动（0=立即）。" +
        "前提：启动设备勾了「搅拌泵」。单位可切换秒/分钟，支持小数。");
      var stirRun = stirTimingCtl(
        !!inst.stirRunEnabled, inst.stirRunValue, inst.stirRunUnit,
        "勾选后：搅拌机从真正启动时刻起算，达到设定时长自动关闭" +
        "（0=启动即停）；不勾=一直运行到模式切换。前提：启动设备勾了" +
        "「搅拌泵」。单位可切换秒/分钟，支持小数。");
      var forceRun = stirTimingCtl(
        !!inst.forceRunEnabled, inst.forceRunValue, inst.forceRunUnit,
        "勾选后：本实例前段设定时长内强制保持运行、不切换下一实例" +
        "（压差/压力/浊度/定时全部让路）。若同时启用定时切换，强制时长" +
        "必须不大于定时时长（否则服务端整包拒绝保存）。与搅拌无关，" +
        "不需要勾搅拌泵。单位可切换秒/分钟，支持小数。");
      /* [前提联动] 「搅拌泵」没勾 ⇒ 延迟/时长两组整组置灰（勾选态保留）；
       * 强制组与搅拌无关不联动。devCombo 的 onChange 在上方（stirPrereqSync
       * 此时还是 null，守卫住——建成后才接线）。 */
      var stirPrereqSync = null;
      function syncStirPrereq() {
        /* [禁用设备过滤 2026-12-18] checkedValues() 由控件报业务 id
         * （条目集合是过滤过的，"勾选下标 ↔ 全表下标"不再成立）。 */
        var has = devCombo.checkedValues().indexOf("stirPump") >= 0;
        [stirDelay, stirRun].forEach(function (g) {
          g.enable.disabled = !has;
          if (!has) {
            g.val.disabled = true;
            g.unitSel.disabled = true;
          } else {
            g.syncEnabled();
          }
        });
      }
      stirPrereqSync = syncStirPrereq;
      syncStirPrereq();
      /* 阀复位两勾选（缺省：停止复位 True / 急停保持现状 False）。 */
      var rstStop = checkRow("停止时关阀复位", inst.resetValvesOnStop !== false,
        "停止自动运行时：勾选=把电动球阀关回原位；不勾=阀保持现状");
      var rstEstop = checkRow("急停时关阀复位", inst.resetValvesOnEstop === true,
        "急停时：勾选=把电动球阀关回原位；不勾=阀保持现状（缺省，急停只停泵与变频器）");
      /* 换相策略两下拉（从单模式块搬进实例：策略逐实例可配）。 */
      var stirSwitch = selectEl(SWITCH_POLICIES,
        "切到本实例时，搅拌泵在阀门切换期间怎么处理", "搅拌泵换相策略");
      stirSwitch.value = inst.stirSwitchPolicy === "carry" ? "carry"
        : (inst.stirSwitchPolicy === "direct" ? "direct" : SWITCH_DEF);
      var inletSwitch = selectEl(SWITCH_POLICIES,
        "切到本实例时，进水泵在阀门切换期间怎么处理", "进水泵换相策略");
      inletSwitch.value = inst.inletSwitchPolicy === "carry" ? "carry"
        : (inst.inletSwitchPolicy === "direct" ? "direct" : SWITCH_DEF);
      /* [2026-12-13 用户「像搅拌泵一样三选可配」] 加药计量泵/加药调节阀。 */
      var dpSwitch = selectEl(SWITCH_POLICIES,
        "切到本实例时，加药计量泵在阀门切换期间怎么处理", "加药泵换相策略");
      dpSwitch.value = inst.dosingPumpSwitchPolicy === "carry" ? "carry"
        : (inst.dosingPumpSwitchPolicy === "direct" ? "direct" : SWITCH_DEF);
      var dvSwitch = selectEl(SWITCH_POLICIES,
        "切到本实例时，加药调节阀在阀门切换期间怎么处理", "加药阀换相策略");
      dvSwitch.value = inst.dosingValveSwitchPolicy === "carry" ? "carry"
        : (inst.dosingValveSwitchPolicy === "direct" ? "direct" : SWITCH_DEF);
      var dspSwitch = selectEl(SWITCH_POLICIES,
        "切到本实例时，加药搅拌泵在阀门切换期间怎么处理", "加药搅拌泵换相策略");
      dspSwitch.value = inst.dosingStirPumpSwitchPolicy === "carry"
        ? "carry"
        : (inst.dosingStirPumpSwitchPolicy === "direct" ? "direct"
          : SWITCH_DEF);
      /* [统计归属 2026-12-01] 本实例运行期间的水量计入产水量/清洗量，或者
       * 不统计。服务端按它累加流量计帧的 produceTotal/cleanTotal，并落到
       * 历史表的「产水量(m³)/清洗量(m³)」两列。
       * 回显：服务端值合法就用它；缺键/非法（""）回 mode 推导的缺省
       * ⇒ 下拉永远只出三值之一，提交面不会发出非法值。 */
      var statMode = selectEl(STAT_MODES,
        "该实例运行期间的水量计入「产水量」还是「清洗量」（不统计＝两项都不加）",
        "统计归属");
      statMode.value = isStatMode(inst.statMode) ? inst.statMode
        : statModeDef(inst.mode);
      /* [逐实例调节阀 2026-12-05 用户「自动循环模式里面怎么没有这些」]
       * 设备/转速之外，调节阀的控制方式与 PID 也逐实例可配（循环里同一
       * 模式多次出现可以配不同开度/流量目标）；缺省空表 = 沿用该模式。
       * [空表回显兜底] 老配置/老服务端实例没有 valveControl ⇒ 用对应单
       * 模式块**当前生效值**起控件（否则会显示 fixed/50 的假值，用户一
       * 点确定就把"继承流量闭环"静默改成固定开度）。 */
      var _instVc = inst.valveControl;
      if (!_instVc || !Object.keys(_instVc).length) {
        var _mb = null;
        modeBlocks.forEach(function (blk) {
          if (blk.id === inst.mode) _mb = blk;
        });
        if (_mb) _instVc = modeBlockValues(_mb).valveControl;
      }
      var valveCtl = buildValveControls(_instVc);
      push.apply(null, valveCtl.controls);
      push(pressEnable, pressTh, pressCmp, pressHold,
           p1.enable, p1.kpa, p1.cmp, p1.hold,
           p2.enable, p2.kpa, p2.cmp, p2.hold,
           t1.enable, t1.ntu, t1.cmp, t1.hold,
           t2.enable, t2.ntu, t2.cmp, t2.hold,
           timerEnable, timerUnit, timerMin, rpm, reverse, accel,
           stirDelay.enable, stirDelay.unitSel, stirDelay.val,
           stirRun.enable, stirRun.unitSel, stirRun.val,
           forceRun.enable, forceRun.unitSel, forceRun.val,
           rstStop.cb, rstEstop.cb, stirSwitch, inletSwitch, statMode);
      var card = HSF.el("div.cycle-inst", null, [
        /* [web 对齐桌面 2026-12-18] 名称行：titleInput 控件早已创建并随
         * 行包进权限闸（push → cfgControls），但**没挂进 DOM** ⇒ 网页
         * 改不了实例名。现照组设置卡（「名称」+输入框）同款排在卡首行。 */
        HSF.el("div.form-row", null, [
          HSF.el("span.lbl", { text: "名称" }), titleInput]),
        /* [web 对齐桌面 2026-12-18] 三个分组标题（桌面 CycleInstanceDialog
         * 的 section_title：11170「启动设备」/11216「切换条件（六选至少
         * 其一，先到先切）」/11582「停机行为」）。类用 .valve-sub-title
         * 而不是 .sec-title——settings_toc.js 只扫 .sec-title 生成页内
         * 目录，实例卡是动态行，标题不该挤进导航树。 */
        HSF.el("div.valve-sub-title", { text: "启动设备" }),
        HSF.el("div.form-row", null, [
          HSF.el("span.lbl", { text: "启动设备" }), devCombo.root]),
        HSF.el("div.valve-sub-title",
               { text: "切换条件（六选至少其一，先到先切）" }),
        /* [2026-12-18 用户「标题和多选框标题合起来，就像强制保持」] 切换
         * 条件行删行首标签（「压差切换」+勾选「压差」双标签冗余），勾选框
         * 文案用完整语义顶格排——与强制保持行同款。 */
        HSF.el("div.form-row", null, [
          HSF.el("label.check-row", null,
                 [pressEnable, HSF.el("span", { text: "压差切换" })]),
          HSF.el("span.spin-unit", null,
                 [pressTh, HSF.el("span.spin-suffix", { text: " MPa" })]),
          pressCmp, pressHoldWrap]),
        HSF.el("div.form-row", null, [
          HSF.el("label.check-row", null,
                 [p1.enable,
                  HSF.el("span", { text: PRESS1_LABEL + "切换" })]),
          p1.wrap, p1.cmp, p1.holdWrap]),
        HSF.el("div.form-row", null, [
          HSF.el("label.check-row", null,
                 [p2.enable,
                  HSF.el("span", { text: PRESS2_LABEL + "切换" })]),
          p2.wrap, p2.cmp, p2.holdWrap]),
        HSF.el("div.form-row", null, [caption(protectNote)]),
        HSF.el("div.form-row", null, [
          HSF.el("label.check-row", null,
                 [t1.enable,
                  HSF.el("span", { text: TURB1_LABEL + "切换" })]),
          t1.wrap, t1.cmp, t1.holdWrap]),
        HSF.el("div.form-row", null, [
          HSF.el("label.check-row", null,
                 [t2.enable,
                  HSF.el("span", { text: TURB2_LABEL + "切换" })]),
          t2.wrap, t2.cmp, t2.holdWrap]),
        HSF.el("div.form-row", null, [
          HSF.el("label.check-row", null,
                 [timerEnable, HSF.el("span", { text: "定时切换" })]),
          /* [2026-12-18 排列对齐桌面] 勾选 → 单位下拉 → 数值（与
           * 强制运行行同款；数值框两位小数、单位切换换算）。 */
          timerUnit, timerMin]),
        /* [2026-12-18 用户「强制运行不是整个子模式吗，不应该放搅拌机这里」]
         * 强制运行=实例级换相闸（挡全部触发），归切换条件区、与定时切换
         * 相邻；搅拌区只留搅拌机自己的属性。与桌面 CycleInstanceDialog
         * 同步挪位。[2026-12-18 删行首标签] 勾选框「强制保持」已表意，
         * 行首「强制运行」标签冗余（用户定案删除）。 */
        HSF.el("div.form-row", null, [
          HSF.el("label.check-row", null,
                 [forceRun.enable, HSF.el("span", { text: "强制保持" })]),
          forceRun.unitSel, forceRun.val]),
        /* [web 对齐桌面 2026-12-17] 搅拌区补分组标题（桌面有
         * section_title("搅拌电机")），标签沿用行首 span.lbl 对齐列。 */
        HSF.el("div.sec-title", { text: "搅拌电机" }),
        HSF.el("div.form-row", null, [
          HSF.el("span.lbl", { text: "搅拌电机" }), rpmWrap, hzHint,
          HSF.el("span.lbl", { text: "方向" }), reverse]),
        HSF.el("div.form-row", null, [
          HSF.el("span.lbl", { text: "加速度" }), accelWrap, accelHint]),
        /* [2026-12-18 用户「标题和多选框标题合起来，就像强制保持」] 延迟
         * 启动/启动时长同款：删行首标签，勾选文案顶格。 */
        HSF.el("div.form-row", null, [
          HSF.el("label.check-row", null,
                 [stirDelay.enable,
                  HSF.el("span", { text: "延迟启动" })]),
          /* [排列对齐桌面 2026-12-17] 勾选 → 单位下拉 → 数值（与桌面
           * CycleInstanceDialog 的 _duration_row 同序）。 */
          stirDelay.unitSel, stirDelay.val]),
        HSF.el("div.form-row", null, [
          HSF.el("label.check-row", null,
                 [stirRun.enable,
                  HSF.el("span", { text: "启动时长" })]),
          stirRun.unitSel, stirRun.val]),
        HSF.el("div.valve-sub-title", { text: "停机行为" }),
        HSF.el("div.form-row", null, [
          HSF.el("span.lbl", { text: "阀复位" }), rstStop.row, rstEstop.row]),
        HSF.el("div.form-row", null, [
          HSF.el("span.lbl", { text: "换相策略" }),
          HSF.el("span.lbl", { text: "搅拌泵" }), stirSwitch,
          HSF.el("span.lbl", { text: "进水泵" }), inletSwitch,
          HSF.el("span.lbl", { text: "加药泵" }), dpSwitch,
          HSF.el("span.lbl", { text: "加药阀" }), dvSwitch,
          HSF.el("span.lbl", { text: "加药搅拌泵" }), dspSwitch]),
        HSF.el("div.form-row", null, [
          HSF.el("span.lbl", { text: "统计归属" }), statMode,
          HSF.el("span.caption", { text: "该实例运行期间的水量计入流量计的" +
            "「产水量」或「清洗量」（历史表同名两列）" })]),
        HSF.el("div.sec-title", { text: "调节阀控制" }),
        valveCtl.root,
      ]);
      /* [子行标记] 组内子行多一个 cycle-child-row 类 ⇒ 样式/交互与顶层行
         可辨（也便于自动化按类定位"组内子项"）。 */
      var root = HSF.el("div.cycle-row" + (parentGroup ? ".cycle-child-row" : ""),
                        null, [head, card]);
      var row = {
        mode: inst.mode, depth: 0,
        /* [名称 2026-11-27] 显示的永远是 title（添加时给默认名、保存时按
           同层去重加后缀）；title 为空只可能来自老服务端回显 ⇒ 回显后
           cycleNormalizeLevelTitles 会补默认名。 */
        title: normalizeCycleTitle(inst.title),
        root: root, card: card, order: order, name: name, summary: summary,
        titleInput: titleInput,
        toggleBtn: toggleBtn, up: up, down: down, del: del,
        devCombo: devCombo, controls: controls,
        pressEnable: pressEnable, pressTh: pressTh, pressCmp: pressCmp,
        pressHold: pressHold,
        press1Enable: p1.enable, press1Kpa: p1.kpa, press1Cmp: p1.cmp,
        press1Hold: p1.hold,
        press2Enable: p2.enable, press2Kpa: p2.kpa, press2Cmp: p2.cmp,
        press2Hold: p2.hold,
        turb1Enable: t1.enable, turb1Ntu: t1.ntu, turb1Cmp: t1.cmp,
        turb1Hold: t1.hold,
        turb2Enable: t2.enable, turb2Ntu: t2.ntu, turb2Cmp: t2.cmp,
        turb2Hold: t2.hold,
        /* [定时切换 2026-12-18] timerMin 沿用旧名指向数值框（摘要/载荷读
         * 它）；新增 timerUnit（载荷读单位）。 */
        timerEnable: timerEnable, timerMin: timerMin, timerUnit: timerUnit,
        timerSw: timerSw,
        rpm: rpm, reverse: reverse, accel: accel,
        /* [搅拌电机扩展 + 强制运行时间 2026-12-17] 三组时间控件引用
         * （载荷读 readValue/readUnit；前提联动读 enable）。 */
        stirDelay: stirDelay, stirRun: stirRun, forceRun: forceRun,
        rstStop: rstStop.cb, rstEstop: rstEstop.cb,
        stirSwitch: stirSwitch, inletSwitch: inletSwitch,
        dpSwitch: dpSwitch, dvSwitch: dvSwitch, dspSwitch: dspSwitch,
        /* [统计归属 2026-12-01] 行对象引用（载荷/摘要都读它，别另存值——
         * 值会与控件漂开）。 */
        statMode: statMode,
        /* [逐实例调节阀 2026-12-05] 组件引用（载荷读 values()）。 */
        valveControl: valveCtl,
      };
      /** 本行标题文本 = title（空 ⇒ 模式显示名）。只改文本、不重建列表
       *  （重建会抢走输入框焦点）。 */
      row.syncName = function () {
        setText(name, row.title || cycleModeBaseTitle(row.mode));
      };
      /** 子行的触发摘要（顶层行没有 summary 元素 ⇒ 什么都不做）。 */
      row.refreshSummary = function () {
        if (summary) setText(summary, cycleTriggerSummary(row));
      };
      row.destroy = function () {
        cfgControlsRemove(controls);
        cfgControlsRemove([devCombo.root]);
        devCombo.destroy();
        if (root.parentNode) root.parentNode.removeChild(root);
      };
      titleInput.addEventListener("input", function () {
        row.title = normalizeCycleTitle(titleInput.value);
        row.syncName();
      });
      toggleBtn.addEventListener("click", function () {
        card.classList.toggle("open");
        setText(toggleBtn, card.classList.contains("open") ? "收起" : "设置");
      });
      up.addEventListener("click", function () {
        if (parentGroup) cycleMoveChild(parentGroup, row, -1);
        else cycleMoveRow(row, -1);
      });
      down.addEventListener("click", function () {
        if (parentGroup) cycleMoveChild(parentGroup, row, 1);
        else cycleMoveRow(row, 1);
      });
      del.addEventListener("click", function () {
        if (parentGroup) cycleDeleteChild(parentGroup, row);
        else cycleDeleteRow(row);
      });
      if (summary) {
        /* 卡片里任何改动都可能改变触发摘要（勾选/阈值/方向）⇒ 冒泡监听。 */
        card.addEventListener("input", row.refreshSummary);
        card.addEventListener("change", row.refreshSummary);
        row.refreshSummary();
      }
      /* [联动置灰重挂 2026-12-18] 本行所有「勾选联动置灰」的重挂口：
       * refreshBeat 的通用权限闸（cfgControls.forEach 全量点亮）会抹掉
       * 它们 ⇒ cycleApplyGate 在闸**之后**调本函数压回（同 gateChildren
       * 的既有口径）。五组触发条件 + 搅拌延迟/时长前提两组。 */
      row.refreshLinks = function () {
        refreshCondLinks();
        syncStirPrereq();
      };
      row.syncName();
      if (parentGroup) {
        parentGroup.children.push(row);
        parentGroup.childrenBox.appendChild(root);
      } else {
        cycle.list.push(row);
      }
      return row;
    }

    /** 建一个**组合（组）行**：容器，不参与触发；组内 children 按顺序跑，
     *  整组序列重复 repeat 遍（递归展开由服务端执行）。
     *  parentGroup=null ⇒ 顶层组（depth 1）；否则子组（parent.depth + 1，
     *  到 CYCLE_GROUP.depthMax 为止——下拉里的「组合」置灰并提示）。 */
    function cycleAppendGroupRow(inst, parentGroup) {
      var depth = (parentGroup ? parentGroup.depth : 0) + 1;
      var order = HSF.el("span.cycle-order", { text: "1" });
      var name = HSF.el("span.cycle-name", { text: "" });
      var summary = HSF.el("span.caption.cycle-summary", { text: "" });
      summary.style.whiteSpace = "nowrap";
      summary.style.marginLeft = "8px";
      summary.style.overflow = "hidden";
      summary.style.textOverflow = "ellipsis";
      summary.style.minWidth = "0";
      summary.title = "组内模式按顺序跑完算一遍；重复 N 遍后接循环里的下一条";
      var toggleBtn = HSF.el("button.btn", { type: "button", text: "设置" });
      toggleBtn.title = "展开/收起组合的设置（名称/循环次数/组内模式）";
      toggleBtn.setAttribute("aria-label", "组合设置");
      var up = HSF.el("button.btn", { type: "button", text: "上移" });
      var down = HSF.el("button.btn", { type: "button", text: "下移" });
      var del = HSF.el("button.btn", { type: "button", text: "删除" });
      up.title = parentGroup ? "在组内顺序里往前挪一位"
        : "在循环顺序里往前挪一位（序号 1 ＝ 起始实例）";
      down.title = parentGroup ? "在组内顺序里往后挪一位"
        : "在循环顺序里往后挪一位";
      del.title = "移除该组合（组内模式一并移除）";
      var head = HSF.el("div.form-row", null, [order, name, summary,
        HSF.el("span.grow"), toggleBtn, up, down, del]);

      /* ---- 组设置卡：名称 / 循环次数 / 组内模式列表 / 添加模式 ---- */
      var titleInput = HSF.el("input.input", { type: "text" });
      titleInput.value = inst.title || "";
      titleInput.setAttribute("maxlength", String(CYCLE_GROUP.titleMax));
      titleInput.placeholder = "留空＝自动命名（组合、组合2…）";
      titleInput.title = "组合的名称（最多 " + CYCLE_GROUP.titleMax +
        " 个字；留空＝「" + CYCLE_GROUP.label + "」，同层重名保存时自动加序号）";
      titleInput.setAttribute("aria-label", "组合名称");
      var repeatInput = numInput(CYCLE_GROUP.repeatMin, CYCLE_GROUP.repeatMax,
                                 1, inst.repeat === undefined
                                   ? CYCLE_GROUP.repeatDef : inst.repeat);
      repeatInput.title = "组内全部模式按顺序跑完算一遍，这里设定重复几遍" +
        "（" + CYCLE_GROUP.repeatMin + "~" + CYCLE_GROUP.repeatMax + "）";
      repeatInput.setAttribute("aria-label", "循环次数");
      var childrenBox = HSF.el("div.cycle-child-list");
      /* [几何] 子行竖排（样式表未覆盖 .cycle-child-list ⇒ 就地给最小样式，
         不改 theme.css）。 */
      childrenBox.style.display = "flex";
      childrenBox.style.flexDirection = "column";
      childrenBox.style.gap = "6px";
      childrenBox.style.margin = "4px 0";
      var addSel = selectEl(CYCLE_INSTANCE_POOL,
        "选择要追加到组内的模式/组合（单模式继承对应单模式块的设备/" +
        "转速/方向/加速度/阀复位）", "组内添加模式");
      var addBtn = HSF.el("button.btn", { type: "button", text: "添加" });
      addBtn.title = "把下拉里的模式/组合追加为组内子实例";
      addBtn.setAttribute("aria-label", "添加组内模式");
      cfgControls.push(titleInput, repeatInput, addSel, addBtn);
      var card = HSF.el("div.cycle-inst.cycle-group-card", null, [
        HSF.el("div.form-row", null, [
          HSF.el("span.lbl", { text: "名称" }), titleInput]),
        HSF.el("div.form-row", null, [
          HSF.el("span.lbl", { text: "循环次数" }),
          HSF.el("span.spin-unit", null, [repeatInput,
            HSF.el("span.spin-suffix", { text: " 遍" })]),
          HSF.el("span.caption", { text: "组内全部模式按顺序跑完算一遍" })]),
        caption("组内模式按下面的顺序跑：每条跑完按它自己的切换条件切下" +
                "一条；整组跑完一遍再重复「循环次数」遍，然后接循环里的" +
                "下一条。组合里可以再嵌套组合（最多 " +
                CYCLE_GROUP.depthMax + " 层）。"),
        childrenBox,
        HSF.el("div.form-row", null, [
          HSF.el("span.lbl", { text: "添加模式" }), addSel, addBtn]),
      ]);
      /* 子组同样带 cycle-child-row（与单模式子行一致：组内子项统一标记）。 */
      var root = HSF.el("div.cycle-row.cycle-group-row" +
                        (parentGroup ? ".cycle-child-row" : ""), null,
                        [head, card]);
      var row = {
        mode: CYCLE_GROUP.mode, depth: depth,
        title: normalizeCycleTitle(inst.title),
        root: root, card: card, order: order, name: name, summary: summary,
        titleInput: titleInput, repeatInput: repeatInput,
        childrenBox: childrenBox, addSel: addSel, addBtn: addBtn,
        children: [],
        toggleBtn: toggleBtn, up: up, down: down, del: del,
        controls: [titleInput, repeatInput, addSel, addBtn],
      };
      /** 本组标题文本 = title（空 ⇒ 「组合」）。 */
      row.syncName = function () {
        setText(name, row.title || CYCLE_GROUP.label);
      };
      /** 行摘要「N 个模式 × M 遍」（子项增删 / 改循环次数即刷新）。 */
      row.refreshSummary = function () {
        var rep = clampInt(repeatInput, CYCLE_GROUP.repeatDef,
                           CYCLE_GROUP.repeatMin, CYCLE_GROUP.repeatMax);
        setText(summary, row.children.length + " 个模式 × " + rep + " 遍");
        summary.title = "组内 " + row.children.length + " 个模式，按顺序跑完" +
          "算一遍，共 " + rep + " 遍" +
          (depth > 1 ? "（第 " + depth + " 层嵌套）" : "");
      };
      /** 组内逐行可用性（在通用权限闸**之后**跑：边界/上限只由位置与
       *  深度算，不能被整卡置灰抹平）。递归到子组。 */
      row.gateChildren = function (can) {
        var atChildMax = row.children.length >= CYCLE_GROUP.childrenMax;
        row.children.forEach(function (cr, j) {
          setEnabled(cr.toggleBtn, can);
          setEnabled(cr.up, can && j > 0);
          setEnabled(cr.down, can && j < row.children.length - 1);
          setEnabled(cr.del, can);
          cr.controls.forEach(function (el) { setEnabled(el, can); });
          if (typeof cr.refreshLinks === "function") cr.refreshLinks();
          if (typeof cr.gateChildren === "function") cr.gateChildren(can);
        });
        syncGroupAddOptions(row);
        setEnabled(row.addSel, can && !atChildMax);
        setEnabled(row.addBtn, can && !atChildMax);
        row.addBtn.title = atChildMax
          ? "组内最多 " + CYCLE_GROUP.childrenMax + " 个模式"
          : (row.depth >= CYCLE_GROUP.depthMax
            ? "已达 " + CYCLE_GROUP.depthMax + " 层嵌套上限：组内只能加单模式"
            : "把下拉里的模式/组合追加为组内子实例");
      };
      titleInput.addEventListener("input", function () {
        row.title = normalizeCycleTitle(titleInput.value);
        row.syncName();
      });
      repeatInput.addEventListener("input", row.refreshSummary);
      addBtn.addEventListener("click", function () { cycleAddChild(row); });
      toggleBtn.addEventListener("click", function () {
        card.classList.toggle("open");
        setText(toggleBtn, card.classList.contains("open") ? "收起" : "设置");
      });
      up.addEventListener("click", function () {
        if (parentGroup) cycleMoveChild(parentGroup, row, -1);
        else cycleMoveRow(row, -1);
      });
      down.addEventListener("click", function () {
        if (parentGroup) cycleMoveChild(parentGroup, row, 1);
        else cycleMoveRow(row, 1);
      });
      del.addEventListener("click", function () {
        if (parentGroup) cycleDeleteChild(parentGroup, row);
        else cycleDeleteRow(row);
      });
      row.destroy = function () {
        row.children.slice(0).forEach(function (cr) { cr.destroy(); });
        row.children.length = 0;
        cfgControlsRemove(row.controls);
        if (root.parentNode) root.parentNode.removeChild(root);
      };
      syncGroupAddOptions(row);
      row.syncName();
      row.refreshSummary();
      if (parentGroup) {
        parentGroup.children.push(row);
        parentGroup.childrenBox.appendChild(root);
      } else {
        cycle.list.push(row);
      }
      /* [回显整组] 服务端回显的 children 逐项建行（子组递归——子组自己也走
         这里）；顺序 = 数组顺序。**漏这一步＝回显后组内子项全空**，再点
         「应用」就把 children 写成 []（配置静默丢失）。 */
      (inst.children || []).forEach(function (ch) {
        cycleAppendChildRow(row, ch);
      });
      if ((inst.children || []).length) cycleRenderChildren(row);
      return row;
    }

    /** 组内下拉里的「组合」选项：达嵌套上限 ⇒ 置灰 + 文案提示
     *  （服务端同样 fail-closed；界面不让点，点了也拒）。 */
    function syncGroupAddOptions(groupRow) {
      var atMax = groupRow.depth >= CYCLE_GROUP.depthMax;
      var opts = groupRow.addSel.options || [];
      for (var i = 0; i < opts.length; i++) {
        if (opts[i].value !== CYCLE_GROUP.mode) continue;
        opts[i].disabled = atMax;
        opts[i].text = atMax
          ? CYCLE_GROUP.label + "（已达 " + CYCLE_GROUP.depthMax + " 层上限）"
          : CYCLE_GROUP.label;
      }
      if (atMax && groupRow.addSel.value === CYCLE_GROUP.mode) {
        groupRow.addSel.value = CYCLE_MODE_POOL[0][0];
      }
    }

    /** 模式/组合的**默认名基名**：单模式 = 模式显示名（「产水模式」），
     *  组合 = 「组合」（与 client proto.AUTO_INST_GROUP_LABEL 同值）。 */
    function cycleModeBaseTitle(mode) {
      if (mode === CYCLE_GROUP.mode) return CYCLE_GROUP.label;
      return cycleModeName(mode) || String(mode || "实例");
    }

    /** **同层重名去重**：候选名已被用过 ⇒ 追加数字后缀（2、3…；总长仍
     *  ≤ titleMax）。used 是**本层**已占用的名字数组（会被 push 更新）。
     *  幂等：唯一的名字原样返回（回显/保存反复调用不会越加越长）。 */
    function cycleUniqueTitle(base, used) {
      var b = normalizeCycleTitle(base) || CYCLE_GROUP.label;
      var cand = b;
      var n = 2;
      while (used.indexOf(cand) >= 0 && n < 10000) {
        var sfx = String(n);
        cand = b.slice(0, Math.max(1, CYCLE_GROUP.titleMax - sfx.length)) + sfx;
        n += 1;
      }
      used.push(cand);
      return cand;
    }

    /** 行/实例的基名：有自定义名用自定义名，否则模式显示名/「组合」。 */
    function cycleRowBaseTitle(row) {
      return normalizeCycleTitle(row && row.title) ||
        cycleModeBaseTitle(row && row.mode);
    }

    /** 新实例的默认名（**同层**已有同名 ⇒ 追加数字后缀）：
     *  单模式「产水模式→产水模式2」、组合「组合→组合2→组合3」。 */
    function cycleDefaultTitle(mode, siblings) {
      var used = [];
      (siblings || []).forEach(function (r) {
        var t = normalizeCycleTitle(r && r.title);
        if (t) used.push(t);
      });
      return cycleUniqueTitle(cycleModeBaseTitle(mode), used);
    }

    /** 整层名称规整（回显/保存共用）：空名补默认、同层重名加后缀、回写
     *  标题框；组递归到 children。**幂等** ⇒ 回显不会被无谓改写。 */
    function cycleNormalizeLevelTitles(rows) {
      /* [重名口径 2026-11-27 用户「有两个的时候第一个也要加后缀1」]
       * 同层**同类出现 ≥2 次** ⇒ 全部带序号（顺洗模式1/顺洗模式2）；
       * 只有 1 次 ⇒ 裸名；用户自定义名（与默认形态不同）不动。 */
      var counts = {};
      (rows || []).forEach(function (r) {
        if (!r) return;
        counts[r.mode] = (counts[r.mode] || 0) + 1;
      });
      var used = [];
      var seq = {};
      (rows || []).forEach(function (r) {
        if (!r) return;
        var base = cycleModeBaseTitle(r.mode);
        var cur = normalizeCycleTitle(r.title);
        var tail = (cur.indexOf(base) === 0) ? cur.slice(base.length) : null;
        var defaultLike = (cur === "") ||
          (tail !== null && (tail === "" || /^\d+$/.test(tail)));
        var n = (seq[r.mode] || 0) + 1;
        seq[r.mode] = n;
        var t;
        if ((counts[r.mode] || 1) > 1 && defaultLike) {
          t = base + String(n);
        } else if (cur) {
          t = cur;
        } else {
          t = base;
        }
        t = cycleUniqueTitle(t, used);
        if (r.title !== t) {
          r.title = t;
          if (r.titleInput && r.titleInput.value !== t) r.titleInput.value = t;
        }
        if (typeof r.syncName === "function") r.syncName();
        if (r.mode === CYCLE_GROUP.mode && Array.isArray(r.children)) {
          cycleNormalizeLevelTitles(r.children);
        }
      });
    }

    /** 实例当前触发条件的**短摘要**（组内子行标题旁显示；全部关 ⇒ 明说
     *  「未设置」——服务端对四触发全关的实例会整包拒）。
     *  [持续（秒）2026-12-01] 条件配了去抖（hold>0）⇒ 追加「持续Xs」。 */
    function cycleTriggerSummary(row) {
      var parts = [];
      function cmp(el) { return el && el.value === "lt" ? "<" : ">"; }
      function holdS(el) {
        var n = parseInt(el && el.value, 10) || 0;
        return n > 0 ? "持续" + n + "s" : "";
      }
      if (row.pressEnable.checked) {
        parts.push("压差" + cmp(row.pressCmp) +
          (parseFloat(row.pressTh.value) || 0).toFixed(2) + "MPa" +
          holdS(row.pressHold));
      }
      if (row.press1Enable.checked) {
        parts.push(PRESS1_LABEL + cmp(row.press1Cmp) +
          (parseInt(row.press1Kpa.value, 10) || 0) + "kPa" +
          holdS(row.press1Hold));
      }
      if (row.press2Enable.checked) {
        parts.push(PRESS2_LABEL + cmp(row.press2Cmp) +
          (parseInt(row.press2Kpa.value, 10) || 0) + "kPa" +
          holdS(row.press2Hold));
      }
      if (row.turb1Enable.checked) {
        parts.push(TURB1_LABEL + cmp(row.turb1Cmp) +
          (parseFloat(row.turb1Ntu.value) || 0).toFixed(2) + "NTU" +
          holdS(row.turb1Hold));
      }
      if (row.turb2Enable.checked) {
        parts.push(TURB2_LABEL + cmp(row.turb2Cmp) +
          (parseFloat(row.turb2Ntu.value) || 0).toFixed(2) + "NTU" +
          holdS(row.turb2Hold));
      }
      if (row.timerEnable.checked) {
        /* [定时切换 2026-12-18] 值+单位原样（90 秒显示"定时90秒"，不再
         * 取整成分钟撒谎）；空/非数字按 0。整分钟显示与旧文案逐字一致。 */
        var tv = parseFloat(row.timerMin.value);
        if (isNaN(tv)) tv = 0;
        parts.push("定时" + (Math.round(tv * 100) / 100) +
          (row.timerUnit.value === TIME_UNIT.m ? "分钟" : "秒"));
      }
      /* [统计归属 2026-12-01] 末尾追加（不统计＝不追加：那是缺省口径，
         摘要里只提示"有额外归属动作"的实例）。 */
      if (row.statMode && row.statMode.value !== "none") {
        parts.push("统计" + (row.statMode.value === "produce"
          ? "产水量" : "清洗量"));
      }
      return parts.length ? "触发：" + parts.join(" · ")
        : "触发：未设置（全部切换条件都关 ⇒ 服务端拒保存）";
    }

    /** 组内追加（「添加模式」按钮）：单模式继承对应单模式块六键；组合
     *  递归（层数由 CYCLE_GROUP.depthMax 兜住，服务端同样拒）。 */
    function cycleAddChild(groupRow) {
      if (cycle.updating || cycle.readOnly) return;
      if (groupRow.children.length >= CYCLE_GROUP.childrenMax) return;
      var mid = groupRow.addSel.value;
      if (mid === CYCLE_GROUP.mode) {
        if (groupRow.depth >= CYCLE_GROUP.depthMax) {
          HSF.statusMessage("组内嵌套最多 " + CYCLE_GROUP.depthMax +
                            " 层：本组不能再加组合");
          return;
        }
        var grp = normalizeCycleInstance(defCycleInstance(mid), groupRow.depth);
        grp.title = cycleDefaultTitle(mid, groupRow.children);
        cycleAppendChildRow(groupRow, grp);
        /* [整层重排 2026-11-27] 与顶层添加同口径：同层同类 ≥2 ⇒ 全部带号
           （不只给新行命名，见 cycleAddInstance 的说明）。 */
        cycleNormalizeLevelTitles(groupRow.children);
        cycleMarkDirty();
        cycleRenderChildren(groupRow);
        return;
      }
      if (!cycleModeName(mid)) return;
      var inst = newInheritedInstance(mid);
      inst.title = cycleDefaultTitle(mid, groupRow.children);
      cycleAppendChildRow(groupRow, inst);
      cycleNormalizeLevelTitles(groupRow.children);
      cycleMarkDirty();
      cycleRenderChildren(groupRow);
    }

    /** 组内顺序重排 + 序号/名称/摘要刷新（子项增删/换位后调）。 */
    function cycleRenderChildren(groupRow) {
      groupRow.children.forEach(function (cr, idx) {
        groupRow.childrenBox.appendChild(cr.root);
        setText(cr.order, String(idx + 1));
        if (typeof cr.syncName === "function") cr.syncName();
        if (typeof cr.refreshSummary === "function") cr.refreshSummary();
      });
      groupRow.refreshSummary();
      cycleApplyGate();
    }

    /** 组内换位（delta=-1 上移）——只动本组 children 顺序。 */
    function cycleMoveChild(groupRow, row, delta) {
      if (cycle.updating || cycle.readOnly) return;
      var arr = groupRow.children;
      var i = arr.indexOf(row);
      var j = i + delta;
      if (i < 0 || j < 0 || j >= arr.length) return;
      arr[i] = arr[j];
      arr[j] = row;
      cycleMarkDirty();
      cycleRenderChildren(groupRow);
    }

    /** 删除组内一项（子组连带其 children 一并销毁）。 */
    function cycleDeleteChild(groupRow, row) {
      if (cycle.updating || cycle.readOnly) return;
      var arr = groupRow.children;
      var i = arr.indexOf(row);
      if (i < 0) return;
      row.destroy();
      arr.splice(i, 1);
      cycleMarkDirty();
      cycleRenderChildren(groupRow);
    }

    /** 新建实例并按对应单模式块**继承六键**（设备/转速/方向/加速度/两个
     *  阀复位）——顶层「添加」与组内「添加模式」**共用同一份口径**
     *  （2026-11-26 用户「添加新模式的时候默认继承单模式的配置」）。 */
    function newInheritedInstance(mid) {
      var inst = normalizeCycleInstance(defCycleInstance(mid), 0);
      modeBlocks.forEach(function (blk) {
        if (blk.id === mid) {
          var m = modeBlockValues(blk);
          /* [禁用设备不扩散 2026-12-18] 继承是**新建**实例，不带禁用设备
           * （它们是模式块里的锁定存量占位；存量保留只发生在"已有配置
           * 原样回写"的路径上——模式载荷/实例卡）。 */
          var dis = autoDisabledDevices();
          inst.devices = (m.devices || []).filter(function (id) {
            return dis.indexOf(id) < 0;
          });
          inst.stirRpm = m.stirRpm;
          inst.stirReverse = m.stirReverse;
          inst.stirAccelRpmS = m.stirAccelRpmS;
          inst.resetValvesOnStop = m.resetValvesOnStop;
          inst.resetValvesOnEstop = m.resetValvesOnEstop;
          /* [逐实例调节阀 2026-12-05] 调节阀控制也继承单模式块。 */
          inst.valveControl = JSON.parse(JSON.stringify(m.valveControl || {}));
        }
      });
      return inst;
    }

    /** 「添加」：把下拉选中的模式/组合追加为新实例（同模式可重复；达上限
     *  置灰——闸在 cycleApplyGate，这里是兜底）。 */
    function cycleAddInstance() {
      if (cycle.updating || cycle.readOnly) return;
      if (cycle.list.length >= AUTO_CYCLE_INSTANCES_MAX) return;
      var mid = cycle.addSel.value;
      if (mid !== CYCLE_GROUP.mode && !cycleModeName(mid)) return;
      /* [组合 2026-11-27] 新组 = 空 children + 1 遍；组内子项不进顶层列表。 */
      var inst = (mid === CYCLE_GROUP.mode)
        ? normalizeCycleInstance(defCycleInstance(mid), 0)
        : newInheritedInstance(mid);
      /* [默认名 2026-11-27] 添加时就写默认名（单模式=模式显示名、组合=
         「组合」；**同层**重名追加数字后缀）⇒ 界面显示的永远是 title。
         [添加后整层重排 2026-11-27 复核实锅] 只给新行命名会让「首行裸名
         + 新行带号」并存（产水模式 / 产水模式2），违背「同类出现 ≥2 次
         ⇒ **全部**带号、第一个也是 1」的既定口径（cycleNormalizeLevelTitles
         只在回显时跑过）⇒ 本地添加也必须整层规整（幂等；自定义名不动）。 */
      inst.title = cycleDefaultTitle(mid, cycle.list);
      cycleAppendRow(inst);
      cycleNormalizeLevelTitles(cycle.list);
      cycleMarkDirty();
      cycleRenderOrder();
    }

    /** 上移/下移（delta=-1 上移）：只在实例列表内部换位。 */
    function cycleMoveRow(row, delta) {
      if (cycle.updating || cycle.readOnly) return;
      var i = cycle.list.indexOf(row);
      var j = i + delta;
      if (i < 0 || j < 0 || j >= cycle.list.length) return;
      cycle.list[i] = cycle.list[j];
      cycle.list[j] = row;
      cycleMarkDirty();
      cycleRenderOrder();
    }

    /** 删除一个实例（其余实例序号随 titles 规则整表重算）。 */
    function cycleDeleteRow(row) {
      if (cycle.updating || cycle.readOnly) return;
      var i = cycle.list.indexOf(row);
      if (i < 0) return;
      row.destroy();
      cycle.list.splice(i, 1);
      cycleMarkDirty();
      cycleRenderOrder();
    }

    /** 按当前列表顺序重排 DOM + 序号/名称/组摘要刷新。 */
    function cycleRenderOrder() {
      var part = cycle.list;
      part.forEach(function (row, idx) {
        cycle.listBox.appendChild(row.root);   /* appendChild ＝ 移动 */
        setText(row.order, String(idx + 1));
        /* [显示的就是 title 2026-11-27] 名称一律取 row.title（添加时给
           默认名、保存时同层去重）——不再用"模式名+序号"的显示期编号。
           cycleInstanceTitles 只留给服务端日志同算法的对照副本。 */
        if (typeof row.syncName === "function") row.syncName();
        if (typeof row.refreshSummary === "function") row.refreshSummary();
      });
      cycleApplyGate();
    }

    /** 权限闸 + 逐行控件可用性（老服务端只读 / 无管理权限不能改）。
     *  [顺序钉死] refreshBeat 的通用权限闸（cfgControls.forEach 全量
     *  置灰/点亮）**之后**必须再刷一遍本闸：上移/下移的可用性只由
     *  位置算（i > 0 / i < part.length - 1），不能被通用闸抹平。
     *  [组] 组内逐行/深度/子项上限由 row.gateChildren 递归处理
     *  （同样必须在通用闸之后——它要在"全点亮"之后再把边界的压回去）。 */
    function cycleApplyGate() {
      if (!cycle.list) return;               /* 循环区还没建（早于建卡） */
      var can = canCfg() && !cycle.readOnly;
      var part = cycle.list;
      var atMax = part.length >= AUTO_CYCLE_INSTANCES_MAX;
      part.forEach(function (row, i) {
        setEnabled(row.toggleBtn, can);
        setEnabled(row.up, can && i > 0);
        setEnabled(row.down, can && i < part.length - 1);
        setEnabled(row.del, can);
        row.controls.forEach(function (el) { setEnabled(el, can); });
        /* [联动置灰重挂 2026-12-18] 整卡点亮会抹掉行内「勾选联动置灰」
         * （五组触发条件/搅拌延迟前提）⇒ 闸之后压回（与上移/下移边界
         * 同一纪律：通用闸管权限，行内状态管行内状态）。 */
        if (typeof row.refreshLinks === "function") row.refreshLinks();
        if (typeof row.gateChildren === "function") row.gateChildren(can);
      });
      setEnabled(cycle.addSel, can && !atMax);
      setEnabled(cycle.addBtn, can && !atMax);
      /* [总循环次数 2026-11-27] 与实例行同闸：老服务端（无 instances ⇒
         readOnly）与无管理权限一律置灰 ⇒ 界面改不动 ⇒ 载荷不会带上
         服务端不认识的 topRepeat（否则整包被拒，modes/lights 一起丢）。 */
      setEnabled(cycle.topRepeat, can);
      cycle.addBtn.title = atMax
        ? "最多 " + AUTO_CYCLE_INSTANCES_MAX + " 个实例"
        : "把下拉里的模式/组合追加为新的循环实例（同一模式可重复添加）";
      setText(cycle.readHint, cycle.readOnly
        ? "当前服务端不支持循环实例（按旧配置只读显示）" : "");
    }

    /** 实例列表 → 载荷（协议全键；kPa→MPa 只在这一处换算）。
     *  [嵌套组合 2026-11-27] mode="group" 的项输出
     *  `{mode:"group", title, repeat, children:[…]}`（组是容器：不带
     *  触发/设备键；children 递归——子组同样有自己的 repeat）；
     *  普通实例输出全键（含 title）。
     *  [同层重名去重 2026-11-27] 保存时按**同一层**（顶层列表 / 某个组的
     *  children）去重：重名追加数字后缀（组合→组合2），并回写界面。 */
    function cycleInstancesPayload() {
      /** 写回该行的最终 title（去重后），刷新标题文本/输入框。 */
      function wireTitle(row, used) {
        var t = cycleUniqueTitle(cycleRowBaseTitle(row), used);
        if (row.title !== t) {
          row.title = t;
          if (row.titleInput && row.titleInput.value !== t) {
            row.titleInput.value = t;
          }
          if (typeof row.syncName === "function") row.syncName();
        }
        return t;
      }
      /** 一个单模式实例的全键（46 键 = 37 + 搅拌延迟/时长/强制九键
       *  2026-12-17；与桌面弹卡 A8g7d 的 46 键同数）。 */
      function instancePayload(row, used) {
        return {
          mode: row.mode,
          title: wireTitle(row, used),
          /* [禁用设备过滤 2026-12-18] checkedValues() 由控件报业务 id
           * （锁定占位条目恒勾选 ⇒ 存量禁用设备照旧出门，不静默丢）。 */
          devices: row.devCombo.checkedValues().filter(function (id) {
            return id;
          }),
          pressEnabled: !!row.pressEnable.checked,
          pressThreshold: clampFloat(row.pressTh, CYCLE.pressDef, 0,
                                      CYCLE.pressMax),
          pressCompare: row.pressCmp.value || CYCLE.compareDef,
          /* [持续（秒）2026-12-01] 界面秒 ×1000 = 协议毫秒（0=立即；
             上限 CYCLE.holdMaxS=600s ⇔ 服务端 AUTO_CYCLE_HOLD_MS_MAX）。 */
          pressHoldMs: clampInt(row.pressHold, 0, 0, CYCLE.holdMaxS) * 1000,
          press1Enabled: !!row.press1Enable.checked,
          press1Threshold: clampInt(row.press1Kpa, CYCLE_PRESS12.kpaDef,
                                     CYCLE_PRESS12.kpaMin,
                                     CYCLE_PRESS12.kpaMax) / 1000.0,
          press1Compare: row.press1Cmp.value || CYCLE_PRESS12.compareDef,
          press1HoldMs: clampInt(row.press1Hold, 0, 0,
                                 CYCLE.holdMaxS) * 1000,
          press2Enabled: !!row.press2Enable.checked,
          press2Threshold: clampInt(row.press2Kpa, CYCLE_PRESS12.kpaDef,
                                     CYCLE_PRESS12.kpaMin,
                                     CYCLE_PRESS12.kpaMax) / 1000.0,
          press2Compare: row.press2Cmp.value || CYCLE_PRESS12.compareDef,
          press2HoldMs: clampInt(row.press2Hold, 0, 0,
                                 CYCLE.holdMaxS) * 1000,
          turb1Enabled: !!row.turb1Enable.checked,
          turb1Threshold: clampFloat(row.turb1Ntu, 5.0, 0, 100),
          turb1Compare: row.turb1Cmp.value || CYCLE.compareDef,
          turb1HoldMs: clampInt(row.turb1Hold, 0, 0,
                                CYCLE.holdMaxS) * 1000,
          turb2Enabled: !!row.turb2Enable.checked,
          turb2Threshold: clampFloat(row.turb2Ntu, 1.0, 0, 100),
          turb2Compare: row.turb2Cmp.value || CYCLE.compareDef,
          turb2HoldMs: clampInt(row.turb2Hold, 0, 0,
                                CYCLE.holdMaxS) * 1000,
          timerEnabled: !!row.timerEnable.checked,
          /* [定时切换支持秒/分钟 2026-12-18] (值, 单位) 新键 = 当前单位
           * 原量（定点框已收敛两位小数、按单位上限钳位）；老键
           * timerMinutes 继续输出 = 值×单位换算分钟四舍五入钳位（服务端
           * 老兼容路径与既有断言；服务端运行期以新键毫秒为准）。 */
          timerValue: row.timerSw.readValue(),
          timerUnit: row.timerSw.readUnit(),
          timerMinutes: (function () {
            var ms = row.timerSw.readValue()
              * TIME_UNIT.factorMs[row.timerSw.readUnit()];
            var mins = Math.floor(ms / 60000 + 0.5);
            return Math.max(CYCLE.minMinutes,
                            Math.min(CYCLE.maxMinutes, mins));
          })(),
          /* [web 对齐桌面 2026-12-18] 钳位上限随「搅拌最高转速」的动态值
           * （与 rpm.max 联动同源——stirMaxCap 一处定义，防两处漂移）。 */
          stirRpm: clampInt(row.rpm, RPM.def, RPM.min,
                            Math.min(RPM.max, stirMaxCap())),
          stirReverse: row.reverse.value === "1",
          stirAccelRpmS: clampInt(row.accel, ACCEL.def,
                                  ACCEL.min, ACCEL.max),
          /* [搅拌电机扩展 + 强制运行时间 2026-12-17 任务C] 三组 (启用,
           * 值, 单位)：值 = **当前单位**下的量（定点框已按两位小数收敛、
           * 按当前单位上限钳位），服务端按 值×单位 现算毫秒；单位只发
           * s/m。强制组与搅拌无关，恒发。 */
          stirDelayEnabled: !!row.stirDelay.enable.checked,
          stirDelayValue: row.stirDelay.readValue(),
          stirDelayUnit: row.stirDelay.readUnit(),
          stirRunEnabled: !!row.stirRun.enable.checked,
          stirRunValue: row.stirRun.readValue(),
          stirRunUnit: row.stirRun.readUnit(),
          forceRunEnabled: !!row.forceRun.enable.checked,
          forceRunValue: row.forceRun.readValue(),
          forceRunUnit: row.forceRun.readUnit(),
          resetValvesOnStop: !!row.rstStop.checked,
          resetValvesOnEstop: !!row.rstEstop.checked,
          stirSwitchPolicy: row.stirSwitch.value || SWITCH_DEF,
          inletSwitchPolicy: row.inletSwitch.value || SWITCH_DEF,
          /* [2026-12-13] 加药计量泵/加药调节阀换相策略。 */
          dosingPumpSwitchPolicy: row.dpSwitch.value || SWITCH_DEF,
          dosingValveSwitchPolicy: row.dvSwitch.value || SWITCH_DEF,
          dosingStirPumpSwitchPolicy: row.dspSwitch.value || SWITCH_DEF,
          /* [统计归属 2026-12-01] produce/clean/none（下拉只有三值；缺省
             按 mode 推导，见 statModeDef）⇒ 提交面永远合法。 */
          statMode: row.statMode.value,
          /* [逐实例调节阀 2026-12-05] 两台阀的覆盖表（缺省也发全量——
             用户能逐实例改，服务端按实例优先）。 */
          valveControl: row.valveControl.values(),
        };
      }
      /** 一个组的载荷（容器四键；children 递归）。 */
      function groupPayload(row, used) {
        return {
          mode: CYCLE_GROUP.mode,
          title: wireTitle(row, used),
          repeat: clampInt(row.repeatInput, CYCLE_GROUP.repeatDef,
                           CYCLE_GROUP.repeatMin, CYCLE_GROUP.repeatMax),
          children: levelPayload(row.children),
        };
      }
      /** 一层（顶层或某组的 children）：同一层内去重后逐项输出。 */
      function levelPayload(rows) {
        var used = [];
        return (rows || []).slice(0, CYCLE_GROUP.childrenMax)
          .map(function (row) {
            return row.mode === CYCLE_GROUP.mode
              ? groupPayload(row, used)
              : instancePayload(row, used);
          });
      }
      return levelPayload(cycle.list.slice(0, AUTO_CYCLE_INSTANCES_MAX));
    }

    /** 自动循环配置（cycle 子节）的载荷：{enabled, instances}。
     *  [老服务端闸] 只在「服务端回显过 instances」时才发 instances——
     *  旧版服务端对未知键是**整包拒**（不是丢弃），无条件带上会让同包
     *  的 modes/lights/stirMaxRpm 一起存不进去。行只在回显过 instances
     *  后才可编辑 ⇒ 用户动过 ⇒ 必然回显过（桌面同款口径）。 */
    function autoCycleValues() {
      var values = { enabled: !!cycle.enabled.cb.checked };
      if (cycle.serverKeys.instances) {
        values.instances = cycleInstancesPayload();
      }
      /* [顶层总循环次数 2026-11-27] 只在「用户改过」或「服务端回显过该键」
         时发送——老服务端对未知键**整包拒**，无条件带上会让同包的
         modes/lights/stirMaxRpm 一起存不进去（与 instances 同口径）。
         越界钳位到 0..999（与 minutes 同口径）。 */
      if (cycle.serverKeys.topRepeat || cycle.topRepeatDirty) {
        values.topRepeat = clampInt(cycle.topRepeat, CYCLE.topRepeatDef,
                                    CYCLE.topRepeatMin,
                                    CYCLE.topRepeatMax);
      }
      return values;
    }

    /** 旧键派生视图 → 实例列表（**只读显示**用；不进载荷）。
     *  cycleModes（有序去重）+ stageCfg（每阶段五键）——旧契约下同模式
     *  不能重复 ⇒ 每模式至多一实例，派生无歧义。 */
    function legacyCycleInstances(c) {
      var modes = Array.isArray(c.cycleModes) ? c.cycleModes : [];
      var stage = (c.stageCfg && typeof c.stageCfg === "object")
        ? c.stageCfg : {};
      var out = [];
      modes.forEach(function (mid) {
        if (!cycleModeName(mid)) return;      /* 未知模式跳过 */
        var inst = defCycleInstance(mid);
        var sub = stage[mid];
        if (sub && typeof sub === "object") {
          if (sub.pressEnabled !== undefined) {
            inst.pressEnabled = !!sub.pressEnabled;
          }
          var th = parseFloat(sub.pressThreshold);
          if (!isNaN(th)) {
            inst.pressThreshold =
              Math.max(0, Math.min(CYCLE.pressMax, th));
          }
          if (sub.pressCompare === "lt" || sub.pressCompare === "gt") {
            inst.pressCompare = sub.pressCompare;
          }
          if (sub.timerEnabled !== undefined) {
            inst.timerEnabled = !!sub.timerEnabled;
          }
          var tm = parseInt(sub.timerMinutes, 10);
          if (!isNaN(tm)) {
            inst.timerMinutes = Math.max(CYCLE.minMinutes,
                                         Math.min(CYCLE.maxMinutes, tm));
          }
        }
        /* [定时切换 2026-12-18] 旧键派生：timerMinutes 是唯一真值来源
         * ⇒ 回填 (值,单位)（单位 m），defCycleInstance 的 10.0/m 缺省
         * 不覆盖它（否则行上显示 10 分钟、实际配 30 分钟）。 */
        inst.timerValue = inst.timerMinutes;
        inst.timerUnit = TIME_UNIT.m;
        out.push(inst);
      });
      return out;
    }

    /** 把 auto 节的 cycle 子节铺到控件（缺键 ⇒ 保持缺省，不误改）。
     *  [两条路] 应答带 instances ⇒ 可编辑实例列表；缺 instances（老服务端）
     *  ⇒ 用旧键派生视图合成**只读**显示（编辑控件禁用 + 状态行提示，
     *  绝不发送 instances 键——老服务端对未知键整包拒）。 */
    function populateCycle(c) {
      window.__cycLog = window.__cycLog || [];
      if (!c || typeof c !== "object") return;
      /* [服务端认识哪些新键] 回显里有哪个键 ⇒ 提交时可以发哪个键。
         cycleModes/stageCfg 降级为派生视图后**不再是提交面**，故不再进
         serverKeys（只有 instances 决定载荷）。 */
      if ("instances" in c) cycle.serverKeys.instances = true;
      /* [顶层总循环次数 2026-11-27] 回显过 ⇒ 记下（提交面新增该键）；值
         缺省/非法按 0（一直循环），并钳位到 0..999。 */
      if ("topRepeat" in c) {
        cycle.serverKeys.topRepeat = true;
        var _tr = parseInt(c.topRepeat, 10);
        if (isNaN(_tr)) _tr = CYCLE.topRepeatDef;
        _tr = Math.max(CYCLE.topRepeatMin,
                       Math.min(CYCLE.topRepeatMax, _tr));
        cycle.topRepeat.value = String(_tr);
      }
      /* [回显一律覆盖] 既有口径「服务端回显 = 事实 ⇒ 覆盖界面」不变。 */
      var prev = cycle.updating;
      cycle.updating = true;
      try {
        cycle.enabled.cb.checked = c.enabled === undefined
          ? CYCLE.enabledDef : !!c.enabled;
        if (Array.isArray(c.instances)) {
          /* 服务端实例列表（camelCase 全键）→ 规整 → 整表重建（可编辑）。
             未知 mode 丢弃（前向兼容；服务端本就不认池外 id）；
             「group」是合法的容器项（组内 children 递归规整）。 */
          cycleSetInstances(
            c.instances.map(function (item) {
              return normalizeCycleInstance(item, 0);
            }).filter(function (inst) {
              return inst.mode === CYCLE_GROUP.mode ||
                !!cycleModeName(inst.mode);
            }),
            false);
        } else {
          /* 老服务端：旧键派生视图合成只读显示。 */
          cycleSetInstances(legacyCycleInstances(c), true);
        }
      } finally {
        cycle.updating = prev;
      }
      /* [web 对齐桌面 2026-12-18] 回显 = 事实 ⇒ 脏提示清零（桌面
         _populate_cycle 重建后 _cycle_set_dirty(False) 同款）。 */
      cycleSetDirty(false);
      window.__cycLog.push({
        what: "populateCycle",
        hasInstances: Array.isArray(c.instances),
        hasStage: !!(c && c.stageCfg),
        rows: cycle.list.length,
        readOnly: cycle.readOnly,
      });
    }

    /** 整表重建实例行（回显/程序化改动；不算用户动作）。 */
    function cycleSetInstances(instances, readOnly) {
      cycle.readOnly = !!readOnly;
      cycle.list.forEach(function (row) { row.destroy(); });
      cycle.list = [];
      (Array.isArray(instances) ? instances : [])
        .slice(0, AUTO_CYCLE_INSTANCES_MAX)
        .forEach(function (inst) { cycleAppendRow(inst); });
      /* [名称 2026-11-27] 回显后按同层规则补默认名/去重（幂等：服务端
         已给唯一名字 ⇒ 一个字段都不改）。 */
      cycleNormalizeLevelTitles(cycle.list);
      cycleRenderOrder();
    }

    /* ==================== 动作 ==================== */
    function canCfg() {
      return app.canPerm(PERM.ACCOUNT_ADMIN);
    }

    async function setMode(mode) {
      if (!app.canPerm(PERM.MODE_SWITCH)) {
        HSF.statusMessage("权限不足：切换运行模式需要管理员账户");
        return;
      }
      if (!linkReady()) {
        HSF.statusMessage("未连接服务端");
        return;
      }
      HSF.statusMessage("正在切换运行模式…");
      var doc = await withTimeout(HSF.api.setMode(mode), "切换运行模式");
      if (doc && doc.ok) {
        store.applyEvent("mode", doc);
        HSF.statusMessage("运行模式已切到 " + (mode ? "自动" : "手动"));
      } else {
        HSF.statusMessage(failText("切换失败：", (doc && doc.err) || "未知"));
      }
    }

    async function setAutoRunning(wantOn) {
      if (!app.canPerm(PERM.AUTO_CONTROL)) {
        HSF.statusMessage("权限不足：自动运行控制需要管理员账户");
        return;
      }
      if (!linkReady()) {
        HSF.statusMessage("未连接服务端");
        return;
      }
      HSF.statusMessage("正在" + (wantOn ? "启动" : "停止") + "自动运行…");
      var doc = await withTimeout(HSF.api.autoControl({ on: wantOn }),
                                  wantOn ? "启动自动运行" : "停止自动运行");
      if (doc && doc.ok) {
        store.applyEvent("mode", doc);
        HSF.statusMessage("自动运行已" + (wantOn ? "启动" : "停止"));
      } else {
        HSF.statusMessage(failText("操作失败：", (doc && doc.err) || "未知"));
      }
    }

    function configGate() {
      if (!linkReady()) {
        HSF.statusMessage("未连接服务端");
        return false;
      }
      if (!canCfg()) {
        HSF.statusMessage("权限不足：修改服务端配置需要管理员账户");
        return false;
      }
      return true;
    }

    async function fetchConfig(silent) {
      if (!linkReady()) {
        if (!silent) HSF.statusMessage("未连接服务端");
        return;
      }
      configFetched = true;
      var doc = await withTimeout(HSF.api.configGet(), "读取配置");
      if (doc && doc.ok) {
        populate(doc);
        if (!silent) HSF.statusMessage("配置已刷新");
      } else if (!silent) {
        HSF.statusMessage(failText("读取配置失败：", (doc && doc.err) || "未知"));
      }
    }

    /* [单模式块 → 实例可继承六键] 设备/转速/方向/加速度/阀复位；
     * 与 autoConfigValues（提交）同一份口径。 */
    function modeBlockValues(blk) {
      return {
        /* [禁用设备过滤 2026-12-18] checkedValues() 由控件报业务 id
         * （锁定占位条目恒勾选 ⇒ 存量禁用设备照旧出门，不静默丢）。 */
        devices: blk.devCombo.checkedValues().filter(function (id) {
          return id;
        }),
        stirRpm: clampInt(blk.rpm, RPM.def, RPM.min, RPM.max),
        stirReverse: blk.reverse.value === "1",
        /* [2026-11-25] 搅拌变频器加速度（rpm/s；0=跟随变频器）。 */
        stirAccelRpmS: clampInt(blk.accel, ACCEL.def, ACCEL.min, ACCEL.max),
        resetValvesOnStop: blk.rstStop.checked,
        resetValvesOnEstop: blk.rstEstop.checked,
        /* [调节阀 2026-12-05；PID 全局化 2026-12-09] 两台调节阀只发
           工艺三键（mode/openPct/flowSet）——Kp/Ki/Kd 挪全局 valvePid。 */
        valveControl: (function () {
          var out = {};
          ["inletValve", "dosingValve"].forEach(function (rid) {
            var w = blk.vc[rid];
            var openp = parseFloat(w.open.value);
            var flow = parseFloat(w.flow.value);
            out[rid] = {
              mode: w.mode.value === "flow" ? "flow" : "fixed",
              openPct: isNaN(openp) ? 50 : Math.max(0, Math.min(100, openp)),
              flowSet: isNaN(flow) ? 0 : Math.max(0, Math.min(100000, flow)),
            };
          });
          return out;
        })(),

      };
    }

    function autoConfigValues() {
      var modes = {};
      /* [modeBlockValues 2026-11-26] 六键口径与「添加实例继承单模式」
       * 共用一份，防两处漂移。 */
      modeBlocks.forEach(function (blk) {
        modes[blk.id] = modeBlockValues(blk);
      });
      /* [只发服务端认识的模式 2026-11-18] 见 serverKnownModes 的说明。 */
      var allowed = (serverKnownModes === null)
        ? ["produce", "backwash", "rinse"]
        : serverKnownModes;
      skippedModes = Object.keys(modes).filter(function (id) {
        return allowed.indexOf(id) < 0;
      });
      var sendModes = {};
      Object.keys(modes).forEach(function (id) {
        if (allowed.indexOf(id) >= 0) sendModes[id] = modes[id];
      });
      /* [按钮灯闪烁 2026-11-24] 三盏灯各自亮/灭毫秒（键名见 BLINK_LIGHTS
         ——与 proto.AUTO_LIGHT_* 逐字同值）。 */
      var lights = {};
      BLINK_LIGHTS.forEach(function (row) {
        var c = autoLights[row[0]];
        if (!c) return;
        lights[row[2]] = clampInt(c.on, BLINK.onDef, BLINK.min, BLINK.max);
        lights[row[3]] = clampInt(c.off, BLINK.offDef, BLINK.min, BLINK.max);
      });
      /* [PID 全局化 2026-12-09] auto 节顶层 valvePid 子节：两台调节阀
         各一套 Kp/Ki/Kd（键名与 server_py proto.AUTO_PID_KEY 逐字同值）。
         控件未建（globalPidEd 为 null）时发缺省 5/1/0，保证键形完整。 */
      var pidOut = {};
      ["inletValve", "dosingValve"].forEach(function (rid) {
        var w = globalPidEd && globalPidEd.pid
          ? globalPidEd.pid[rid] : null;
        var kp = w ? parseFloat(w.kp.value) : NaN;
        var ki = w ? parseFloat(w.ki.value) : NaN;
        var kd = w ? parseFloat(w.kd.value) : NaN;
        pidOut[rid] = {
          kp: isNaN(kp) ? 5 : Math.max(0, Math.min(1000, kp)),
          ki: isNaN(ki) ? 1 : Math.max(0, Math.min(1000, ki)),
          kd: isNaN(kd) ? 0 : Math.max(0, Math.min(1000, kd)),
        };
      });
      /* [流量闭环自学习 2026-12-10] 只发跃迁阈值（逐阀），**不带 tables**
         ——表是服务端学习产物，客户端回写会覆盖服务端最新学习值
         （服务端对缺 tables 保持原表不动）。 */
      var jumpOut = {};
      ["inletValve", "dosingValve"].forEach(function (rid) {
        var w = globalPidEd && globalPidEd.jumps
          ? globalPidEd.jumps[rid] : null;
        var v = w ? parseFloat(w.value) : NaN;
        jumpOut[rid] = isNaN(v) ? 1.0 : Math.max(0.1, Math.min(100, v));
      });
      var learnOut = { jumpFlow: jumpOut };
      return {
        modes: sendModes,
        cycle: autoCycleValues(),
        lights: lights,
        valvePid: pidOut,
        valveLearn: learnOut,
        /* [2026-11-25] 搅拌最高转速（auto 节顶层）。 */
        stirMaxRpm: stirMax
          ? clampInt(stirMax, STIRMAX.def, STIRMAX.min, STIRMAX.max)
          : STIRMAX.def,
      };
    }

    async function applyAuto() {
      if (!configGate()) return;
      var payload = Object.assign({ section: "auto" }, autoConfigValues());
      HSF.statusMessage("正在应用自动配置（模式 + 循环 + 按钮灯）…");
      var doc = await withTimeout(HSF.api.configSet(payload), "应用自动配置");
      if (doc && doc.ok) {
        /* [web 对齐桌面 2026-12-18] 应用成功 ⇒ 脏提示清零（populate→
           populateCycle 通常也会清；这里兜底防应答缺 auto 节时残留）。 */
        cycleSetDirty(false);
        populate(doc);
        var skipNote = "";
        if (skippedModes && skippedModes.length) {
          var names = skippedModes.map(function (id) {
            for (var i = 0; i < modesList.length; i++) {
              if (modesList[i].id === id) return modesList[i].name;
            }
            return id;
          });
          skipNote = "（服务端不支持" + names.join("、") + "，已跳过）";
        }
        HSF.statusMessage("自动配置已生效（模式 + 自动循环）" + skipNote);
      } else {
        HSF.statusMessage(failText("应用失败：", (doc && doc.err) || "未知"));
      }
    }

    async function applyCollect(parts) {
      if (!configGate()) return;
      var values = {};
      collectRows.forEach(function (row) {
        /* [加药两行 2026-12-03] 加药四键由下面的 dosingSeen 门**单独**下发
         * （老服务端缺键 ⇒ 整包拒会把同卡其它采集项一起存不上）；
         * 通用循环跳过这两行，避免绕过快照门。 */
        if (row[0].indexOf("dosing") === 0) return;
        /* 行第 5 位是独立周期范围（DOSING_POLL）；既有 7 行无该位 ⇒
         * 回落 POLL（50~60000）。 */
        var rng = row[4] || POLL;
        values[row[0]] = row[1].checked;
        values[row[2]] = clampInt(row[3], rng.min, rng.min, rng.max);
      });
      /* [采集连接参数 2026-12-04] 只发 GET 见过的键（老服务端对未知键整包
       * 拒 ⇒ 无脑随发会把开关/周期一起打红）。先界面层自检，无效就明说
       * 不发包：串口/IP 非空；[串口设置区 2026-12-07] 485 行波特率取自
       * 「串口设置」小节（下拉，恒在范围内）；端口 1~65535 的整数。 */
      for (var _ci = 0; _ci < collectRows.length; _ci++) {
        var _row = collectRows[_ci];
        var _conn = _row[5];
        if (!_conn) continue;
        var _label = COLLECT_ROWS[_ci] ? COLLECT_ROWS[_ci][0] : "";
        var _isSer = _conn[0] === "serial";
        /* [未配置的 TCP 设备] 无数字量模块时 GET 的数字量 IP 是空串 ⇒
         * 两键都**不发**（不是错误；否则用户改不了任何采集项）。485 行
         * 空串口是真错误（服务端也拒），保留界面侧明说。 */
        if (!_isSer && connSeen[_conn[1]]
                && !String(_row[6].value || "").trim()) {
          continue;
        }
        if (connSeen[_conn[1]]) {
          var _v1 = String(_row[6].value || "").trim();
          if (!_v1) {
            HSF.statusMessage("采集配置：" + _label + " 的" +
              (_isSer ? "串口号" : "IP/主机名") + "不能为空");
            return;
          }
          /* [IP 合法性 2026-12-04] 失焦已描红；提交再拦一次。 */
          if (!_isSer && !validHost(_v1)) {
            HSF.statusMessage("采集配置：" + _label +
              " 的 IP/主机名格式不合法（" + _v1 + "）");
            return;
          }
          values[_conn[1]] = _v1;
        }
        if (_isSer) {
          /* [串口设置区 2026-12-07] 波特率不再逐行设——485 同口同波特率是
           * 物理约束（服务端 baud_conflicts 强校验）。该行 <dev>Baudrate
           * 协议键照发，值 = 所选串口在「串口设置」小节的波特率；设置区
           * 缺席（老服务端没枚举 serialPorts）⇒ 兜底该口最近一次 GET 的
           * 值；拿不到 ⇒ 跳过该键（不编造，与「GET 见过才发」同纪律）。 */
          if (connSeen[_conn[2]]) {
            var _bv = baudForPort(_row[6].value);
            if (_bv !== null) values[_conn[2]] = _bv;
          }
        } else if (connSeen[_conn[2]]) {
          var _v2 = String(_row[7].value || "").trim();
          var _n = parseInt(_v2, 10);
          if (!/^[0-9]+$/.test(_v2) || isNaN(_n) ||
                  _n < TCP_PORT_MIN || _n > TCP_PORT_MAX) {
            HSF.statusMessage("采集配置：" + _label + " 的端口必须是 " +
              TCP_PORT_MIN + "~" + TCP_PORT_MAX + " 的整数");
            return;
          }
          values[_conn[2]] = _n;
        }
        /* [站号 2026-12-04] 只发 GET 见过的键；1~247（同总线重复由服务端
         * 整包拒并报出是哪两台）。 */
        if (_conn[3] && unitSeen[_conn[3]]) {
          var _u = String(_row[8].value || "").trim();
          var _un = parseInt(_u, 10);
          if (!/^[0-9]+$/.test(_u) || isNaN(_un)
                  || _un < UNIT_MIN || _un > UNIT_MAX) {
            HSF.statusMessage("采集配置：" + _label + " 的站号必须是 " +
              UNIT_MIN + "~" + UNIT_MAX + " 的整数");
            return;
          }
          values[_conn[3]] = _un;
        }
      }
      /* 逐台开关之外仍带共同键（兼容旧服务端；参考 _apply_collect 同款）。 */
      values.turbidityEnabled = !!(values.turbidity1Enabled ||
                                   values.turbidity2Enabled);
      values.turbidityPollMs = clampInt(collectRows[2][3], POLL.min,
                                        POLL.min, POLL.max);   /* = 进水浊度仪 的 */
      /* [滤速 2026-11-25] 过滤面积（m²；0=未设置）。 */
      values.filterAreaM2 = Math.max(0, Math.min(10000,
        parseFloat(filterArea.value) || 0));
      /* [模拟量通道与量程 2026-11-20] 同一次下发（collect 节）。
       * [下限在前] 服务端交叉校验按「另一侧当前值」判 ⇒ 先发下限再发上限。 */
      /* [压差来源 2026-11-30] analog / difference（下拉只有这两项，
       * 非法值发不出去；服务端对未知值 fail-closed 明确拒绝）。 */
      values.pressSource = pressSource.value;
      values.pressChannel = clampInt(anPressCh, 0, 0, 31);
      values.pressLowMpa = parseFloat(anPressLow.value) || 0;
      values.pressHighMpa = parseFloat(anPressHigh.value) || 1;
      values.tempChannel = clampInt(anTempCh, 0, 0, 31);
      /* [web 对齐桌面 2026-12-18] 温度量程保 1 位小数（框已定点收敛；
       * clampInt 会把 37.5 这类半度值截成 37——服务端按浮点收）。 */
      values.tempLowC = clampFloat(anTempLow, 0, -100, 100);
      values.tempHighC = clampFloat(anTempHigh, 100, -50, 500);
      values.pressBelow4Valid = !!anPressBelow4Row.cb.checked;
      values.tempBelow4Valid = !!anTempBelow4Row.cb.checked;
      /* [压力1/压力2 2026-11-23] 与压差计同一次下发（collect 节 8 个键；
       * 通道号上限与压差计一致——下拉条目由 analogChannels 决定）。 */
      values.press1Channel = clampInt(anPress1Ch, PRESS_SENSOR_DEF.press1Channel,
                                      0, 31);
      values.press1LowMpa = parseFloat(anPress1Low.value) || 0;
      values.press1HighMpa = parseFloat(anPress1High.value) || 1;
      values.press1Below4Valid = !!anPress1Below4Row.cb.checked;
      values.press2Channel = clampInt(anPress2Ch, PRESS_SENSOR_DEF.press2Channel,
                                      0, 31);
      values.press2LowMpa = parseFloat(anPress2Low.value) || 0;
      values.press2HighMpa = parseFloat(anPress2High.value) || 1;
      values.press2Below4Valid = !!anPress2Below4Row.cb.checked;
      function rangeNum(el, def) {
        var v = parseFloat(el.value);
        return isNaN(v) ? def : v;
      }
      if (displayRangeSeen) {
        values.turbidity1RangeMin = rangeNum(turb1Range.lo, 0);
        values.turbidity1RangeMax = rangeNum(turb1Range.hi, 20);
        values.turbidity2RangeMin = rangeNum(turb2Range.lo, 0);
        values.turbidity2RangeMax = rangeNum(turb2Range.hi, 20);
        values.temphumTempLowC = rangeNum(thTempRange.lo, 0);
        values.temphumTempHighC = rangeNum(thTempRange.hi, 60);
        values.vfdSpeedRangeMin = rangeNum(vfdSpeedRange.lo, 0);
        values.vfdSpeedRangeMax = rangeNum(vfdSpeedRange.hi, 1440);
        values.vfdMotorTempRangeMin = rangeNum(vfdMtempRange.lo, 0);
        values.vfdMotorTempRangeMax = rangeNum(vfdMtempRange.hi, 100);
        /* [浊度仪水温渐变 2026-12-09] 自己的一档（缺省 0~50 ℃）。 */
        values.turbTempRangeMin = rangeNum(turbTempRange.lo, 0);
        values.turbTempRangeMax = rangeNum(turbTempRange.hi, 50);
        values.turbidity1GradientEnabled = !!turb1Range.cb.checked;
        values.turbidity2GradientEnabled = !!turb2Range.cb.checked;
        values.temphumTempGradientEnabled = !!thTempRange.cb.checked;
        values.vfdSpeedGradientEnabled = !!vfdSpeedRange.cb.checked;
        values.vfdMotorTempGradientEnabled = !!vfdMtempRange.cb.checked;
        values[pressGrad.key] = !!pressGrad.cb.checked;
        values[press1Grad.key] = !!press1Grad.cb.checked;
        values[press2Grad.key] = !!press2Grad.cb.checked;
      }
      /* [2026-12-03 装配解耦重排] 非 485 四开关行已从采集卡删除（服务端
       * 键保留，仅界面不再提供）⇒ 不再随包下发这四键。 */
      /* [加药两行 2026-12-03] 四键只在收到过服务端回显（dosingSeen）时
       * 随发——老服务端不认识这些键，整包拒会把其它采集开关一起存不上。
       * [行对象是数组] 启用位在 row[1]（不是 row.checked）；周期走
       * clampCollectPoll（行第 5 位是独立范围 DOSING_POLL）。 */
      if (dosingSeen) {
        var dfRow = collectRowByName("dosingFlowEnabled");
        if (dfRow) {
          values.dosingFlowEnabled = !!dfRow[1].checked;
          values.dosingFlowPollMs = clampCollectPoll("dosingFlowPollMs",
            DOSING_POLL);
        }
        var dvRow = collectRowByName("dosingValveEnabled");
        if (dvRow) {
          values.dosingValveEnabled = !!dvRow[1].checked;
          values.dosingValvePollMs = clampCollectPoll("dosingValvePollMs",
            DOSING_POLL);
        }
        /* [计量泵 2026-12-12] 同门下发（新 CFGK_DOSING_PUMP_*）。 */
        var dpRow = collectRowByName("dosingPumpEnabled");
        if (dpRow) {
          values.dosingPumpEnabled = !!dpRow[1].checked;
          values.dosingPumpPollMs = clampCollectPoll("dosingPumpPollMs",
            DOSING_POLL);
        }
      }
      /* [拆卡 2026-12-05] 按卡过滤：采集配置只发设备/连接/滤速；
       * 模拟量与显示只发本卡管的 collect 键（服务端支持部分键）。 */
      if (parts === "display") {
        Object.keys(values).forEach(function (k) {
          if (!ANALOG_DISPLAY_KEYS[k]) delete values[k];
        });
      } else if (parts === "table") {
        Object.keys(values).forEach(function (k) {
          if (ANALOG_DISPLAY_KEYS[k]) delete values[k];
        });
      }
      var payload = Object.assign({ section: "collect" }, values);
      HSF.statusMessage(parts === "display"
        ? "正在应用模拟量与显示配置…" : "正在应用采集配置…");
      var doc = await withTimeout(HSF.api.configSet(payload),
                                  parts === "display"
                                    ? "应用模拟量与显示配置"
                                    : "应用采集配置");
      if (!(doc && doc.ok)) {
        HSF.statusMessage(failText("应用失败：", (doc && doc.err) || "未知"));
        return;
      }
      populate(doc);
      if (parts === "display") {
        HSF.statusMessage("模拟量与显示配置已生效");
        return;
      }
      /* [智能执行器小节 2026-12-03 采集卡链] collect 节成功后**再发**
       * smart_valves 节（逐台启用 itemsEnabled + 逐台周期 itemPollMs，
       * 两个数组与 GET items 台位一一对位——行数与快照数一致才随发，
       * 错位宁可不发不写错台）。[快照门] 只在收到过 smart_valves 快照
       * （svConfigSeen）才发：没收到 = 老服务端 ⇒ 只发 collect 节
       * （兼容，不报错）；收到过但发送失败 ⇒ 明确报错，不许静默吞。 */
      var svApplied = false;
      if (svConfigSeen) {
        var svPl = svCollectPayloads();
        if (svPl) {
          var svPayload = Object.assign({ section: "smart_valves" }, svPl);
          var svDoc = await withTimeout(HSF.api.configSet(svPayload),
                                        "应用执行器配置");
          if (!(svDoc && svDoc.ok)) {
            HSF.statusMessage(failText("采集配置已生效，但执行器配置应用失败：",
              (svDoc && svDoc.err) || "未知"));
            return;
          }
          populate(svDoc);
          svApplied = true;
        }
      }
      HSF.statusMessage(svApplied
        ? "采集配置已生效（开关即时，周期下一拍；执行器逐台启用/周期已应用）"
        : "采集配置已生效（开关即时，周期下一拍）");
    }

    async function applyStorage() {
      if (!configGate()) return;
      var payload = {
        section: "storage",
        enabled: stEnable.cb.checked,
        path: String(stPath.value || "").trim(),
        sampleMs: clampInt(stSample, STORAGE.sampleDef,
                           STORAGE.sampleMin, STORAGE.sampleMax),
        maxMb: clampInt(stMax, STORAGE.maxDef, STORAGE.maxMin, STORAGE.maxMax),
        fullPolicy: stPolicy.value || "ring",
        keepFiles: clampInt(stKeep, STORAGE.keepDef, 1, 99),
        historyTrigger: stTrigger.value || "always",
      };
      HSF.statusMessage("正在应用数据存储配置…");
      var doc = await withTimeout(HSF.api.configSet(payload), "应用数据存储配置");
      if (doc && doc.ok) {
        populate(doc);
        HSF.statusMessage("数据存储配置已生效（含容量上限与满额策略）");
      } else {
        HSF.statusMessage(failText("应用失败：", (doc && doc.err) || "未知"));
      }
    }

    async function applyProtect(parts) {
      if (!configGate()) return;
      /* 界面用秒、协议用毫秒（与服务端/桌面客户端同口径）。 */
      var payload = {
        section: "protect",
        inletNoFlowTimeoutMs: clampInt(protectTimeout, 0, 0, 3600) * 1000,
        inletNoFlowStop: !!protectStop.cb.checked,
        /* [web 对齐桌面 2026-12-18] fmDebounceValue 认「立即上报」特殊文本
           （=0），直接 clampInt 会把文本啃成缺省 5s。 */
        flowmeterAlarmDebounceMs: fmDebounceValue() * 1000,
        /* [压差过大保护 2026-11-15] 界面 kPa、协议 MPa（÷1000）。 */
        pressHighEnabled: !!pressHighEnable.cb.checked,
        pressHighLimitMpa: clampInt(pressHighLimit, 0, 0, 10000) / 1000.0,
        pressHighStop: !!pressHighStop.cb.checked,
        /* [电机超温保护 2026-11-20] 阈值单位 ℃（与服务端/桌面客户端同）。
         * [web 对齐桌面 2026-12-18] clampFloat 保 1 位小数（框已定点收敛，
         * 服务端按浮点收）。 */
        motorOverTempEnabled: !!motorTempEnable.cb.checked,
        motorOverTempLimitC: clampFloat(motorTempLimit, 75, 0, 200),
        motorOverTempStop: !!motorTempStop.cb.checked,
        /* [电箱超温保护 2026-11-25] 温度来自温湿度变送器；阈值 ℃。 */
        boxOverTempEnabled: !!boxTempEnable.cb.checked,
        boxOverTempLimitC: clampFloat(boxTempLimit, 60, 0, 200),
        boxOverTempStop: !!boxTempStop.cb.checked,
        /* [压力1/2 过高保护 2026-11-25] 界面 kPa、协议 MPa（÷1000）。 */
        press1HighEnabled: !!press1HighEnable.cb.checked,
        press1HighLimitMpa: clampInt(press1HighLimit, 1000, 0, 10000) / 1000.0,
        press1HighStop: !!press1HighStop.cb.checked,
        press2HighEnabled: !!press2HighEnable.cb.checked,
        press2HighLimitMpa: clampInt(press2HighLimit, 1000, 0, 10000) / 1000.0,
        press2HighStop: !!press2HighStop.cb.checked,
      };
      /* [拆卡 2026-12-05] 水路卡只发空管/流量计去抖/压差/两路压力；
       * 温度与设备卡只发电机/电箱 + 执行器故障 + 掉线保护。protect 节
       * 支持部分键，两卡互不覆盖。 */
      var WATER_KEYS = {
        inletNoFlowTimeoutMs: true, inletNoFlowStop: true,
        flowmeterAlarmDebounceMs: true,
        pressHighEnabled: true, pressHighLimitMpa: true,
        pressHighStop: true,
        press1HighEnabled: true, press1HighLimitMpa: true,
        press1HighStop: true,
        press2HighEnabled: true, press2HighLimitMpa: true,
        press2HighStop: true,
      };
      if (parts === "water") {
        Object.keys(payload).forEach(function (k) {
          if (k !== "section" && !WATER_KEYS[k]) delete payload[k];
        });
        HSF.statusMessage("正在应用水路保护配置…");
        var wdoc = await withTimeout(HSF.api.configSet(payload),
                                     "应用水路保护配置");
        if (!(wdoc && wdoc.ok)) {
          HSF.statusMessage(failText("应用失败：",
                                     (wdoc && wdoc.err) || "未知"));
          return;
        }
        populate(wdoc);
        HSF.statusMessage("水路保护配置已生效");
        return;
      }
      Object.keys(payload).forEach(function (k) {
        if (WATER_KEYS[k]) delete payload[k];
      });
      HSF.statusMessage("正在应用温度与设备保护配置…");
      var doc = await withTimeout(HSF.api.configSet(payload),
                                  "应用温度与设备保护配置");
      if (!(doc && doc.ok)) {
        HSF.statusMessage(failText("应用失败：", (doc && doc.err) || "未知"));
        return;
      }
      populate(doc);
      /* [智能执行器小节 2026-12-03 重排后] protect 节成功后**再发**
       * smart_valves 节——**只带 faultStop**（逐台启用/逐台周期已搬采集
       * 配置卡，随 collect 节的应用链下发，见 applyCollect；两处各管各键
       * 不会互相覆盖——服务端逐键写）。[快照门] 只在收到过 smart_valves
       * 快照（svConfigSeen）才发：没收到 = 老服务端 ⇒ 只发 protect 节
       * （兼容，不报错）；收到过但发送失败 ⇒ 明确报错，不许静默吞。 */
      var svApplied = false;
      if (svConfigSeen) {
        var svPayload = {
          section: "smart_valves",
          faultStop: !!svFaultStop.cb.checked,
        };
        var svDoc = await withTimeout(HSF.api.configSet(svPayload),
                                      "应用执行器配置");
        if (!(svDoc && svDoc.ok)) {
          HSF.statusMessage(failText("温度与设备保护已生效，但执行器配置应用失败：",
            (svDoc && svDoc.err) || "未知"));
          return;
        }
        populate(svDoc);
        svApplied = true;
      }
      /* [设备掉线保护 2026-12-03] smart_valves 成功后再发 device_guard 节
       * （整节 12 设备 × stop/block；快照门 dgConfigSeen——GET 带过才发，
       * 老服务端兼容；失败同样明确报错不静默吞）。 */
      var dgApplied = false;
      if (dgConfigSeen) {
        var dgValues = {};
        DG_DEVICES.forEach(function (def) {
          var r = dgRows[def[0]] || {};
          dgValues[def[0]] = {
            stop: !!(r.stop && r.stop.checked),
            block: !!(r.block && r.block.checked),
          };
        });
        var dgDoc = await withTimeout(
          HSF.api.configSet(Object.assign({ section: "device_guard" },
                                         dgValues)),
          "应用掉线保护配置");
        if (!(dgDoc && dgDoc.ok)) {
          HSF.statusMessage(failText(
            "温度与设备保护已生效（执行器已应用），但掉线保护应用失败：",
            (dgDoc && dgDoc.err) || "未知"));
          return;
        }
        populate(dgDoc);
        dgApplied = true;
      }
      /* [状态行报全部结果] 三节各自的落地情况一句话说完。 */
      HSF.statusMessage(svApplied
        ? (dgApplied ? "温度与设备保护配置已生效（含执行器故障停机、掉线保护）"
                     : "温度与设备保护配置已生效（含执行器故障停机）")
        : (dgApplied ? "温度与设备保护配置已生效（含掉线保护）"
                     : "温度与设备保护配置已生效"));
    }

    async function applyCamera() {
      if (!configGate()) return;
      /* [口令留空 = 不改] 服务端不回显口令 ⇒ 空串解释为"不改"（两端同款，
         存一次不会把相机锁在门外）。 */
      var payload = {
        section: "camera",
        enabled: !!camEnabled.cb.checked,
        /* [防呆 2026-11-20 实锅] 框里内容形态与连接方式不符时用缓存值：
         * 含 '.' 的必是 IP，含 5 个 ':'/' - ' 分组的必是 MAC。这样即使
         * UI 状态错位也不会把 IP 当 MAC 发出去（服务端会拒）。 */
        ip: camResolve.value === "mac"
          ? camAddrIp : String(camAddr.value || "").trim(),
        port: clampInt(camPort, 554, 1, 65535),
        username: String(camUser.value || "").trim(),
        password: String(camPass.value || ""),
        stream: camStream.value,
        fps: clampInt(camFps, 2, 1, 30),
        width: clampInt(camWidth, 704, 128, 4096),
        quality: clampInt(camQuality, 80, 1, 100),
        /* [相机三键 2026-11-21] 传输/编码/本端解码——与桌面端同键同值。 */
        transport: camTransport.value,
        codec: camCodec.value,
        hwDecode: camHw.value,
        resolveMode: camResolve.value || "ip",
        mac: (function () {
          var txt = String(camAddr.value || "").trim();
          if (camResolve.value !== "mac") return camAddrMac;
          if (txt.indexOf(".") >= 0) return camAddrMac;   /* 框里是 IP */
          return txt;
        })(),
        reconnectEnabled: !!camReconnect.cb.checked,
        reconnectIntervalS: clampInt(camReconnectS, 5, 1, 3600),
      };
      HSF.statusMessage("正在应用相机配置…");
      var doc = await withTimeout(HSF.api.configSet(payload),
                                  "应用相机配置");
      if (doc && doc.ok) {
        populate(doc);
        HSF.statusMessage("相机配置已生效（服务端已重启采集）");
      } else {
        HSF.statusMessage(failText("应用失败：", (doc && doc.err) || "未知"));
      }
    }

    async function applyLogin() {
      if (!configGate()) return;
      var payload = {
        section: "login",
        loginAllowAnonymous: loginAnon.cb.checked,
        loginAllowConcurrent: loginConcur.cb.checked,
        loginMaxSessions: clampInt(loginMax, 8, 0, 256),
      };
      HSF.statusMessage("正在应用登录策略…");
      var doc = await withTimeout(HSF.api.configSet(payload), "应用登录策略");
      if (doc && doc.ok) {
        populate(doc);
        HSF.statusMessage("登录策略已生效（下次登录起）");
      } else {
        HSF.statusMessage(failText("应用失败：", (doc && doc.err) || "未知"));
      }
    }

    btnManual.addEventListener("click", function () { setMode(0); });
    btnAuto.addEventListener("click", function () { setMode(1); });
    btnAutoStart.addEventListener("click", function () { setAutoRunning(true); });
    btnAutoStop.addEventListener("click", function () { setAutoRunning(false); });
    btnAutoApply.addEventListener("click", applyAuto);
    btnCollectRefresh.addEventListener("click", function () { fetchConfig(false); });
    btnCollectApply.addEventListener("click", function () { applyCollect("table"); });
    btnAnalogRefresh.addEventListener("click", function () { fetchConfig(false); });
    btnAnalogApply.addEventListener("click", function () { applyCollect("display"); });
    btnStorageSave.addEventListener("click", applyStorage);
    btnWaterApply.addEventListener("click", function () { applyProtect("water"); });
    btnDeviceApply.addEventListener("click", function () { applyProtect("device"); });
    btnLoginSave.addEventListener("click", applyLogin);
    btnVfdRefresh.addEventListener("click", function () { fetchVfdParams(false); });
    btnVfdApply.addEventListener("click", applyVfdParams);
    btnDppRefresh.addEventListener("click", function () { fetchDppParams(false); });
    btnDppApply.addEventListener("click", applyDppParams);
    btnDppReset.addEventListener("click", resetDoseAmount);
    btnStatProdReset.addEventListener("click",
      function () { resetStatTotal("produce"); });
    btnStatCleanReset.addEventListener("click",
      function () { resetStatTotal("clean"); });
    /* [K24 参数 2026-12-13] 回读/逐项应用/校时/清累计（清累计二次确认）。 */
    btnDfpRefresh.addEventListener("click", function () { fetchDfpParams(false); });
    btnDfpApply.addEventListener("click", applyDfpParams);
    btnDfpSync.addEventListener("click", syncDfpTime);
    btnDfpClear.addEventListener("click", clearDfpTotal);

    /* ==================== 回显（局部应答只刷新自己那一节） ==================== */
    function populate(doc) {
      doc = doc || {};
      var collect = doc.collect;
      /* [禁用设备快照 2026-12-18] 应答带哪节才更新哪节（局部应答不冲）；
       * 快照先落、populateAuto/populateCycle 随后按它过滤「启动设备」
       * 可选清单（auto 在 5753 铺、cycle 在 populateAuto 里铺——都在
       * 本快照之后）。 */
      if (hasKeys(collect)) autoDisSnap.collect = collect;
      if (doc.smart_valves && Array.isArray(doc.smart_valves.items)) {
        autoDisSnap.svItems = doc.smart_valves.items;
      }
      /* [串口设置区 2026-12-07] 小节重建闸：collect 或 smart_valves 任一节
       * 到场才重建（小节回显要等主表行与逐台行都铺完）。局部应答（登录/
       * 存储等）不冲小节里未应用的修改。 */
      var needSerialSync = hasKeys(collect);
      if (hasKeys(collect)) {
        /* 逐台键缺省回落共同键 turbidityEnabled（旧服务端兼容，参考同款）。 */
        var tAll = collect.turbidityEnabled === undefined
          ? true : !!collect.turbidityEnabled;
        collectRows.forEach(function (row) {
          var def = (row[0] === "turbidity1Enabled" ||
                     row[0] === "turbidity2Enabled") ? tAll : true;
          row[1].checked = collect[row[0]] === undefined
            ? def : !!collect[row[0]];
          var poll = parseInt(collect[row[2]], 10);
          row[3].value = String(isNaN(poll) || poll <= 0 ? 200 : poll);
        });
        /* [采集连接参数 2026-12-04] 串口下拉候选 + 逐行回显；逐键判在
         * （老服务端缺键保持现值）并记 connSeen/unitSeen ⇒ 应用才随发。
         * [串口设置区 v2] 设备行串口候选 = 已添加的口 ∪ 该行当前生效口，
         * 不再列全部枚举口——候选由重建后的 refreshDevicePortChoices 统一
         * 铺，这里只回显当前值（selectOrAdd 保留 GET 的生效口，含不在枚举
         * 里的旧值）。
         * [串口设置区 2026-12-07] 波特率键不再回显进行内下拉（行内没有
         * 波特率控件了）——记 seen 并把值缓存进 collectBaudGet，供顶部
         * 「串口设置」小节回显与应用兜底。 */
        var serialPorts = Array.isArray(collect.serialPorts)
          ? collect.serialPorts.filter(function (p) { return !!p; })
          : null;
        if (serialPorts) serialPortsCache = serialPorts;
        collectRows.forEach(function (row) {
          var conn = row[5];
          if (!conn) return;
          if (conn[0] === "serial") {
            if (collect[conn[1]] !== undefined) {
              selectOrAdd(row[6], String(collect[conn[1]]));
              connSeen[conn[1]] = true;
            }
            if (collect[conn[2]] !== undefined) {
              connSeen[conn[2]] = true;
              collectBaudGet[conn[2]] = collect[conn[2]];
            }
            if (conn[3] && collect[conn[3]] !== undefined) {
              row[8].value = String(collect[conn[3]]);
              unitSeen[conn[3]] = true;
            }
          } else {
            if (collect[conn[1]] !== undefined) {
              row[6].value = String(collect[conn[1]]);
              connSeen[conn[1]] = true;
            }
            if (collect[conn[2]] !== undefined) {
              row[7].value = String(collect[conn[2]]);
              connSeen[conn[2]] = true;
            }
          }
        });
        /* [加药两行 2026-12-03] 逐键判在 + 独立范围回显：应答带键才铺
         * （老服务端缺键保持控件现值）；出现过任一键 ⇒ dosingSeen=true
         * ⇒ 后续应用随 collect 下发四键。 */
        if (collect.dosingFlowEnabled !== undefined ||
            collect.dosingFlowPollMs !== undefined ||
            collect.dosingValveEnabled !== undefined ||
            collect.dosingValvePollMs !== undefined ||
            /* [计量泵 2026-12-12] 同门：缺键 = 老服务端 ⇒ 不随发。 */
            collect.dosingPumpEnabled !== undefined ||
            collect.dosingPumpPollMs !== undefined) {
          dosingSeen = true;
        }
        [collectRowByName("dosingFlowEnabled"),
         collectRowByName("dosingValveEnabled"),
         collectRowByName("dosingPumpEnabled")].forEach(function (row) {
          if (!row) return;
          var en = collect[row[0]];
          if (en !== undefined) row[1].checked = !!en;
        });
        [collectRowByName("dosingFlowPollMs"),
         collectRowByName("dosingValvePollMs"),
         collectRowByName("dosingPumpPollMs")].forEach(function (row) {
          if (!row) return;
          var ms = collect[row[2]];
          if (ms === undefined) return;
          var v = parseInt(ms, 10);
          if (isNaN(v) || v <= 0) v = DOSING_POLL.def;
          row[3].value = String(Math.max(DOSING_POLL.min,
            Math.min(DOSING_POLL.max, v)));
        });
        /* [滤速面积 2026-11-25] 应答带键才铺（老服务端缺键保持现值）。 */
        if (collect.filterAreaM2 !== undefined) {
          filterArea.value = Number(
            Math.max(0, Math.min(10000,
              parseFloat(collect.filterAreaM2) || 0))).toFixed(3);
        }
        /* [模拟量通道与量程 2026-11-20] 缺键（老服务端）⇒ 保持缺省。 */
        /* [压差来源 2026-11-30] 应答带键才铺；非法值（下拉里没有的）
         * 赋值后 selectedIndex<0，回落缺省 analog（不把野值当有效）。 */
        if (collect.pressSource !== undefined && collect.pressSource !== null) {
          pressSource.value = String(collect.pressSource);
          if (pressSource.selectedIndex < 0) pressSource.value = "analog";
        }
        /* [通道下拉重建 2026-11-20] 条目数随 GET 的 analogChannels 刷新
         * （缺键回落 8 路），再回显选中值。 */
        if (collect.analogChannels !== undefined) {
          anChannels = Math.max(1, parseInt(collect.analogChannels, 10) || 8);
          fillChannelSelect(anPressCh,
            collect.pressChannel === undefined
              ? undefined : parseInt(collect.pressChannel, 10) || 0);
          fillChannelSelect(anTempCh,
            collect.tempChannel === undefined
              ? undefined : channelOr(collect.tempChannel, 1));
          /* [统一通道下拉 2026-11-23] 四路通道同一构造：条目数一律随
           * analogChannels，压力1/压力2 不再单独夹到 0~7。 */
          fillChannelSelect(anPress1Ch,
            collect.press1Channel === undefined
              ? undefined
              : parseInt(collect.press1Channel, 10) || 0);
          fillChannelSelect(anPress2Ch,
            collect.press2Channel === undefined
              ? undefined
              : parseInt(collect.press2Channel, 10) || 0);
          refreshChannelExclusivity();
        }
        if (collect.pressChannel !== undefined)
          anPressCh.value = String(parseInt(collect.pressChannel, 10) || 0);
        if (collect.pressLowMpa !== undefined)
          anPressLow.value = String(parseFloat(collect.pressLowMpa) || 0);
        if (collect.pressHighMpa !== undefined)
          anPressHigh.value = String(parseFloat(collect.pressHighMpa) || 1);
        if (collect.tempChannel !== undefined)
          anTempCh.value = String(channelOr(collect.tempChannel, 1));
        if (collect.tempLowC !== undefined)
          anTempLow.value = (parseFloat(collect.tempLowC) || 0).toFixed(1);
        if (collect.tempHighC !== undefined)
          anTempHigh.value = (parseFloat(collect.tempHighC) || 100).toFixed(1);
        if (collect.pressBelow4Valid !== undefined)
          anPressBelow4Row.cb.checked = !!collect.pressBelow4Valid;
        if (collect.tempBelow4Valid !== undefined)
          anTempBelow4Row.cb.checked = !!collect.tempBelow4Valid;
        /* [压力1/压力2 2026-11-23] 缺键（老服务端）⇒ 保持缺省；键存在才铺
         * （项目纪律：局部应答不冲别的节，也绝不把"没收到"当成"已关闭"）。 */
        if (collect.press1Channel !== undefined)
          anPress1Ch.value = String(parseInt(collect.press1Channel, 10) || 0);
        if (collect.press1LowMpa !== undefined)
          anPress1Low.value = String(parseFloat(collect.press1LowMpa) || 0);
        if (collect.press1HighMpa !== undefined)
          anPress1High.value = String(parseFloat(collect.press1HighMpa) || 1);
        if (collect.press1Below4Valid !== undefined)
          anPress1Below4Row.cb.checked = !!collect.press1Below4Valid;
        if (collect.press2Channel !== undefined)
          anPress2Ch.value = String(parseInt(collect.press2Channel, 10) || 0);
        if (collect.press2LowMpa !== undefined)
          anPress2Low.value = String(parseFloat(collect.press2LowMpa) || 0);
        if (collect.press2HighMpa !== undefined)
          anPress2High.value = String(parseFloat(collect.press2HighMpa) || 1);
        if (collect.press2Below4Valid !== undefined)
          anPress2Below4Row.cb.checked = !!collect.press2Below4Valid;
        /* [显示渐变范围 2026-11-24] 逐键判在：老服务端没有这些键 ⇒
         * 保持控件当前值（不把已配范围冲回缺省）。只要出现过任一键，
         * 后续应用就随 collect 一起下发。 */
        if (collect.turbidity1RangeMin !== undefined ||
            collect.turbidity2RangeMin !== undefined ||
            collect.temphumTempLowC !== undefined ||
            collect.vfdSpeedRangeMin !== undefined ||
            collect.vfdMotorTempRangeMin !== undefined ||
            collect.turbTempRangeMin !== undefined ||
            collect.turbidity1GradientEnabled !== undefined ||
            collect.vfdSpeedGradientEnabled !== undefined) {
          displayRangeSeen = true;
        }
        if (collect.turbidity1RangeMin !== undefined)
          turb1Range.lo.value = String(parseFloat(collect.turbidity1RangeMin));
        if (collect.turbidity1RangeMax !== undefined)
          turb1Range.hi.value = String(parseFloat(collect.turbidity1RangeMax));
        if (collect.turbidity2RangeMin !== undefined)
          turb2Range.lo.value = String(parseFloat(collect.turbidity2RangeMin));
        if (collect.turbidity2RangeMax !== undefined)
          turb2Range.hi.value = String(parseFloat(collect.turbidity2RangeMax));
        if (collect.temphumTempLowC !== undefined)
          thTempRange.lo.value = String(parseFloat(collect.temphumTempLowC));
        if (collect.temphumTempHighC !== undefined)
          thTempRange.hi.value = String(parseFloat(collect.temphumTempHighC));
        if (collect.vfdSpeedRangeMin !== undefined)
          vfdSpeedRange.lo.value = String(parseFloat(collect.vfdSpeedRangeMin));
        if (collect.vfdSpeedRangeMax !== undefined)
          vfdSpeedRange.hi.value = String(parseFloat(collect.vfdSpeedRangeMax));
        if (collect.vfdMotorTempRangeMin !== undefined)
          vfdMtempRange.lo.value =
            String(parseFloat(collect.vfdMotorTempRangeMin));
        if (collect.vfdMotorTempRangeMax !== undefined)
          vfdMtempRange.hi.value =
            String(parseFloat(collect.vfdMotorTempRangeMax));
        if (collect.turbTempRangeMin !== undefined)
          turbTempRange.lo.value = String(parseFloat(collect.turbTempRangeMin));
        if (collect.turbTempRangeMax !== undefined)
          turbTempRange.hi.value = String(parseFloat(collect.turbTempRangeMax));
        /* [渐变逐项开关] 逐键判在；缺键保持勾选（老服务端）。 */
        if (collect.turbidity1GradientEnabled !== undefined)
          turb1Range.cb.checked = !!collect.turbidity1GradientEnabled;
        if (collect.turbidity2GradientEnabled !== undefined)
          turb2Range.cb.checked = !!collect.turbidity2GradientEnabled;
        if (collect.temphumTempGradientEnabled !== undefined)
          thTempRange.cb.checked = !!collect.temphumTempGradientEnabled;
        if (collect.vfdSpeedGradientEnabled !== undefined)
          vfdSpeedRange.cb.checked = !!collect.vfdSpeedGradientEnabled;
        if (collect.vfdMotorTempGradientEnabled !== undefined)
          vfdMtempRange.cb.checked = !!collect.vfdMotorTempGradientEnabled;
        [pressGrad, press1Grad, press2Grad].forEach(function (g) {
          if (collect[g.key] !== undefined) g.cb.checked = !!collect[g.key];
        });
        /* 回显终态再算一次互斥（逐键赋值期间可能已多次触发，这里兜底）。 */
        refreshChannelExclusivity();
      }
      var storage = doc.storage;
      if (hasKeys(storage)) {
        stEnable.cb.checked = storage.enabled === undefined
          ? true : !!storage.enabled;
        stPath.value = String(storage.path || "");
        var sample = parseInt(storage.sampleMs, 10);
        stSample.value = String(isNaN(sample) || sample <= 0
                                ? STORAGE.sampleDef : sample);
        var maxMb = parseInt(storage.maxMb, 10);
        stMax.value = String(isNaN(maxMb) ? 0 : maxMb);
        stPolicy.value = String(storage.fullPolicy || "ring");
        var keep = parseInt(storage.keepFiles, 10);
        stKeep.value = String(isNaN(keep) || keep <= 0 ? STORAGE.keepDef : keep);
        var trig = String(storage.historyTrigger || "always");
        stTrigger.value = (trig === "auto") ? "auto" : "always";
        syncPolicyUi();
        syncMaxHint();
      }
      /* 谁给的字段谁负责：只在应答确实带存储侧键时刷新这两行。 */
      if ("storageDbPath" in doc || "storageStats" in doc) {
        var dbPath = String(doc.storageDbPath || "");
        setText(dbPathLabel,
          "当前库文件：" + (dbPath || "未启用（落盘关闭）"));
        populateUsage(doc.storageStats || {});
      }
      var login = doc.login;
      if (hasKeys(login)) {
        loginAnon.cb.checked = !!login.loginAllowAnonymous;
        loginConcur.cb.checked = !!login.loginAllowConcurrent;
        var maxS = parseInt(login.loginMaxSessions, 10);
        loginMax.value = String(isNaN(maxS) ? 8 : maxS);
      }
      var auto = doc.auto;
      if (hasKeys(auto)) populateAuto(auto);
      /* [运行保护 2026-11-15] 只在应答确实带 protect 节时铺（局部应答不带
       * ⇒ 不得把保护卡冲回缺省，那等于悄悄改了保护动作）。 */
      if (hasKeys(doc.protect)) {
        protectTimeout.value = clampInt(doc.protect.inletNoFlowTimeoutMs,
                                        0, 0, 3600000) / 1000;
        protectStop.cb.checked = !!doc.protect.inletNoFlowStop;
        /* [流量计报警位去抖 2026-11-30] 缺键（老服务端）⇒ 保持缺省 5s。
         * [web 对齐桌面 2026-12-18] 0 → 框内特殊文本「立即上报」。 */
        if (doc.protect.flowmeterAlarmDebounceMs != null) {
          protectFmDebounce.value = String(
            clampInt(doc.protect.flowmeterAlarmDebounceMs, 5000, 0, 600000)
            / 1000);
          syncFmDebounceSpecial();
        }
        /* [压差过大保护 2026-11-15] 缺键（老服务端）⇒ 保持缺省不启用。 */
        pressHighEnable.cb.checked = !!doc.protect.pressHighEnabled;
        /* [协议是 MPa、界面是 kPa] ×1000 换算；clampInt 吃的是**输入控件**
         * （这里传的是数值）⇒ 用 parseFloat 自己夹。 */
        pressHighLimit.value = Math.round(
          Math.max(0, Math.min(10,
            parseFloat(doc.protect.pressHighLimitMpa) || 0)) * 1000);
        pressHighStop.cb.checked = !!doc.protect.pressHighStop;
        /* [电机超温保护 2026-11-20] 缺键（老服务端）⇒ 保持缺省不启用。
         * [web 对齐桌面 2026-12-18] 框是 1 位定点 ⇒ 回显 toFixed(1)。 */
        motorTempEnable.cb.checked = !!doc.protect.motorOverTempEnabled;
        motorTempLimit.value = (
          Math.max(0, Math.min(200,
            parseFloat(doc.protect.motorOverTempLimitC) || 0))).toFixed(1);
        motorTempStop.cb.checked = doc.protect.motorOverTempStop === undefined
          ? true : !!doc.protect.motorOverTempStop;
        /* [电箱超温保护 2026-11-25] 缺键（老服务端）⇒ 保持缺省不启用。 */
        boxTempEnable.cb.checked = !!doc.protect.boxOverTempEnabled;
        boxTempLimit.value = (
          Math.max(0, Math.min(200,
            parseFloat(doc.protect.boxOverTempLimitC) || 0))).toFixed(1);
        boxTempStop.cb.checked = doc.protect.boxOverTempStop === undefined
          ? true : !!doc.protect.boxOverTempStop;
        /* [压力1/2 过高保护 2026-11-25] 缺键（老服务端）⇒ 保持缺省不启用。 */
        press1HighEnable.cb.checked = !!doc.protect.press1HighEnabled;
        press1HighLimit.value = String(Math.round(
          Math.max(0, Math.min(10000,
            (parseFloat(doc.protect.press1HighLimitMpa) || 0) * 1000))));
        press1HighStop.cb.checked = doc.protect.press1HighStop === undefined
          ? true : !!doc.protect.press1HighStop;
        press2HighEnable.cb.checked = !!doc.protect.press2HighEnabled;
        press2HighLimit.value = String(Math.round(
          Math.max(0, Math.min(10000,
            (parseFloat(doc.protect.press2HighLimitMpa) || 0) * 1000))));
        press2HighStop.cb.checked = doc.protect.press2HighStop === undefined
          ? true : !!doc.protect.press2HighStop;
      }
      /* [smart_valves 节 2026-12-03 重排后] 只在应答确实带该节时铺（局部
       * 应答不带 ⇒ faultStop 复选框与采集卡逐台行不被冲动——「应答里没有
       * 的字段不要当成已关闭」）。收到过一次即 svConfigSeen=true ⇒
       * 采集卡/运行保护两处的「应用」才会各自捎带发本节。 */
      if (hasKeys(doc.smart_valves)) {
        svConfigSeen = true;
        /* 缺 faultStop（老服务端）⇒ 只铺 items 行，不动复选框。 */
        if (doc.smart_valves.faultStop !== undefined)
          svFaultStop.cb.checked = !!doc.smart_valves.faultStop;
        /* [逐台启用/周期回显 2026-12-03] items 是数组才重铺采集卡逐台行
         * （缺键/非数组 ⇒ 保留现有行——老服务端没有 enabled/pollMs 回显，
         * 别把行清掉；行内回显：勾选 ⇄ items[i].enabled、周期 ⇄
         * items[i].pollMs，缺键不误改对应格）。 */
        if (Array.isArray(doc.smart_valves.items)) {
          renderSvCollectRows(doc.smart_valves.items,
                              doc.smart_valves.itemSerialPorts,
                              doc.smart_valves.itemBaudrates,
                              doc.smart_valves.itemUnits);
          /* [逐台连接参数/站号 2026-12-04] 数组带过才置 seen（老服务端没有）。 */
          if (Array.isArray(doc.smart_valves.itemSerialPorts) ||
              Array.isArray(doc.smart_valves.itemBaudrates) ||
              Array.isArray(doc.smart_valves.itemUnits)) {
            svConnSeen = true;
          }
          svCollectRows.forEach(function (row, i) {
            var it = doc.smart_valves.items[i];
            if (!it || typeof it !== "object") return;
            if (it.enabled !== undefined) row.cb.checked = !!it.enabled;
            if (it.pollMs !== undefined) {
              var ms = parseInt(it.pollMs, 10);
              row.spin.value = String(isNaN(ms)
                ? SV_POLL_DEF
                : Math.max(SV_POLL.min, Math.min(SV_POLL.max, ms)));
            }
          });
          /* [串口设置区 2026-12-07] 逐台行的串口回显也进小节取值口径。 */
          needSerialSync = true;
        }
      }
      /* [串口设置区 v2] 必须等主表行（collect 节回显）与逐台行（smart_valves
       * 节）都铺完再重建——初始行 = 设备行实际引用的口，每口波特率取该口
       * 第一台设备现值。放在两节之后 ⇒ collect 单独到场（局部 SET 应答）
       * 也重建，sv 单独到场也重建。
       * [保存后不保留] 服务端 GET 快照重铺 = 未被引用的手动口不产生键 ⇒
       * 一律清掉（rebuildSerialSection 里按 used 过滤），不把 UI 临时口
       * 当成持久配置。 */
      if (needSerialSync) {
        manualSerialPorts = [];
        manualSerialBauds = {};
        rebuildSerialSection();
      }
      /* [device_guard 节 2026-12-03] 只在应答确实带该节时铺（局部应答/
       * 老服务端不带 ⇒ 不动复选框——「应答里没有的字段不要当成已关闭」）。
       * 收到过一次即 dgConfigSeen=true ⇒ 「应用运行保护」才会捎带发本节。
       * 设备键缺或非对象 ⇒ 只铺在场的（整节字典 12 键，允许局部扩展）。 */
      if (hasKeys(doc.device_guard)) {
        dgConfigSeen = true;
        DG_DEVICES.forEach(function (def) {
          var sec = doc.device_guard[def[0]];
          if (!sec || typeof sec !== "object") return;
          var r = dgRows[def[0]];
          if (!r) return;
          if (sec[DG_STOP_KEY] !== undefined)
            r.stop.checked = !!sec[DG_STOP_KEY];
          if (sec[DG_BLOCK_KEY] !== undefined)
            r.block.checked = !!sec[DG_BLOCK_KEY];
        });
      }
      /* [camera 节 2026-11-19] 局部应答不带 camera ⇒ 不动控件（与 protect
         同一纪律：「应答里没有的字段不要当成已关闭」）。 */
      if (hasKeys(doc.camera)) {
        camEnabled.cb.checked = !!doc.camera.enabled;
        /* [顺序 2026-11-20 实锅] **必须先定连接方式再装地址框**：原来
         * syncCamAddr() 写在 resolveMode 赋值之前 ⇒ 装框时下拉还是旧值
         * （按 IP）⇒ 选「按 MAC」模式下框里仍是 IP，点应用就报
         * 「相机 MAC 格式不对：'192.168.1.181'」（板端实测）。 */
        if (doc.camera.resolveMode)
          camResolve.value = String(doc.camera.resolveMode);
        if (doc.camera.ip !== undefined)
          camAddrIp = String(doc.camera.ip || "");
        if (doc.camera.mac !== undefined)
          camAddrMac = String(doc.camera.mac || "");
        syncCamAddr();
        camPort.value = parseInt(doc.camera.port, 10) || 554;
        if (doc.camera.username) camUser.value = String(doc.camera.username);
        /* [口令不回显] 服务端只回 hasPassword ⇒ 口令框保持空（留空=不改）。 */
        if (doc.camera.stream) camStream.value = String(doc.camera.stream);
        if (doc.camera.fps) camFps.value = String(doc.camera.fps);
        camWidth.value = parseInt(doc.camera.width, 10) || 704;
        camQuality.value = parseInt(doc.camera.quality, 10) || 80;
        /* [相机三键回显 2026-11-21] 缺键（老服务端）⇒ 保持缺省
         * （stream/h264/auto，与 selectEl 首项一致），不误改已选值。 */
        if (doc.camera.transport) camTransport.value = String(doc.camera.transport);
        if (doc.camera.codec) camCodec.value = String(doc.camera.codec);
        if (doc.camera.hwDecode) camHw.value = String(doc.camera.hwDecode);
        /* [MAC 连接 + 断线重连回显] 连接方式与地址框已在上面那组做过
         * （顺序有讲究）；这里只补开关与间隔。 */
        camReconnect.cb.checked = doc.camera.reconnectEnabled === undefined
          ? true : !!doc.camera.reconnectEnabled;
        camReconnectS.value = String(parseInt(doc.camera.reconnectIntervalS,
                                              10) || 5);
        /* [在线状态回显] 让操作员一眼看出「配了但相机没出画面」。
         * [ES 模式口径 2026-11-19] stream 模式的 frames 是 **NAL 计数**，
         * 文案说「帧」就是撒谎 ⇒ 按 actualTransport 区分单位（与桌面
         * 客户端相机卡同款）。 */
        var resolvedTxt = "";
        if (camResolve.value === "mac") {
          resolvedTxt = "· MAC " + (camAddrMac || "未填")
            + " → " + (String(doc.camera.resolvedIp || "") || "未解析");
        }
        setText(camState, doc.camera.online
          ? ("相机：画面接收中（已收 " + (doc.camera.frames || 0)
             + (doc.camera.actualTransport === "stream" ? " NAL" : " 帧")
             + (doc.camera.actualCodec
                ? ("· " + String(doc.camera.actualCodec).toUpperCase()
                   .replace("H2", "H.2")) : "")
             + "）" + resolvedTxt)
          : ("相机：未出画面" +
             (doc.camera.error ? ("（" + doc.camera.error + "）") : "")
             + resolvedTxt));
      }
    }

    function populateAuto(auto) {
      var modes = auto.modes || {};
      /* [2026-11-25] 最高转速：应答带键才铺（老服务端缺键 ⇒ 保持现值）。 */
      if (auto.stirMaxRpm !== undefined && stirMax) {
        stirMax.value = String(clampIntValue(
          auto.stirMaxRpm, STIRMAX.def, STIRMAX.min, STIRMAX.max));
        applyStirMax();
      }
      /* [服务端认识的模式集合 2026-11-18] 回显的键 = 它认识的模式。 */
      if (modes && typeof modes === "object") {
        serverKnownModes = Object.keys(modes);
      }
      var idToIdx = {};
      devicesList.forEach(function (d, i) { idToIdx[d.id] = i; });
      /* [禁用设备过滤 2026-12-18] 禁用集合非空时逐块 setItems 重建条目：
       * 可见 = 未禁用设备，配置里已勾选的禁用设备追加为置灰锁定占位
       * （载荷不丢）；空集合（没快照/全启用）走旧口径 setCheckedIndexes
       * ——条目集合不变，"下标 ↔ 全表"映射不受影响。 */
      var autoDis = autoDisabledDevices();
      modeBlocks.forEach(function (blk) {
        var m = modes[blk.id] || {};
        /* 未知设备 id 静默丢弃（服务端将来增删清单不撑爆多选）。 */
        var wantIds = (m.devices || []).filter(function (d) {
          return idToIdx[d] !== undefined;
        });
        if (autoDis.length) {
          var plan = deviceComboPlan(wantIds);
          blk.devCombo.setItems(plan.labels, {
            values: plan.values,
            checked: plan.checked,
            locked: plan.locked,
          });
          blk.devFiltered = true;
        } else {
          /* [禁用集合由非空变空 ⇒ 重建回全列表] "重新启用设备后自然回到
           * 可选列表"——条目集合此前被过滤过就必须先还原再铺勾选。 */
          if (blk.devFiltered) {
            blk.devCombo.setItems(devicesList.map(function (d) {
              return d.name;
            }), { values: devicesList.map(function (d) { return d.id; }) });
            blk.devFiltered = false;
          }
          blk.devCombo.setCheckedIndexes(wantIds.map(function (d) {
            return idToIdx[d];
          }));
        }
        var rpm = parseInt(m.stirRpm, 10);
        blk.rpm.value = String(isNaN(rpm) ? RPM.def
          : Math.max(RPM.min, Math.min(RPM.max, rpm)));
        /* [2026-11-25] 加速度回显：缺键（老服务端）⇒ 0=跟随变频器。 */
        var accel = parseInt(m.stirAccelRpmS, 10);
        blk.accel.value = String(isNaN(accel) ? ACCEL.def
          : Math.max(ACCEL.min, Math.min(ACCEL.max, accel)));
        if (blk.syncAccel) blk.syncAccel();
        blk.reverse.value = m.stirReverse ? "1" : "0";
        blk.rstStop.checked = m.resetValvesOnStop === undefined
          ? true : !!m.resetValvesOnStop;
        blk.rstEstop.checked = m.resetValvesOnEstop === undefined
          ? false : !!m.resetValvesOnEstop;
        /* [调节阀 2026-12-05] 逐阀回显（缺键保持现值）。 */
        var vcDoc = m.valveControl;
        if (vcDoc && typeof vcDoc === "object") {
          ["inletValve", "dosingValve"].forEach(function (rid) {
            var w = blk.vc[rid];
            var sub = vcDoc[rid];
            if (!w || !sub || typeof sub !== "object") return;
            if (sub.mode === "flow" || sub.mode === "fixed") {
              w.mode.value = sub.mode;
            }
            /* [PID 全局化 2026-12-09] kp/ki/kd 不再回显到模式块
               （全局 valvePid 的回显见下方独立块）。 */
            [["openPct", w.open, 1], ["flowSet", w.flow, 2]]
              .forEach(function (pair) {
                var v = parseFloat(sub[pair[0]]);
                if (!isNaN(v)) pair[1].value = v.toFixed(pair[2]);
              });
            if (w.sync) w.sync();     /* 按回显的控制方式重排控件显示 */
          });
        }

        blk.rpm.dispatchEvent(new Event("input"));
      });
      /* [PID 全局化 2026-12-09] 全局 PID 回显：应答带 valvePid 才铺
         （缺键=老服务端 ⇒ 保持现值，不误改，与 cycle/lights 同款条件键
         口径）；逐键宽松取，坏值不动框。 */
      if (globalPidEd && auto.valvePid
          && typeof auto.valvePid === "object") {
        ["inletValve", "dosingValve"].forEach(function (rid) {
          var w = globalPidEd.pid[rid];
          var sub = auto.valvePid[rid];
          if (!w || !sub || typeof sub !== "object") return;
          [["kp", w.kp, 2], ["ki", w.ki, 2], ["kd", w.kd, 2]]
            .forEach(function (pair) {
              var v = parseFloat(sub[pair[0]]);
              if (!isNaN(v)) pair[1].value = v.toFixed(pair[2]);
            });
        });
      }
      /* [流量闭环自学习 2026-12-10] 应答带 valveLearn 才铺跃迁阈值（缺键
         保持现值，A4 纪律）；tables 不铺控件，只把样本数写进提示
         （让现场看得出表在长）。 */
      if (globalPidEd && auto.valveLearn
          && typeof auto.valveLearn === "object") {
        var jv = auto.valveLearn.jumpFlow;
        if (jv && typeof jv === "object" && globalPidEd.jumps) {
          ["inletValve", "dosingValve"].forEach(function (rid) {
            var w = globalPidEd.jumps[rid];
            var v = parseFloat(jv[rid]);
            if (w && !isNaN(v)) {
              w.value = Math.max(0.1, Math.min(100, v)).toFixed(2);
            }
          });
        } else if (jv != null && globalPidEd.jumps) {
          /* 老服务端的标量形状：两台同值，不清空控件 */
          var sv = parseFloat(jv);
          if (!isNaN(sv)) {
            sv = Math.max(0.1, Math.min(100, sv));
            ["inletValve", "dosingValve"].forEach(function (rid) {
              var w = globalPidEd.jumps[rid];
              if (w) w.value = sv.toFixed(2);
            });
          }
        }
        var tabs = auto.valveLearn.tables;
        if (tabs && typeof tabs === "object" && globalPidEd.learnHint) {
          var nIn = Array.isArray(tabs.inletValve) ? tabs.inletValve.length : 0;
          var nDo = Array.isArray(tabs.dosingValve)
            ? tabs.dosingValve.length : 0;
          setText(globalPidEd.learnHint,
                  "已学样本：进水调节阀 " + nIn + " 点 / 加药调节阀 " +
                  nDo + " 点");
        }
      }
      /* cycle 子节只在应答带它时铺（老服务端没有 ⇒ 保持缺省，不误改）。
         [实例化契约 2026-11-26] populateCycle 吃 instances（可编辑）；
         缺 instances 时用旧键派生视图合成只读显示（见 populateCycle）。 */
      var c = auto.cycle;
      /* [按钮灯闪烁 2026-11-24] 只在应答带 lights 时铺（缺键=老服务端
         ⇒ 保持控件缺省，不静默改用户的灯参数）。值是**数字**（不是控件）
         ⇒ 必须走 clampIntValue；clampInt 读 .value 会恒回缺省。 */
      if (auto.lights && typeof auto.lights === "object"
          && !Array.isArray(auto.lights)) {
        BLINK_LIGHTS.forEach(function (row) {
          var lc = autoLights[row[0]];
          if (!lc) return;
          lc.on.value = String(clampIntValue(auto.lights[row[2]], BLINK.onDef,
                                             BLINK.min, BLINK.max));
          lc.off.value = String(clampIntValue(auto.lights[row[3]], BLINK.offDef,
                                              BLINK.min, BLINK.max));
        });
      }
      if (hasKeys(c)) populateCycle(c);
    }

    function populateUsage(stats) {
      if (!stats) {
        usageFill.style.width = "0";
        usageLabel.classList.remove("paused");
        setText(usageLabel, "用量：--");
        return;
      }
      var usedMb = Number(stats.usedMb) || 0;
      var maxMb = parseInt(stats.maxMb, 10) || 0;
      var rows = parseInt(stats.rows, 10) || 0;
      var segs = parseInt(stats.segments, 10) || 0;
      var dropped = parseInt(stats.droppedRows, 10) || 0;
      var parts = ["已用 " + usedMb.toFixed(2) + " MB"];
      var pct = 0;
      if (maxMb > 0) {
        parts.push("上限 " + maxMb + " MB");
        pct = Math.max(0, Math.min(100, usedMb / maxMb * 100));
        parts.push(Math.round(pct) + "%");
      } else {
        parts.push("上限不限");
      }
      parts.push("行数 " + rows);
      var policy = String(stats.policy || "");
      STORAGE_POLICIES.forEach(function (p) {
        if (p[0] === policy) parts.push("策略 " + p[1].split("（")[0]);
      });
      if (segs) parts.push("分段 " + segs);
      if (dropped) parts.push("已循环丢弃 " + dropped + " 行");
      usageFill.style.width = (maxMb > 0 ? pct : 0) + "%";
      var text = "用量：" + parts.join(" · ");
      if (stats.paused) {
        text += "\n[已停写] " + (stats.pauseReason || "");
        usageLabel.classList.add("paused");
      } else {
        usageLabel.classList.remove("paused");
      }
      setText(usageLabel, text);
    }

    /* ==================== 变频器参数（0x011B） ==================== */
    /** 按应答重建参数表（应答带哪几条铺哪几条；value 一律取服务端回读值）。
     * 可写项（writable!==false 且换算 scale 已知）给「写入值」输入框，
     * 预填回读工程值；只读项第三列标「只读」。 */
    function populateVfdParams(params) {
      HSF.replaceChildren(vfdGrid);
      vfdInputs.length = 0;
      vfdGrid.appendChild(HSF.el("span.cfg-head", { text: "参数" }));
      vfdGrid.appendChild(HSF.el("span.cfg-head", { text: "当前值（回读）" }));
      vfdGrid.appendChild(HSF.el("span.cfg-head", { text: "写入值" }));
      (Array.isArray(params) ? params : []).forEach(function (p) {
        if (!p || typeof p !== "object") return;
        var addr = Number(p.addr);
        var scale = paramScale(addr, p.raw, p.value);
        var digits = paramDigits(scale || 1);
        var unit = String(p.unit || "");
        /* [枚举型参数 2026-11-18 用户要求] 服务端带 options ⇒ 该行用
         * **下拉框**（显示中文类型名，value = 原始码），不再填裸数字。
         * 选项**以服务端为准**（服务端是单一事实源）；本地表只兜底。 */
        var opts = (Array.isArray(p.options) && p.options.length)
          ? p.options
          : (VFD_PARAM_OPTIONS[addr] || []);
        var isEnum = opts.length > 0;
        vfdGrid.appendChild(HSF.el("span", {
          text: String(p.code || "") + " " + String(p.label || "") }));
        if (isEnum) {
          /* 回读列显示**中文名**（服务端 valueText = 按回读值取的名）；
           * 服务端没给名字 ⇒ 回落原始码（**不编**）。 */
          var rawNow = Number(p.raw);
          var txt = String(p.valueText || "");
          if (!txt && isFinite(rawNow)) {
            opts.forEach(function (o) {
              if (o && Number(o.value) === rawNow) txt = String(o.label || "");
            });
          }
          vfdGrid.appendChild(HSF.el("span", {
            text: txt || (isFinite(rawNow) ? String(rawNow) : "--") }));
        } else {
          vfdGrid.appendChild(HSF.el("span", {
            text: fmtParamValue(p.value, digits) + (unit ? " " + unit : "") }));
        }
        if (p.writable === false || !isFinite(addr) || addr < 0) {
          vfdGrid.appendChild(caption("只读"));
          return;
        }
        if (isEnum) {
          /* [不进微调框壳 2026-11-18 用户指出] 数值框那列套着 .spin-unit
           *（壳画边框 + ▲▼ 微调箭头）⇒ 下拉若也套进去就变成"下拉嵌在微调
           * 框里"（两层框 + 一对多余的上下箭头）。⇒ 枚举行直接放
           * `<select class="input">`，与页面其它下拉（如运行模式）同款；
           * 也不加 .num-wide（那个类写死 10rem ⇒ 裁字）。 */
          var sel = HSF.el("select.input", null);
          opts.forEach(function (o) {
            if (!o) return;
            var ov = Number(o.value);
            sel.appendChild(HSF.el("option", {
              value: String(ov), text: String(o.label || ov) }));
          });
          /* 选中项 = **回读值**（不是第一项）⇒ 用户看到的起点就是
           * 驱动器里的真实值。 */
          var rawSel = Number(p.raw);
          if (isFinite(rawSel)) {
            for (var oi = 0; oi < sel.options.length; oi++) {
              if (Number(sel.options[oi].value) === rawSel) {
                sel.selectedIndex = oi;
                break;
              }
            }
          }
          sel.dataset.addr = String(addr);
          sel.dataset.code = String(p.code || ("0x" + addr.toString(16)));
          sel.dataset.scale = "1";     /* 下拉的 value 就是 raw */
          sel.title = "直接选择类型（提交时按原始码下发）" +
                      (p.runLocked ? "；变频器运行中写会被拒绝" : "");
          /* 直接进格（**不进 .spin-unit 壳**）⇒ 与其它下拉同款外观。 */
          vfdGrid.appendChild(sel);
          /* [宽度按字体实测] 必须**挂进 DOM 之后**量（游离元素量不准）。 */
          fitSelectWidth(sel);
          vfdInputs.push(sel);
          return;
        }
        if (!(scale > 0)) {
          /* 表外地址且从应答推不出换算 ⇒ 不给输入框（换算不了就不瞎写）。 */
          vfdGrid.appendChild(caption("换算未知（暂不可改）"));
          return;
        }
        /* [量程按桌面端同款 vmin/vmax 夹取] 表外地址回落宽范围（不瞎限）。 */
        var range = VFD_PARAM_RANGES[addr] || [0, 4294967295];
        var inp = fixedInput(range[0], range[1], Number(p.value) || 0,
                             digits, true);
        inp.dataset.addr = String(addr);
        inp.dataset.code = String(p.code || ("0x" + addr.toString(16)));
        inp.dataset.scale = String(scale);
        inp.title = "按工程值填（量程 " + range[0] + "~" + range[1] +
                    (unit ? " " + unit : "") + "）；提交时换算成原始码（×" +
                    scale + "）" +
                    (p.runLocked ? "；变频器运行中写会被拒绝" : "");
        vfdGrid.appendChild(HSF.el("span.spin-unit", null, [inp]));
        vfdInputs.push(inp);
      });
    }

    /** 0x011B 应答落显示：设备状态行 + 参数表（回读值）。 */
    function applyVfdDoc(doc) {
      doc = doc || {};
      setText(vfdStateLabel, "变频器：" + vfdRunStateText(doc));
      populateVfdParams(doc.params);
    }

    /** 读真实值（GET /api/vfd/params）。入页自动静默读一次；手动按钮响亮读。 */
    async function fetchVfdParams(silent) {
      if (!linkReady()) {
        if (!silent) HSF.statusMessage("未连接服务端");
        return;
      }
      vfdFetched = true;
      if (!silent) HSF.statusMessage("正在读取变频器参数…");
      var doc = await withTimeout(HSF.api.vfdParamsGet(), "读取变频器参数");
      if (doc && doc.ok) {
        applyVfdDoc(doc);
        var n = Array.isArray(doc.params) ? doc.params.length : 0;
        setText(vfdStatus, "已读取 " + n + " 项（当前值 = 服务端回读）");
        if (!silent) HSF.statusMessage("变频器参数已回读");
      } else {
        /* 显式失败包络（旧 C 服务端没有 0x011B / 链路未就绪）：原因留在
         * 卡内状态行，不洗白成"已读 0 项"。 */
        var msg = failText("读取失败：", (doc && doc.err) || "未知");
        setText(vfdStatus, msg);
        if (!silent) HSF.statusMessage(msg);
      }
    }

    /** 变频器写入**成功**时的文案（确认数 + 失败清单）。
     *
     * [口径与桌面客户端逐字一致 2026-11-18] 确认数 = **总条数 −
     * applied===false 的条数**——5 项写进去 + 1 项被驱动器拒 ⇒「已写入并
     * 回读确认：5 项；失败：P1.02」。**不是**「只要有一项失败就整体归
     * 零」：那会把明明生效的 5 项说成「确认 0 项」⇒ 误导现场（现场会以为
     * 一次都没写进去）。
     * [老服务端] 应答里**没有** applied 键 ⇒ 按提交项数计（旧口径不变）。
     * [失败清单] applied===false 的项逐个列出（失败项确实没写进去）。 */
    function vfdWriteOkMessage(params, sent) {
      var list = Array.isArray(params) ? params : [];
      var failed = [];
      var hasApplied = false;
      list.forEach(function (p) {
        if (!p) return;
        if (p.applied === false) {
          failed.push(String(p.code || ("0x" + Number(p.addr).toString(16))));
        }
        if (p.applied === true || p.applied === false) hasApplied = true;
      });
      var n = hasApplied ? (list.length - failed.length)
                          : Object.keys(sent || {}).length;
      var msg = "已写入并回读确认：" + n + " 项";
      if (failed.length) msg += "；失败：" + failed.join("、");
      return msg;
    }

    /** 应用到变频器（POST {op:1, values}）：工程值 → 原始码（×scale）；
     * 成功用应答回读值刷新显示；失败 err 原样显示（RunLocked 三端同款
     * 文案）+ 逐项清单（应答标 applied=false 的项）。 */
    var vfdInflight = false;
    async function applyVfdParams() {
      if (!configGate()) return;
      /* [在途闸 2026-11-18 联调深检] 双击「应用」= 两批写并发下发，两批在
       * 总线事务级交错时各自的 applied 判定可能互相污染。⇒ 在途禁入。
       * [修 2026-11-18 联调验收实测] 闸必须**成对开合**：原实现只置位不复位
       * ⇒ 第一次「应用」成功后按钮**永久失灵**（后续点击全被 early return
       * 吞掉，状态行还停在上一次的文案）。⇒ 函数体整体进 try/finally，
       * finally 复位（JS 的 return 会先跑 finally ⇒ 所有早退路径都覆盖）。 */
      if (vfdInflight) return;
      vfdInflight = true;
      var failed = [];
      var msg = "";
      try {
      var values = {};
      var bad = [];
      vfdInputs.forEach(function (inp) {
        var addr = parseInt(inp.dataset.addr, 10);
        var scale = parseFloat(inp.dataset.scale);
        var v = parseFloat(inp.value);
        if (isNaN(addr) || !(scale > 0) || isNaN(v) || v < 0) {
          bad.push(inp.dataset.code || String(addr));
          return;
        }
        values[addr] = Math.round(v * scale);
      });
      if (bad.length) {
        /* 整包不发（fail-closed）：半个包写下去，回读会把"没改的项"也刷掉。 */
        var badMsg = "写入值无效（须为非负数）：" + bad.join("、");
        setText(vfdStatus, badMsg);
        HSF.statusMessage(badMsg);
        return;
      }
      if (!Object.keys(values).length) {
        HSF.statusMessage("没有可写的参数（服务端未回可写项）");
        return;
      }
      HSF.statusMessage("正在应用变频器参数…");
      var doc = await withTimeout(
        HSF.api.vfdParamsWrite({ op: 1, values: values }), "应用变频器参数");
      if (doc && doc.ok) {
        applyVfdDoc(doc);          /* 用应答回读值刷新显示（绝不显示提交值） */
        /* [文案口径与桌面客户端同款 2026-11-18] 确认数 = 总条数 −
         * applied===false 的条数；失败项逐个列出（deny-write 驱动器
         * FC06 ACK 但寄存器不落时服务端回 ok=true + 逐项 applied=false）。 */
        msg = vfdWriteOkMessage(doc.params, values);
        setText(vfdStatus, msg);
        HSF.statusMessage(msg);
      } else {
        failed = [];
        if (doc && Array.isArray(doc.params)) {
          doc.params.forEach(function (p) {
            if (p && p.applied === false) {
              failed.push(String(p.code ||
                                 ("0x" + Number(p.addr).toString(16))));
            }
          });
        }
        msg = failText("写入失败：", (doc && doc.err) || "未知");
        if (failed.length) msg += "（未写入：" + failed.join("、") + "）";
        setText(vfdStatus, msg);
        HSF.statusMessage(msg);
        /* 拒写应答若带了 params（当前值/RunLocked 态）⇒ 拿它刷新一次回读。 */
        if (doc && Array.isArray(doc.params) && doc.params.length) {
          applyVfdDoc(doc);
        }
      }
      } finally {
        vfdInflight = false;      /* 闸必须成对开合（否则按钮只活一次） */
      }
    }

    /* ==================== 加药计量泵参数（0x0124 / 0x0125） ==================== */
    var dppFetched = false;       /* 入页自动读一次的闸（同 vfdFetched 纪律） */
    var dppInflight = false;

    function dppStatusText(doc) {
      doc = doc || {};
      var online = doc.online ? "在线" : (doc.disabled ? "停用" : "离线");
      var duty = (typeof doc.dutyPct === "number")
        ? doc.dutyPct.toFixed(1) + "%" : "--";
      /* [2026-12-14 用户口径] 百分比旁并排显示具体频率数（180=100%）。 */
      var freq = (typeof doc.freqRaw === "number")
        ? "（" + doc.freqRaw + "）" : "";
      return "加药计量泵：" + online + "；运行 " + (doc.running ? "是" : "否") +
             "；频率 " + duty + freq;
    }

    /** 把快照/参数应答铺到卡片显示值（只铺服务端回的键，不编造）。 */
    function applyDppDoc(doc) {
      doc = doc || {};
      setText(dppState, dppStatusText(doc));
      if (typeof doc.maxFlowLpm === "number") {
        dppMaxFlow.value = String(doc.maxFlowLpm);
      }
      /* [最大频率 2026-12-14] 满标频率原始值（缺键不编造，保持现值）。 */
      if (typeof doc.maxFreq === "number") {
        dppMaxFreq.value = String(doc.maxFreq);
      }
      if (typeof doc.pctFactor === "number") {
        dppPctFactor.value = String(doc.pctFactor);
      }
    }

    async function fetchDppParams(silent) {
      if (!linkReady()) {
        if (!silent) HSF.statusMessage("未连接服务端");
        return;
      }
      dppFetched = true;         /* 发请求即置位（防 refreshBeat 200ms 轰炸） */
      if (!silent) HSF.statusMessage("正在读取加药计量泵参数…");
      var doc = await withTimeout(HSF.api.dosingPumpParamsGet(),
                                  "读取加药计量泵参数");
      if (doc && doc.ok && typeof doc.online === "boolean") {
        applyDppDoc(doc);
        setText(dppStatus, "已回读：" + dppStatusText(doc));
        if (!silent) HSF.statusMessage("加药计量泵参数已回读");
      } else {
        var msg = failText("读取失败：", (doc && doc.err) || "服务端未回设备数据");
        setText(dppStatus, msg);
        if (!silent) HSF.statusMessage(msg);
      }
    }

    async function applyDppParams() {
      if (!linkReady()) { HSF.statusMessage("未连接服务端"); return; }
      if (!canCfg()) { HSF.statusMessage("权限不足：写设备参数需要管理员账户"); return; }
      if (dppInflight) { HSF.statusMessage("参数写入仍在进行，请稍候"); return; }
      var v = Number(dppMaxFlow.value);
      if (!isFinite(v) || v < 0.1 || v > 1000) {
        HSF.statusMessage("最大流量必须在 0.1~1000 L/h 之间");
        return;
      }
      var f = Number(dppPctFactor.value);
      if (!isFinite(f) || f < 0.1 || f > 10) {
        HSF.statusMessage("换算系数必须在 0.1~10 之间");
        return;
      }
      /* [最大频率 2026-12-14] 满标频率原始值（1~180 的整数，缺省 180）。 */
      var q = Number(dppMaxFreq.value);
      if (!isFinite(q) || q < 1 || q > 180 || Math.floor(q) !== q) {
        HSF.statusMessage("最大频率必须是 1~180 的整数");
        return;
      }
      dppInflight = true;
      HSF.statusMessage("正在应用加药计量泵参数…");
      try {
        var doc = await withTimeout(
          HSF.api.dosingPumpParamsWrite({ op: 1, maxFlowLpm: v,
                                          maxFreq: q, pctFactor: f }),
          "应用加药计量泵参数");
        if (doc && doc.ok) {
          applyDppDoc(doc);
          setText(dppStatus, "应用成功：" + dppStatusText(doc));
          HSF.statusMessage("加药计量泵参数应用成功");
        } else {
          var msg = failText("应用失败：", (doc && doc.err) || "未知");
          setText(dppStatus, msg);
          HSF.statusMessage(msg);
        }
      } finally {
        dppInflight = false;
      }
    }

    async function resetDoseAmount() {
      /* [加药量清零 2026-12-15 用户「板端之前累计的加药量能清零吗」]
       * 危险操作 ⇒ confirm 二次确认。op=2：服务端往历史表插 0 基准行 +
       * 显示锚定态复位（不动 K24 仪表：总累/班累/计量值保持原样）；
       * 应答带全量快照 → 铺显示（与 applyDppParams 同款收尾）。 */
      if (!linkReady()) { HSF.statusMessage("未连接服务端"); return; }
      if (!canCfg()) { HSF.statusMessage("权限不足：清零加药量需要管理员账户"); return; }
      if (dppInflight) { HSF.statusMessage("加药计量泵请求仍在进行，请稍候"); return; }
      if (!window.confirm("确定清零加药量累计？清零后显示从 0 重新累积"
          + "（不写历史 0 基准行；流量计仪表总累不受影响）。")) {
        return;
      }
      dppInflight = true;
      HSF.statusMessage("正在清零加药量…");
      try {
        var doc = await withTimeout(
          HSF.api.dosingPumpParamsWrite({ op: 2 }), "清零加药量");
        if (doc && doc.ok) {
          applyDppDoc(doc);
          setText(dppStatus, "加药量已清零：" + dppStatusText(doc));
          HSF.statusMessage("加药量已清零");
        } else {
          var msg = failText("清零失败：", (doc && doc.err) || "未知");
          setText(dppStatus, msg);
          HSF.statusMessage(msg);
        }
      } finally {
        dppInflight = false;
      }
    }

    /* ==================== 长期累计（0x0127；2026-12-15） ====================
     * 三个长期累计：产水量(m³)/清洗量(m³)/加药量(L)。读走 GET
     * /api/stat-totals（0x0127 op=0）；产水/清洗清零走 POST（op=1/2，
     * confirm 二次确认）。加药量清零仍在「加药计量泵参数」卡（0x0125 op=2）。
     * 显示小数位跟本机偏好 cumDecimals（同流量页/首页）。 */
    var statFetched = false;
    var statInflight = false;
    var statValues = {};

    function statFmt(v, unit) {
      if (typeof v !== "number" || !isFinite(v)) return "--";
      return v.toFixed(HSF.prefs.cumDecimals()) + " " + (unit || "");
    }

    function applyStatDoc(doc) {
      doc = doc || {};
      if (typeof doc.produceTotal === "number" || doc.produceTotal === null) {
        statValues.produceTotal = doc.produceTotal;
      }
      if (typeof doc.cleanTotal === "number" || doc.cleanTotal === null) {
        statValues.cleanTotal = doc.cleanTotal;
      }
      if (doc.doseAmount !== undefined) {
        statValues.doseAmount = doc.doseAmount;
        statValues.doseAmountUnit = doc.doseAmountUnit || "L";
      }
      setText(statProd, "产水量：" + statFmt(statValues.produceTotal, "m³"));
      setText(statClean, "清洗量：" + statFmt(statValues.cleanTotal, "m³"));
      setText(statDose, "加药量：" + statFmt(
        statValues.doseAmount, statValues.doseAmountUnit || "L"));
    }

    async function fetchStatTotals(silent) {
      if (!linkReady()) {
        if (!silent) HSF.statusMessage("未连接服务端");
        return;
      }
      statFetched = true;
      var doc = await withTimeout(HSF.api.statTotalsGet(), "读取长期累计");
      if (doc && doc.ok) {
        applyStatDoc(doc);
      } else if (!silent) {
        HSF.statusMessage(failText("读取失败：",
          (doc && doc.err) || "服务端未回累计数据"));
      }
    }

    async function resetStatTotal(which) {
      var name = which === "produce" ? "产水量" : "清洗量";
      if (!linkReady()) { HSF.statusMessage("未连接服务端"); return; }
      if (!canCfg()) {
        HSF.statusMessage("权限不足：清零" + name + "需要管理员账户");
        return;
      }
      if (statInflight) {
        HSF.statusMessage("清零请求仍在进行，请稍候");
        return;
      }
      if (!window.confirm("确定清零" + name + "累计？只清" + name +
          "（另一项与加药量不变），并立即落盘；历史表照常记录。")) {
        return;
      }
      statInflight = true;
      HSF.statusMessage("正在清零" + name + "…");
      try {
        var doc = await withTimeout(
          HSF.api.statTotalsWrite({ op: which === "produce" ? 1 : 2 }),
          "清零" + name);
        if (doc && doc.ok) {
          applyStatDoc(doc);
          setText(statStatus, name + "已清零");
          HSF.statusMessage(name + "已清零");
        } else {
          var msg = failText("清零失败：", (doc && doc.err) || "未知");
          setText(statStatus, msg);
          HSF.statusMessage(msg);
        }
      } finally {
        statInflight = false;
      }
    }

    /* ==================== 加药流量计参数（0x0122） ==================== */
    var dfpFetched = false;       /* 入页自动读一次的闸（同 dppFetched） */
    var dfpInflight = false;
    var dfpApplied = {};          /* 最近一次回读/写入值（只发变更项） */

    function dfpStateText(doc) {
      doc = doc || {};
      return "加药流量计：" + (doc.online ? "在线" : "离线");
    }

    /** 快照/写后应答铺显示值（只铺服务端回的键，不编造）。 */
    function dfpPopulate(doc) {
      doc = doc || {};
      setText(dfpState, dfpStateText(doc));
      if (doc.price != null) dfpPrice.value = Number(doc.price).toFixed(2);
      if (doc.unit != null) dfpUnit.value = String(doc.unit);
      if (doc.coefficient != null) {
        dfpCoeff.value = Number(doc.coefficient).toFixed(3);
      }
      if (doc.pulse != null) dfpPulse.value = String(doc.pulse);
      if (doc.timeUnit != null) dfpTunit.value = String(doc.timeUnit);
      dfpApplied = {
        price: doc.price, unit: doc.unit, coefficient: doc.coefficient,
        pulse: doc.pulse, timeUnit: doc.timeUnit,
      };
    }

    async function fetchDfpParams(silent) {
      if (!linkReady()) {
        if (!silent) HSF.statusMessage("未连接服务端");
        return;
      }
      dfpFetched = true;
      if (!silent) HSF.statusMessage("正在读取加药流量计参数…");
      var doc = await withTimeout(HSF.api.dosingFlowSnapshot(),
                                  "读取加药流量计参数");
      if (doc && doc.ok && (doc.price != null || doc.unit != null)) {
        dfpPopulate(doc);
        setText(dfpStatus, "已回读：" + dfpStateText(doc));
        if (!silent) HSF.statusMessage("加药流量计参数已回读");
      } else {
        var msg = failText("读取失败：",
                           (doc && doc.err) || "服务端未回设备数据");
        setText(dfpStatus, msg);
        if (!silent) HSF.statusMessage(msg);
      }
    }

    /** 单条 op 发送（权限/在途闸；应答带写后现读快照 ⇒ 回填显示）。 */
    async function dfpSend(payload, verb) {
      if (!linkReady()) { HSF.statusMessage("未连接服务端"); return false; }
      if (!app.canPerm(PERM.DEVICE_CONTROL)) {
        HSF.statusMessage("权限不足：" + verb + "需要操作者及以上账户");
        return false;
      }
      if (dfpInflight) {
        HSF.statusMessage("参数写入仍在进行，请稍候");
        return false;
      }
      dfpInflight = true;
      HSF.statusMessage("正在" + verb + "…");
      try {
        var doc = await withTimeout(HSF.api.dosingFlowControl(payload), verb);
        if (doc && doc.ok) {
          dfpPopulate(doc);
          setText(dfpStatus, verb + "成功；当前：" + dfpStateText(doc));
          HSF.statusMessage("加药流量计" + verb + "成功");
          return true;
        }
        var msg = failText(verb + "失败：", (doc && doc.err) || "未知");
        setText(dfpStatus, msg);
        HSF.statusMessage(msg);
        return false;
      } finally {
        dfpInflight = false;      /* 闸成对开合（失败也放行下一项） */
      }
    }

    /** 应用参数：只发**变更项**（逐项一条 op，与桌面同款串行链）。 */
    async function applyDfpParams() {
      if (!linkReady()) { HSF.statusMessage("未连接服务端"); return; }
      if (!app.canPerm(PERM.DEVICE_CONTROL)) {
        HSF.statusMessage("权限不足：应用参数需要操作者及以上账户");
        return;
      }
      if (dfpInflight) { HSF.statusMessage("参数写入仍在进行，请稍候"); return; }
      var jobs = [];
      var price = parseFloat(dfpPrice.value);
      if (isFinite(price) && price !== dfpApplied.price) {
        jobs.push({ op: 1, price: price });
      }
      var unit = parseInt(dfpUnit.value, 10);
      if (isFinite(unit) && unit !== dfpApplied.unit) {
        jobs.push({ op: 2, unit: unit });
      }
      var coeff = parseFloat(dfpCoeff.value);
      if (isFinite(coeff) && coeff !== dfpApplied.coefficient) {
        jobs.push({ op: 3, coefficient: coeff });
      }
      var pulse = parseInt(dfpPulse.value, 10);
      if (isFinite(pulse) && pulse !== dfpApplied.pulse) {
        jobs.push({ op: 4, pulse: pulse });
      }
      var tunit = parseInt(dfpTunit.value, 10);
      if (isFinite(tunit) && tunit !== dfpApplied.timeUnit) {
        jobs.push({ op: 5, timeUnit: tunit });
      }
      if (!jobs.length) {
        HSF.statusMessage("参数没有变更（与当前值一致）");
        return;
      }
      for (var i = 0; i < jobs.length; i++) {
        await dfpSend(jobs[i],
                      "参数写入（余 " + (jobs.length - i - 1) + " 项）");
      }
    }

    async function syncDfpTime() {
      await dfpSend({ op: 6 }, "485 校时");
    }

    async function clearDfpTotal() {
      /* [危险] 清的是表内总累计（不可恢复）⇒ 浏览器原生 confirm 二次确认。 */
      if (!window.confirm("确定清零加药流量计的总累计？该操作不可恢复。")) {
        return;
      }
      await dfpSend({ op: 7 }, "清总累计");
    }

    /* ==================== 节拍渲染（模式/自动/连接/置灰） ==================== */
    function linkReady() {
      var link = store.get("link") || {};
      return !!link.ready;
    }

    function refreshBeat() {
      var m = store.get("mode") || {};
      var known = !!m.known;
      var auto = !!m.auto;
      var running = m.autoRunning;          /* null/undefined = 未知 */
      var canMode = app.canPerm(PERM.MODE_SWITCH);

      setText(modeLabel, !known ? "未知"
        : (auto ? "自动（远程控制已禁用）" : "手动（允许远程操作）"));
      modeLabel.classList.toggle("warn", known && auto);
      modeLabel.classList.toggle("ok", known && !auto);
      setEnabled(btnManual, canMode && auto);
      setEnabled(btnAuto, canMode && !auto);

      var canCtrl = app.canPerm(PERM.AUTO_CONTROL) && auto;
      /* [K24 参数 2026-12-13] 写面按钮随**操作者**权限置灰（回读登录即可，
       * 不在 cfgControls 的管理闸里——那会把操作员也挡在外面）。 */
      var canDev = app.canPerm(PERM.DEVICE_CONTROL);
      setEnabled(btnDfpApply, canDev);
      setEnabled(btnDfpSync, canDev);
      setEnabled(btnDfpClear, canDev);
      if (!known) {
        setText(autoLabel, "未知");
        autoLabel.classList.remove("warn", "dim");
      } else if (!auto) {
        setText(autoLabel, "手动模式（自动运行不可用）");
        autoLabel.classList.add("dim");
        autoLabel.classList.remove("warn");
      } else if (running === null || running === undefined) {
        setText(autoLabel, "自动模式 · 运行状态未知");
        autoLabel.classList.add("dim");
        autoLabel.classList.remove("warn");
      } else if (running) {
        setText(autoLabel, "自动模式 · 运行中");
        autoLabel.classList.add("warn");
        autoLabel.classList.remove("dim");
      } else {
        setText(autoLabel, "自动模式 · 已停止");
        autoLabel.classList.add("dim");
        autoLabel.classList.remove("warn");
      }
      setEnabled(btnAutoStart, canCtrl && running !== true);
      setEnabled(btnAutoStop, canCtrl && running === true);

      /* [自动整定闸 2026-12-05] 服务端要求：手动模式 + 自动运行已停止 +
       * PERM_AUTO_CONTROL。整定进行中保持禁用（w.tuning）。 */
      var canTune = linkReady() && known && !auto && running !== true
        && app.canPerm(PERM.AUTO_CONTROL);
      modeBlocks.forEach(function (blk) {
        ["inletValve", "dosingValve"].forEach(function (rid) {
          var w = blk.vc && blk.vc[rid];
          if (w && w.tune) w.tune.disabled = !canTune || !!w.tuning;
        });
      });

      var session = app.session;
      if (linkReady()) {
        setText(connLabel, "已连接 · 用户 " + ((session && session.user) || "?") +
          "（" + ((session && session.roleText) || "?") + "）");
      } else {
        setText(connLabel, "未连接");
      }

      /* 无管理权限 ⇒ 配置卡整体只读（改了应用不上，别让人误以为生效）。 */
      var on = canCfg();
      cfgControls.forEach(function (el) { setEnabled(el, on); });
      vfdInputs.forEach(function (el) { setEnabled(el, on); });
      /* [权限闸与逐行状态共存] 循环实例行还有「首行不能上移/末行不能下移」
         这类按位置算的状态 ⇒ 在整卡置灰**之后**再刷一遍（否则边界按钮
         会被整卡闸重新点亮）。 */
      cycleApplyGate();
      syncPolicyUi();
      /* [串口设置区 v2] 移除钮「被设备引用置灰」+ 添加钮「全加完置灰」与
       * 通用闸共存 ⇒ 必须在整卡置灰之后再按行状态压回去（同 cycleApplyGate）。 */
      syncSerialGates();
      /* [智能执行器 2026-12-03] 复选框已并入运行保护卡 ⇒ 权限走 cfgControls
         通用闸；「发不发 smart_valves 节」的快照门（svConfigSeen）在
         applyProtect 里判——没收到快照就只发 protect 节（老服务端兼容），
         不在节拍里做任何额外置灰。 */

      /* 配置回显兜底：入页没连上时拉空过；连上后的第一拍补拉。
       * 变频器参数同样入页自动读一次（一次真实 485 读，不随节拍轮询——
       * 周期读会砸总线；要看新值点「刷新（读真实值）」）。
       * [拆 6 页 2026-12-11] 本页没有「变频器参数」卡 ⇒ **不发这次 485
       * 读**（读一次就是一条真实总线事务；别的页不需要它）。 */
      if (!linkReady()) {
        configFetched = false;
        vfdFetched = false;
        dppFetched = false;
        dfpFetched = false;
        statFetched = false;
      } else if (!configFetched) {
        fetchConfig(true);
      } else if (!vfdFetched && want("变频器参数")) {
        fetchVfdParams(true);
      } else if (!dppFetched && want("加药计量泵参数")) {
        /* [2026-12-12] 进页自动拉一次 0x0124 快照。 */
        fetchDppParams(true);
      } else if (!dfpFetched && want("加药流量计参数")) {
        /* [2026-12-13] 进页自动拉一次 0x011F 快照（K24 标定参数回显）。 */
        fetchDfpParams(true);
      } else if (!statFetched && want("数据存储")) {
        /* [长期累计 2026-12-15] 进页自动拉一次 0x0127 三个累计当前值。 */
        fetchStatTotals(true);
      }
    }

    /* 模式/链路事件即时刷 + 主节拍兜底（同值早退，文本不变零重排）。 */
    unsubs.push(store.on("mode", refreshBeat));
    unsubs.push(store.on("link", refreshBeat));
    var lastBeat = 0;
    timers.push(setInterval(function () {
      var now = Date.now();
      if (now - lastBeat >= HSF.prefs.refreshMs()) {
        lastBeat = now;
        refreshBeat();
      }
    }, 200));
    /* 自动状态族 1s 轮询（参考 HomePage 同款；模式标签随它活）。
     * [同样加超时闸] 后台轮询的承诺若悬挂（网页服务器半开）会无限堆积 ⇒
     * 这里也让超时闸兜住（超时后不再改 store）。
     * [拆 6 页 2026-12-11] 只有显示「运行模式/自动运行」的页才轮询——
     * 存储/账户/设备参数这些页每 1s 发一次 0x0105 纯属白烧上游带宽。 */
    if (want("运行模式") || want("自动运行")) {
      timers.push(setInterval(function () {
        if (!linkReady()) return;
        withTimeout(HSF.api.getMode(), "查询运行模式").then(function (doc) {
          if (doc && doc.ok) store.applyEvent("mode", doc);
        });
      }, 1000));
    }

    refreshBeat();
    void ctx;

    activeUnmount = function () {
      host.removeEventListener("scroll", onHostScroll);
      window.removeEventListener("resize", onWindowResize);
      clearTimeout(resizeTimer);
      if (cardObserver) { cardObserver.disconnect(); cardObserver = null; }
      clearTimeout(rebalanceTimer);
      if (spyRaf) { cancelAnimationFrame(spyRaf); spyRaf = 0; }
      timers.forEach(function (t) { clearInterval(t); });
      timers = [];
      unsubs.forEach(function (off) { off(); });
      unsubs = [];
      modeBlocks.forEach(function (blk) { blk.devCombo.destroy(); });
    };
  }
})();
