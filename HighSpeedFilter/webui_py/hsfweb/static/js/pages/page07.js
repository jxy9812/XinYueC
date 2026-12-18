/* -*- coding: utf-8 -*-
 * 页 7 电动球阀：6 路阀卡片看板（每路 1 输出 + 2 到位反馈）。
 *
 * [对齐参考 pages_valve.ValvePage 逐项移植]：
 *   · 顶部横幅（**恒占位**，不用显隐改结构——横幅出现/消失会把整张卡片
 *     网格往下推）：控制禁用原因 / N 路点位未配置 / 最近告警「⚠ 阀名：文字」
 *     （有文案上色、无文案透明占位）；
 *   · 6 张卡片：顶部状态点 + 名称 + 状态徽标（状态未知/已关/已开/动作中/
 *     故障；未配置覆盖显示）、开到位/关到位反馈点（实心=到位）、
 *     开阀/关阀按钮（**已到位那一侧置灰**；动作中两侧都可点=反向）、
 *     提示行（服务端 text / 未配置提示 / 「点另一侧可反向」；恒占位不跳）；
 *   · 动作：POST /api/valve/control {index,on}；应答带 v{i}_cmdResult
 *     （issued/repeated/reversed/ignored → 四种状态栏文案，与同端口径）；
 *     入页拉一次快照；告警帧与状态帧同主题（hub 已拆成 alarm/valve 事件）。
 *
 * [告警只显示不判断] 超没超时（20s）、算不算故障全在服务端算；
 * 客户端只复述服务端给的文案（「阀名 告警：文字」→ 状态行 + 横幅）。
 *
 * [智能执行器区块 2026-12-02] 6 路阀卡下方新增「智能执行器（485 阀位控制）」
 * 区块（**有 count 才显示**——老服务端/未配置时整块隐藏，不留空架子）：
 *   · 每台：名称 + 状态徽标（复用阀的 state/tone 口径）+ 当前开度 +
 *     range 0..100 滑块 + 目标提示（target=-1 = 无目标 → "--"）；
 *   · 拖动中只更新显示，change 与 250ms 去抖共用一个发送器（合并成一帧
 *     POST /api/smart-valve/control {index,pos}）；
 *   · 命令后 3s 内不被旧 SSE 拉回（行程 ~10s 期间服务端 pos 还在老地方，
 *     周期帧若直写滑块会把目标拽回原位——故有 pending 窗口）；
 *   · 离线/未配置/控制闸（未连接·自动模式·权限）一律置灰；权限与模式
 *     闸走 HSF.controlBlockedReason（后端 auth.check_control_gate 终审）；
 *   · [ZXQ 原始错误码 2026-12-07] 快照带 errorCode 且非 0 → 徽标直显
 *     「ZXQ错误码 N」原码（不再套旧故障名映射）；老设备无此键行为不变。
 *
 * [加药调节阀卡 2026-12-03] 智能执行器区块之后新增（单台常驻，不按 count
 * 建——老服务端/未配置时保留卡片并显示「未配置/无数据」提示）：
 *   · 名称 + 状态徽标 + 当前开度大字（% 与 °）+ 0..100% 滑块（与智能
 *     执行器**同款**：松手/change 与 250ms 去抖合并成一帧、命令后 3s 不
 *     被旧遥测拉回、渐变整条同色 32 档）+ 目标/提示恒占位行；
 *   · 控制发 POST /api/dosing-valve/control {pos}（0x0121；报警锁存
 *     「开度增大拦截」由服务端终审）；控制闸沿用 HSF.controlBlockedReason；
 *   · 数据源 = TOPIC_DOSING_VALVE_STATUS（SSE dosingvalve 事件）+ 入页
 *     POST /api/dosing-valve/snapshot（0x0120 现读）。
 *
 * [色板] 状态色义对齐参考（已开绿/已关灰蓝/动作中橙/故障红/未配置浅灰），
 * 色值取 theme.css 语义令牌（深色登记表），不散写十六进制字面量。
 */
(function () {
  "use strict";
  var HSF = (window.HSF = window.HSF || {});

  var VALVE_COUNT = 6;
  var COLUMNS = 3;
  /* [改名 2026-11-23 用户口径] 电动球阀1~6 ⇒ 工艺位号名（快照没带 name
   * 时的兜底；与 server_py / 桌面客户端 / 首页逐字一致）。 */
  var VALVE_FALLBACK_NAMES = ["产水阀(1)", "反洗进水阀(2)", "进水阀(3)",
                              "排空阀(4)", "反洗出水阀(5)", "顺洗出水阀(6)"];

  /* 状态 tone → 色（page00 TONE_COLOR 同一套令牌映射）。 */
  var TONE_COLOR = {
    unknown: "var(--offline)",
    closed: "var(--valve-closed)",   /* 已关灰蓝 #37474F（pages_valve.py:65） */
    open: "var(--ok)",
    moving: "var(--warn)",
    fault: "var(--fault-fill)",
    unconfigured: "var(--offline)",
  };

  /* 控制命令处置结果 → 状态栏文案（与服务端/client pages_valve 同口径）。 */
  var VALVE_CMD_TEXT = {
    issued: "命令已下发",
    repeated: "动作中，重复命令不重置计时",
    reversed: "已反向（重新计时）",
    ignored: "已在目标位置，无需动作",
  };

  function setText(node, text) {
    text = String(text == null ? "" : text);
    if (node.textContent !== text) node.textContent = text;
  }

  var activeUnmount = null;

  HSF.router.register(7, {
    title: "电动球阀",
    topics: function () {
      var t = (HSF.registry && HSF.registry.pageTopics &&
               HSF.registry.pageTopics["7"]) || [];
      /* 兜底 = 电动球阀 + 智能执行器 + 加药调节阀（2026-12-03；与
       * api.PAGE_TOPICS[7] 同集——单一事实源在后端，这里只是后端注册表
       * 缺失时的兜底）。 */
      return t.length ? t : [0x00010007, 0x0001000D, 0x0001000F];
    },
    mount: function (host, ctx) { mountPage(host, ctx); },
    unmount: function () {
      if (activeUnmount) { activeUnmount(); activeUnmount = null; }
    },
  });

  /** 单路阀卡片（参考 ValveCard 同构：徽标/反馈点/两按钮/恒占位提示行）。 */
  function makeValveCard(index, onRequest) {
    var dot = HSF.el("span.valve-dot");
    var name = HSF.el("span.valve-name", { text: VALVE_FALLBACK_NAMES[index] });
    var badge = HSF.el("span.valve-badge", { text: "未配置" });
    var top = HSF.el("div.valve-top", null, [dot, name, badge]);

    function fbRow(caption) {
      var d = HSF.el("span.fb-dot");
      var label = HSF.el("span.fb-label", { text: caption + "：--" });
      label.dataset.cap = caption;
      return { root: HSF.el("div.fb-row", null, [d, label]), dot: d,
               label: label };
    }
    var openFb = fbRow("开到位");
    var closeFb = fbRow("关到位");

    var btnOpen = HSF.el("button.btn", {
      type: "button", text: "开阀",
      onclick: function () { onRequest(index, true); },
    });
    var btnClose = HSF.el("button.btn", {
      type: "button", text: "关阀",
      onclick: function () { onRequest(index, false); },
    });
    var btns = HSF.el("div.valve-btns", null, [btnOpen, btnClose]);

    /* 提示行恒占位：行高按字体实测固定，空文案只清文字 ⇒ 按钮不跳。 */
    var hint = HSF.el("div.valve-hint", { text: "" });

    var root = HSF.el("div.card.valve-card", null,
                      [top, openFb.root, closeFb.root, btns, hint]);

    function setFb(row, on, known) {
      row.dot.classList.toggle("on", !!on);
      var cap = row.label.dataset.cap;
      setText(row.label, known ? (cap + "：" + (on ? "是" : "否"))
                               : (cap + "：--"));
    }

    return {
      root: root,
      btnOpen: btnOpen,
      btnClose: btnClose,
      nameText: function () { return name.textContent; },
      apply: function (item, blockedReason) {
        item = item || {};
        var ready = !!item.ready;
        var state = item.state | 0;
        var tone = item.tone || "unknown";

        setText(name, item.name || VALVE_FALLBACK_NAMES[index]);
        var stateText = ready ? (item.stateText || "状态未知") : "未配置";
        var color = ready ? (TONE_COLOR[tone] || TONE_COLOR.unknown)
                          : TONE_COLOR.unconfigured;
        setText(badge, stateText);
        badge.style.backgroundColor = color;
        /* 顶部状态点：开/动作中/故障=亮实心，关/未知=灰。 */
        dot.classList.toggle("lit",
          ready && (tone === "open" || tone === "moving" || tone === "fault"));

        var openKnown = ready;
        var closeKnown = ready;
        setFb(openFb, !!item.openFb, openKnown);
        setFb(closeFb, !!item.closeFb, closeKnown);

        /* 提示：优先服务端给的故障/状态说明；未配置给配置指引；
         * 动作中说清「点另一侧可反向」。 */
        var hint2 = item.text || "";
        if (!hint2 && !ready) {
          hint2 = "点位未配置（服务端 config 的 valves.items）";
        }
        if (ready && tone === "moving") {
          hint2 = (hint2 ? hint2 + " · " : "") + "点另一侧可反向";
        }
        setText(hint, hint2);

        /* 按钮可用性：已到位那一侧置灰（动作中两侧都可点=反向）。 */
        var canControl = ready && !blockedReason;
        btnOpen.disabled = !canControl || tone === "open";
        btnClose.disabled = !canControl || tone === "closed";
      },
    };
  }

  /** 智能执行器单台卡片（名称/徽标/当前开度/滑块/目标提示；恒占位提示行）。
   *
   * :param onRequest: function(index) —— 滑块 input/change 时调（mountPage
   *   传进来的是「250ms 去抖发送器」；拖动期间一串 input 被合并成一帧）。
   */
  function makeSmartCard(index, onRequest) {
    var dot = HSF.el("span.valve-dot");
    var name = HSF.el("span.valve-name", { text: "智能执行器" + (index + 1) });
    var badge = HSF.el("span.valve-badge", { text: "未配置" });
    var bus = HSF.el("span.sv-bus", { text: "" });
    var top = HSF.el("div.valve-top", null, [dot, name, badge]);

    /* 当前开度（服务端回读反馈；无数据显示 "--"，不编 0%）。 */
    var posNum = HSF.el("span.sv-pos", { text: "--" });
    var posRow = HSF.el("div.sv-row", null, [
      HSF.el("span.fb-label", { text: "当前开度：" }), posNum,
      HSF.el("span.sv-unit.caption", { text: "%" }), bus,
    ]);

    /* 滑块（0..100；step 0.5 与服务端 1 位小数同口径）。 */
    var slider = HSF.el("input.sv-slider", {
      type: "range", min: "0", max: "100", step: "0.5",
    });
    var targetNum = HSF.el("span.sv-target", { text: "--" });
    var sliderRow = HSF.el("div.sv-row", null, [slider, targetNum]);

    /* 目标提示（恒占位：行高固定 ⇒ 拖动/刷新不跳）。 */
    var hint = HSF.el("div.sv-hint", { text: "" });

    var root = HSF.el("div.card.sv-card", null,
                      [top, posRow, sliderRow, hint]);

    /* ---- 拖动/待发状态（命令后 3s 内不被旧 SSE 拉回） ---- */
    var drag = null;            /* 拖动中的临时值（input 期间非 null） */
    var pending = null;         /* 最近一次意图/命令的目标值 */
    var pendingUntil = 0;       /* 命令后 3s 免拉回窗口（epoch ms） */

    /* ---- 滑块渐变（2026-12-03·与搅拌泵/变频器滑条同观感）----
     * 轨道+手柄**整条一个当前值色**（CSS 变量 --sv-current，theme.css 的
     * .sv-slider 轨/钮共用它），颜色随当前值在蓝→绿→橙→红里连续变化；
     * 开度阈值域就是 0..100 本身。量化 32 档 ⇒ 只有跨档才写 DOM（拖动时
     * 不逐格改样式，与桌面 SPEED_GRADIENT_STEPS / VFD 页 syncBand 同口径）。
     * [disabled 灰] theme.css 的 :disabled 分支优先级更高，照旧盖过本色。 */
    var bandNow = null;
    function syncBand(value) {
      var v = Number(value);
      var color = null;
      if (isFinite(v)) {
        var t = v < 0 ? 0 : (v > 100 ? 1 : v / 100);
        t = Math.round(t * 32) / 32;          /* 32 档量化 */
        color = HSF.gradientColor(t * 100, 0, 100);
      }
      if (!color) color = "var(--accent-line)";
      if (color === bandNow) return;          /* 同档早退，零 DOM 写 */
      bandNow = color;
      slider.style.setProperty("--sv-current", color);
    }

    function setPercent(node, value) {
      var text = (typeof value === "number" && isFinite(value))
        ? value.toFixed(1) + "%" : "--";
      if (node.textContent !== text) node.textContent = text;
    }
    function intend(value) {
      pending = value;
      pendingUntil = Date.now() + 3000;
    }
    slider.addEventListener("input", function () {
      drag = Number(slider.value);
      intend(drag);
      setPercent(targetNum, drag);          /* 拖动中只更新显示 */
      syncBand(drag);                       /* 拖动中的实时值同档着色 */
      if (onRequest) onRequest(index);      /* 去抖发送（合并成一帧） */
    });
    slider.addEventListener("change", function () {
      drag = null;                          /* 手已松开，意图仍在窗口里 */
      intend(Number(slider.value));
      if (onRequest) onRequest(index);      /* 与 input 共用去抖 ⇒ 一帧 */
    });

    return {
      root: root,
      nameText: function () { return name.textContent; },
      /** 真正发出命令时刷新 3s 免拉回窗口（从发送时刻起算）。 */
      markSent: function (value) {
        pending = value;
        pendingUntil = Date.now() + 3000;
      },
      /** 命令没生效（err）⇒ 清掉意图，滑块回到服务端真值。 */
      clearPending: function () { pending = null; pendingUntil = 0; },
      sliderNode: function () { return slider; },
      apply: function (item, blockedReason) {
        item = item || {};
        var usable = !!(item.ready && item.online);
        var tone = item.tone || "unknown";
        /* [ZXQ 原始错误码 2026-12-07] 快照带 errorCode 且非 0 → 徽标直接
         * 显示原码「ZXQ错误码 N」（不再套旧故障名映射）；老设备无此字段
         * 或码为 0 → 走旧口径（stateText 映射），行为不变。 */
        var errCode = Number(item.errorCode);
        var hasErrCode = typeof item.errorCode === "number"
          && isFinite(errCode) && errCode !== 0;

        setText(name, item.name || ("智能执行器" + (index + 1)));
        setText(badge, hasErrCode
          ? ("ZXQ错误码 " + errCode)
          : (item.stateText || "状态未知"));
        badge.style.backgroundColor =
          usable ? (TONE_COLOR[tone] || TONE_COLOR.unknown)
                 : TONE_COLOR.unconfigured;
        dot.classList.toggle("lit",
          usable && (tone === "open" || tone === "moving" ||
                     tone === "fault"));
        /* 站号/总线小注：从快照 item.bus/item.unit 读真实值（配置可改），
         * 不写死 485-B #6/#8；缺键不显示。 */
        var busText = "";
        if (item.bus) busText = "485-" + String(item.bus).toUpperCase();
        if (typeof item.unit === "number" && item.unit > 0) {
          busText += " #" + item.unit;
        }
        setText(bus, busText);

        /* 当前开度恒显示服务端反馈（不拿本地目标冒充实测值）。 */
        setPercent(posNum,
          usable && typeof item.pos === "number" ? item.pos : null);

        /* 滑块值：拖动/待发窗口内不写 slider.value（不与用户的手打架，
         * 也不被行程期的旧 pos 帧拽回）；其余时候跟随服务端 target
         * （无目标回落 pos，再没有则保持原值）。 */
        var now = Date.now();
        var want = (drag !== null) ? drag
          : (pending !== null && now < pendingUntil) ? pending : null;
        if (want === null) {
          var follow = (usable && typeof item.target === "number")
            ? item.target
            : (usable && typeof item.pos === "number" ? item.pos
               : Number(slider.value));
          if (Number(slider.value) !== follow) slider.value = String(follow);
        }
        setPercent(targetNum, want !== null ? want
          : (usable && typeof item.target === "number" ? item.target : null));
        /* 滑块值落定（回显跟随/拖动/待发）⇒ 按当前值重算档位色（同档早退）。 */
        syncBand(Number(slider.value));

        /* 目标提示：故障/状态说明优先（服务端给停用项发 text="已停用"），
         * 其次把滑块语义说清。 */
        var hint2 = item.text || "";
        if (!item.ready) {
          hint2 = hint2 || "未配置/已停用（服务端 smart_valves.items）";
        } else if (!item.online) {
          hint2 = "从站失联（485 无应答）";
        } else if (!hint2) {
          hint2 = typeof item.target === "number"
            ? "拖动滑块设定目标开度（0%~100%）"
            : "无目标（拖动滑块设定）";
        }
        setText(hint, hint2);

        /* 置灰：未配置 / 离线 / 控制闸（未连接·自动模式·权限）。 */
        slider.disabled = !usable || !!blockedReason;
      },
    };
  }

  /** 加药调节阀单卡（2026-12-03；485 角度控制，0~100% ⇔ 0~90°）。
   *
   * [与智能执行器卡同款骨架] 名称/徽标/当前开度/滑块/恒占位提示行 +
   * 250ms 去抖 + 3s 免拉回 + 渐变 32 档；差异：单台（无 index）、开度
   * 大字带角度（% 与 °）、无目标回落当前开度（协议无 -1 目标键时）。
   *
   * :param onControl: function() —— 滑块 input/change 时调（mountPage
   *   传「250ms 去抖发送器」）。
   */
  function makeDosingCard(onControl) {
    var dot = HSF.el("span.valve-dot");
    var name = HSF.el("span.valve-name", { text: "加药调节阀" });
    var badge = HSF.el("span.valve-badge", { text: "未配置" });
    var bus = HSF.el("span.sv-bus", { text: "" });
    var top = HSF.el("div.valve-top", null, [dot, name, badge]);

    /* 当前开度大字：% 与 °（服务端反馈；无数据显示 "--"）。 */
    var posNum = HSF.el("span.sv-pos", { text: "--" });
    var posUnit = HSF.el("span.sv-unit.caption", { text: "%" });
    var degNum = HSF.el("span.sv-target", { text: "--" });
    var posRow = HSF.el("div.sv-row", null, [
      HSF.el("span.fb-label", { text: "当前开度：" }), posNum, posUnit,
      HSF.el("span.fb-label", { text: "  (" }), degNum,
      HSF.el("span.sv-unit.caption", { text: "°" }),
      HSF.el("span.fb-label", { text: ")" }), bus,
    ]);

    /* 滑块（0..100；step 0.5 与服务端 1 位小数同口径）。 */
    var slider = HSF.el("input.sv-slider", {
      type: "range", min: "0", max: "100", step: "0.5",
    });
    var targetNum = HSF.el("span.sv-target", { text: "--" });
    var sliderRow = HSF.el("div.sv-row", null, [slider, targetNum]);

    /* 目标/提示行（恒占位：行高固定 ⇒ 拖动/刷新不跳）。 */
    var hint = HSF.el("div.sv-hint", { text: "" });

    var root = HSF.el("div.card.sv-card", null,
                      [top, posRow, sliderRow, hint]);

    /* ---- 拖动/待发状态（命令后 3s 内不被旧 SSE 拉回） ---- */
    var drag = null;
    var pending = null;
    var pendingUntil = 0;

    /* ---- 滑块渐变（与智能执行器同观感：整条一个当前值色，32 档量化）---- */
    var bandNow = null;
    function syncBand(value) {
      var v = Number(value);
      var color = null;
      if (isFinite(v)) {
        var t = v < 0 ? 0 : (v > 100 ? 1 : v / 100);
        t = Math.round(t * 32) / 32;
        color = HSF.gradientColor(t * 100, 0, 100);
      }
      if (!color) color = "var(--accent-line)";
      if (color === bandNow) return;
      bandNow = color;
      slider.style.setProperty("--sv-current", color);
    }

    function setPercent(node, value) {
      var text = (typeof value === "number" && isFinite(value))
        ? value.toFixed(1) + "%" : "--";
      if (node.textContent !== text) node.textContent = text;
    }
    function intend(value) {
      pending = value;
      pendingUntil = Date.now() + 3000;
    }
    slider.addEventListener("input", function () {
      drag = Number(slider.value);
      intend(drag);
      setPercent(targetNum, drag);
      syncBand(drag);
      if (onControl) onControl();
    });
    slider.addEventListener("change", function () {
      drag = null;
      intend(Number(slider.value));
      if (onControl) onControl();
    });

    return {
      root: root,
      nameText: function () { return name.textContent; },
      markSent: function (value) {
        pending = value;
        pendingUntil = Date.now() + 3000;
      },
      clearPending: function () { pending = null; pendingUntil = 0; },
      sliderNode: function () { return slider; },
      apply: function (item, blockedReason) {
        item = item || {};
        var usable = !!(item.ready && item.online);
        var tone = item.tone || "unknown";

        setText(badge, item.stateText || "状态未知");
        badge.style.backgroundColor =
          usable ? (TONE_COLOR[tone] || TONE_COLOR.unknown)
                 : TONE_COLOR.unconfigured;
        dot.classList.toggle("lit",
          usable && (tone === "open" || tone === "moving" ||
                     tone === "fault"));
        /* 站号/总线小注：从快照 item.bus/item.unitId 读真实值（配置可改），
         * 不写死 485-B #6/#8；缺键不显示。 */
        var busText = "";
        if (item.bus) busText = "485-" + String(item.bus).toUpperCase();
        if (typeof item.unitId === "number" && item.unitId > 0) {
          busText += " #" + item.unitId;
        }
        setText(bus, busText);

        /* 当前开度：服务端反馈（% 与 °）；「不拿本地目标冒充实测值」。 */
        var deg = (usable && typeof item.deg === "number") ? item.deg : null;
        setPercent(posNum,
          usable && typeof item.pos === "number" ? item.pos : null);
        setText(posUnit, (usable && typeof item.pos === "number")
          ? "%" : "");
        var degText = (deg !== null) ? deg.toFixed(2) : "--";
        if (degNum.textContent !== degText) degNum.textContent = degText;

        /* 滑块值：拖动/待发窗口内不写 slider.value；其余时候跟随服务端
         * target（无目标回落 pos）。 */
        var now = Date.now();
        var want = (drag !== null) ? drag
          : (pending !== null && now < pendingUntil) ? pending : null;
        if (want === null) {
          var follow = (usable && typeof item.target === "number")
            ? item.target
            : (usable && typeof item.pos === "number" ? item.pos
               : Number(slider.value));
          if (Number(slider.value) !== follow) slider.value = String(follow);
        }
        setPercent(targetNum, want !== null ? want
          : (usable && typeof item.target === "number" ? item.target : null));
        syncBand(Number(slider.value));

        /* 提示：故障/状态说明优先（停用项服务端发 text="已停用"）。 */
        var hint2 = item.text || "";
        if (!item.ready) {
          hint2 = hint2 || "未配置/已停用（服务端 config 的 dosing.valve）";
        } else if (!item.online) {
          hint2 = "从站失联（485 无应答）";
        } else if (!hint2) {
          hint2 = typeof item.target === "number"
            ? "拖动滑块设定目标开度（0%~100% ⇔ 0°~90°）"
            : "无目标（拖动滑块设定）";
        }
        setText(hint, hint2);

        /* 置灰：未配置 / 离线 / 控制闸（未连接·自动模式·权限）。 */
        slider.disabled = !usable || !!blockedReason;
      },
    };
  }

  function mountPage(host, ctx) {
    var store = HSF.store;
    var unsubs = [];
    var timers = [];

    /* ---- 顶部横幅（恒占位） ---- */
    var gate = HSF.el("div.valve-gate", { text: " " });

    /* ---- 卡片网格 ---- */
    var cards = [];
    var grid = HSF.el("div.valve-grid");
    for (var i = 0; i < VALVE_COUNT; i++) {
      var card = makeValveCard(i, requestControl);
      cards.push(card);
      grid.appendChild(card.root);
    }

    /* ---- 智能执行器区块（2026-12-02；有 count 才显示） ---- */
    var svCards = [];
    var svGrid = HSF.el("div.sv-grid");
    var svSection = HSF.el("div.sv-section.hidden", null, [
      HSF.el("div.valve-head", null, [
        HSF.el("span.page-head-sub.caption",
               { text: "FC06 写目标阀位（0%~100%）· 行程期间滑块不被拉回" }),
      ]),
      svGrid,
    ]);

    /* ---- 加药调节阀区块（2026-12-03；单台常驻——未配置也留卡给提示） ---- */
    var dvCard = makeDosingCard(dvScheduleSend);
    var dvSection = HSF.el("div.sv-section", null, [
      HSF.el("div.valve-head", null, [
        HSF.el("span.page-head-sub.caption",
               { text: "0%~100% ⇔ 0°~90° · 行程期间滑块不被拉回" }),
      ]),
      dvCard.root,
    ]);

    HSF.replaceChildren(host);
    host.appendChild(HSF.el("div.valve-page", null, [
      HSF.el("div.valve-head", null, [
        HSF.el("span.page-head-title", { text: "电动球阀" }),
        HSF.el("span.page-head-sub.caption",
               { text: VALVE_COUNT + " 路 · 1 路输出 + 2 路到位反馈" }),
      ]),
      gate, grid, svSection, dvSection,
    ]));

    function connected() {
      return !!((store.get("link") || {}).ready);
    }
    function blockedReason() {
      return HSF.controlBlockedReason(
        ctx.canPerm(HSF.app.PERM.DEVICE_CONTROL));
    }

    /* ---- 横幅统一入口：有文案上色、无文案透明占位（布局恒定）。 ---- */
    function setGate(text) {
      text = text || "";
      gate.textContent = text || " ";
      gate.classList.toggle("alert", !!text);
    }

    /* ---- 控制（三态终态；按服务端处置结果给不同文案） ---- */
    function requestControl(index, wantOn) {
      var reason = blockedReason();
      if (reason) {
        HSF.statusMessage("禁止操作：" + reason);
        return;
      }
      var card = cards[index];
      var name = card.nameText();
      HSF.statusMessage(name + " → 正在" + (wantOn ? "开阀" : "关阀") + "…");
      HSF.api.valveControl({ index: index, on: !!wantOn })
        .then(function (doc) {
          if (doc && doc.ok) {
            var result = doc["v" + index + "_cmdResult"];
            var text = VALVE_CMD_TEXT[result] || "命令已受理";
            HSF.statusMessage(name + " " + text);
          } else {
            HSF.statusMessage(name + " 操作失败：" +
              ((doc && doc.err) || "未知原因"));
          }
          renderAll();
        });
    }

    /* ---- 告警（服务端判，客户端只复述） ---- */
    function onAlarm(doc) {
      if (!doc || doc.kind !== "valve") return;
      var name = doc.source || "阀";
      var text = doc.text || "";
      if (doc.level === "clear") {
        HSF.statusMessage(name + " 已恢复：" + text);
      } else {
        HSF.statusMessage(name + " 告警：" + text);
        /* 顶部横幅留一条最近的告警（不清除，直到下一条覆盖）。 */
        setGate("⚠ " + name + "：" + text);
      }
    }

    /* ---- 智能执行器：发送器（input/change 共用 250ms 去抖 ⇒ 一帧 POST） */
    var svSenders = {};
    function svScheduleSend(index) {
      if (!svSenders[index]) {
        svSenders[index] = HSF.debounce(function () {
          svRequestControl(index);
        }, 250);
      }
      svSenders[index]();
    }

    function svRequestControl(index) {
      var card = svCards[index];
      if (!card) return;
      var value = Number(card.sliderNode().value);
      if (!isFinite(value) || value < 0 || value > 100) return;
      var reason = blockedReason();
      if (reason) {
        HSF.statusMessage("禁止操作：" + reason);
        return;
      }
      var name = card.nameText();
      card.markSent(value);                 /* 3s 免拉回窗口从发送起算 */
      HSF.statusMessage(name + " → 目标开度 " + value.toFixed(1) + "%…");
      HSF.api.smartValveControl({ index: index, pos: value })
        .then(function (doc) {
          if (doc && doc.ok) {
            HSF.statusMessage(name + " 命令已受理（目标 " +
              value.toFixed(1) + "%）");
          } else {
            card.clearPending();            /* 没生效 ⇒ 滑块回服务端真值 */
            HSF.statusMessage(name + " 操作失败：" +
              ((doc && doc.err) || "未知原因"));
          }
          renderSmart();
        });
    }

    /* ---- 智能执行器：按 count 建卡 + 刷新（有 count 才显示整块） ---- */
    function ensureSvCards(count) {
      count = Math.max(0, Math.min(count | 0, 32));
      while (svCards.length > count) {
        svGrid.removeChild(svCards.pop().root);
      }
      while (svCards.length < count) {
        var idx = svCards.length;
        var svCard = makeSmartCard(idx, svScheduleSend);
        svCards.push(svCard);
        svGrid.appendChild(svCard.root);
      }
    }

    /* [停用隐藏 2026-12-15] 服务端停用某台时发 i 项 text="已停用"（无独立
     * disabled 键）；判据统一用 text。逐卡 toggle .hidden（全局定义 =
     * display:none !important）——不移除 DOM：台数/索引与服务端 items
     * 一一对齐，重新启用后 text 变化 ⇒ 下一拍自然显示回来。 */
    function isDisabledItem(item) {
      return !!(item && String(item.text || "") === "已停用");
    }

    function renderSmart() {
      var doc = store.get("smartvalve") || {};
      var count = doc.count | 0;
      if (count <= 0) {
        /* 老服务端 / 未配置 ⇒ 整块隐藏（不留空架子）。 */
        svSection.classList.add("hidden");
        ensureSvCards(0);
        return;
      }
      svSection.classList.remove("hidden");
      ensureSvCards(count);
      /* [卡片宽度按真实台数 2026-12-11 用户「进水调节阀大小也不对」]
       * .sv-grid 原先固定 3 列 ⇒ 现场只配 1 台进水调节阀时它只占 1/3
       * 宽（窄卡里「485-B #6」挤成一团），而加药调节阀是独立卡占满宽
       * ⇒ 两个阀卡大小不一致。改为按**真实 count** 设列数：1 台占满宽
       * / 2 台各半 / >=3 台三列（CSS 媒体查询窄屏仍回落单/双列）。 */
      svGrid.style.gridTemplateColumns =
        "repeat(" + Math.min(3, Math.max(1, count)) + ", minmax(0, 1fr))";
      var reason = blockedReason();
      var items = doc.items || [];
      /* 全台停用 ⇒ 整块隐藏（不留只有标题的空架子，与桌面 teardown 同款）。 */
      var shown = 0;
      for (var i = 0; i < svCards.length; i++) {
        var svItem = items[i];
        var off = isDisabledItem(svItem);
        if (!off) shown++;
        /* 停用台隐藏整卡（含滑块/大字），重新启用自动回来。 */
        svCards[i].root.classList.toggle("hidden", off);
        svCards[i].apply(svItem, reason);
      }
      svSection.classList.toggle("hidden", shown === 0);
    }

    /* ---- 加药调节阀：发送器（input/change 共用 250ms 去抖 ⇒ 一帧 POST） */
    var dvSender = null;
    function dvScheduleSend() {
      if (!dvSender) {
        dvSender = HSF.debounce(function () {
          dvRequestControl();
        }, 250);
      }
      dvSender();
    }

    function dvRequestControl() {
      var value = Number(dvCard.sliderNode().value);
      if (!isFinite(value) || value < 0 || value > 100) return;
      var reason = blockedReason();
      if (reason) {
        HSF.statusMessage("禁止操作：" + reason);
        return;
      }
      var name = dvCard.nameText();
      dvCard.markSent(value);              /* 3s 免拉回窗口从发送起算 */
      HSF.statusMessage(name + " → 目标开度 " + value.toFixed(1) + "%…");
      HSF.api.dosingValveControl({ pos: value })
        .then(function (doc) {
          if (doc && doc.ok) {
            HSF.statusMessage(name + " 命令已受理（目标 " +
              value.toFixed(1) + "%）");
          } else {
            dvCard.clearPending();         /* 没生效 ⇒ 滑块回服务端真值 */
            HSF.statusMessage(name + " 操作失败：" +
              ((doc && doc.err) || "未知原因"));
          }
          renderDosing();
        });
    }

    function renderDosing() {
      var item = store.get("dosingvalve") || {};
      /* [停用隐藏 2026-12-15] 服务端停用该阀时发 text="已停用"（无独立
       * disabled 键）；整块隐藏（.hidden = display:none !important），
       * 重新启用后 text 变化 ⇒ 下一拍自然显示回来。 */
      var off = isDisabledItem(item);
      dvSection.classList.toggle("hidden", off);
      dvCard.apply(item, blockedReason());
    }

    /* ---- 刷新（model 是推送落地处；控制应答也经 hub 落模广播） ---- */
    function renderAll() {
      var doc = store.get("valve") || {};
      var reason = blockedReason();
      var items = doc.valves || [];
      for (var i = 0; i < VALVE_COUNT; i++) {
        cards[i].apply(items[i], reason);
      }
      if (reason) {
        setGate("控制已禁用：" + reason);
      } else {
        var unconfigured = 0;
        items.forEach(function (item) {
          if (item && !item.ready) unconfigured++;
        });
        if (unconfigured) {
          setGate(unconfigured + " 路点位未配置（服务端 config 的 " +
                  "valves.items 里补 module/do/openDi/closeDi 即可启用）");
        } else {
          setGate("");
        }
      }
    }

    unsubs.push(store.on("valve", renderAll));
    unsubs.push(store.on("alarm", onAlarm));
    unsubs.push(store.on("link", renderAll));
    unsubs.push(store.on("mode", renderAll));
    /* 智能执行器：事件驱动 + 闸变化（模式/链路）也重绘（置灰跟随）。 */
    unsubs.push(store.on("smartvalve", renderSmart));
    unsubs.push(store.on("link", renderSmart));
    unsubs.push(store.on("mode", renderSmart));
    /* 加药调节阀：事件驱动 + 闸变化（模式/链路）也重绘（置灰跟随）。 */
    unsubs.push(store.on("dosingvalve", renderDosing));
    unsubs.push(store.on("link", renderDosing));
    unsubs.push(store.on("mode", renderDosing));

    /* 入页拉一次快照（不依赖周期推送的首帧时机）。 */
    if (connected()) {
      HSF.api.valveSnapshot().then(function () { renderAll(); });
      HSF.api.smartValveSnapshot().then(function () { renderSmart(); });
      HSF.api.dosingValveSnapshot().then(function () { renderDosing(); });
    }
    timers.push(setInterval(function () {
      renderAll();
      renderSmart();
      renderDosing();
    }, 500));                                    /* 兜底重绘（同值早退） */

    renderAll();
    renderDosing();
    void ctx;

    activeUnmount = function () {
      timers.forEach(function (t) { clearInterval(t); });
      timers = [];
      unsubs.forEach(function (off) { off(); });
      unsubs = [];
    };
  }
})();
