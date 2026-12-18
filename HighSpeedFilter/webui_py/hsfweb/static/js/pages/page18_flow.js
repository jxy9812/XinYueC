/* -*- coding: utf-8 -*-
 * 页 18 流量：电磁流量计 + 加药流量计（K24）+ 泵控制 + 流量实时趋势。
 *
 * [2026-12-07 泵支持两台] 服务端 HSF_PUMP_COUNT=2（index0=进水泵 DO6、
 * index1=加药搅拌泵 DO10，都是数字量模块的 IO 直控 DO）⇒ 本页泵卡每组
 * 一台（标题随服务端下发的 item.name）；0x0114 控制载荷带 index 逐台发。
 *
 * [2026-11-22 页 6 拆分] 原页 6「水质监测」一页看完流量计 + 浊度×2 +
 * 进水泵；按用户口径拆成：
 *   · 页 6「水质」= page06.js：浊度×2（含水温）+ 浊度趋势；
 *   · 页 18「流量」= 本文件：电磁流量计 + 进水泵 + 流量趋势。
 * 页号**追加末尾**（16 是 Web 设置保留槽位、17 是相机），绝不重排既有页。
 * **C 端未拆**（HsfPages.c 仍把三样放在一页）⇒ 跨端页数/页名差异是已知项。
 *
 * [对齐参考 pages_monitor.WaterPage 的流量计/泵段，逐项移植]：
 *   · 流量计卡「电磁流量计 · LD 系列」：瞬时流量/瞬时流速/正向累积/
 *     反向累积（单位随服务端单位码）+ 右下报警文案（中文：
 *     空管→上限→下限→系统，后端已拼好 alarmText；正常=绿、报警=红）；
 *   · 进水泵卡：启动/停止（POST /api/pump/control，应答整帧回显落地）；
 *     状态文案 运行（输出已开）/停止（输出已关）/未就绪；**必须注明
 *     「仅有输出、无运行反馈」**；已在该状态的那一侧按钮置灰；
 *   · 实时趋势：瞬时流量/瞬时流速/正向累积/反向累积**四序列**（同一拍
 *     一起喂点；「图例」多选控制显示哪些曲线，缺省全选）；刷新下拉缺省
 *     2.0s（本机有存档优先）。
 *
 * [按侧择优] 后端 model 已按「优先 B 侧 + 兜底 A 侧」择优导出——前端
 * 只读择优结果（flowmeter.fresh=false ⇒ "未收到流量计数据…"）。
 *
 * [加药流量计 · K24 卡 2026-12-03] 电磁流量计卡之后新增（同一页不新页）：
 *   · 主读数行：瞬时流量（单位随 K24 单位码）/ 平均流速 / 计量值 / 班累 /
 *     总累；
 *   · 参数行：单价 / 单位 / 系数 / 校正脉冲 / 时间戳（本地格式化）/
 *     时间单位；
 *   · 设备信息行：产品/硬件/软件信息（小字，K24-xxxx-xxxx / 8 位十六进制）；
 *   · 离线/停用/无数据显示 "--"（不拿 0 冒充）；停用显示「已停用」；
 *   · 数据源 = TOPIC_DOSING_FLOW_STATUS（SSE dosingflow 事件）+ 入页
 *     POST /api/dosing-flow/snapshot（0x011F 现读）。**只读**：不提供
 *     清零/改单价等写控制。
 */
(function () {
  "use strict";
  var HSF = (window.HSF = window.HSF || {});

  var C_TEXT = "var(--text)";
  var C_SUB = "var(--text-secondary)";
  var C_OK = "var(--ok)";
  var C_FAULT = "var(--fault)";
  var C_OFFLINE = "var(--offline)";
  var C_STOP = "var(--text-secondary)";   /* 停止态（参考 #37474F 灰蓝档） */

  function setText(node, text) {
    text = String(text == null ? "" : text);
    if (node.textContent !== text) node.textContent = text;
  }

  /* 累计量显示小数位取**本机偏好**（prefs.cumDecimals，0~3，缺省 3；
   * 2026-12-02 用户口径：服务端/协议不加键）。瞬时流量/流速不走这里。 */
  function cumText(v) {
    return (typeof v === "number" && isFinite(v))
      ? v.toFixed(HSF.prefs.cumDecimals()) : "--";
  }

  var activeUnmount = null;

  HSF.router.register(18, {
    title: "流量",
    topics: function () {
      var t = (HSF.registry && HSF.registry.pageTopics &&
               HSF.registry.pageTopics["18"]) || [];
      /* 缺省 = TOPIC_FLOWMETER_STATUS(0x00010004) + TOPIC_PUMP_STATUS(0x0001000A)
       * + TOPIC_DOSING_FLOW_STATUS(0x0001000E)（加药流量计卡，2026-12-03） */
      return t.length ? t : [0x00010004, 0x0001000A, 0x0001000E];
    },
    mount: function (host, ctx) { mountPage(host, ctx); },
    unmount: function () {
      if (activeUnmount) { activeUnmount(); activeUnmount = null; }
    },
  });

  function mountPage(host, ctx) {
    var store = HSF.store;
    var unsubs = [];
    var timers = [];

    /* ---- 流量计卡 ---- */
    /* [字号 2026-11-14] 逐值照参考端 FlowMeter 页（pages_monitor.py:2018-
     * 2023）：主读数 28 / 流速 24 / 正向 24 / 反向 22。 */
    var flowBlocks = {
      flow: HSF.statBlock("瞬时流量", "m³/h", 28),
      speed: HSF.statBlock("瞬时流速", "m/s", 24),
      fwd: HSF.statBlock("正向累积", "m³", 24),
      rev: HSF.statBlock("反向累积", "m³", 22),
      /* [产水量/清洗量 2026-12-01 用户「电磁流量计卡片中增加显示」] */
      prod: HSF.statBlock("产水量", "m³", 24),
      clean: HSF.statBlock("清洗量", "m³", 24),
    };
    var flowAlarm = HSF.el("div.flow-alarm", { text: "--" });
    var flowRow = HSF.el("div.water-flow-grid", null, [
      flowBlocks.flow.root, flowBlocks.speed.root,
      flowBlocks.fwd.root, flowBlocks.rev.root, flowAlarm]);
    /* [产水量/清洗量 2026-12-01] 第二行两个数值块（4 个读数已占满
     * 第一行；与桌面 FlowPage 同口径）。 */
    var flowRow2 = HSF.el("div.water-flow-grid", null, [
      flowBlocks.prod.root, flowBlocks.clean.root]);
    var flowNote = HSF.el("div.card-note.hidden");
    var flowCard = HSF.el("div.card", null, [
      HSF.el("div.card-title", { text: "电磁流量计 · LD 系列" }),
      flowRow, flowRow2, flowNote]);

    /* ---- 加药流量计 · K24 卡（2026-12-03；只读） ---- */
    var df = {
      instant: HSF.statBlock("瞬时流量", "L", 24),
      avg: HSF.statBlock("平均流速", "L/min", 22),
      dose: HSF.statBlock("计量值", "L", 22),
      shift: HSF.statBlock("班累", "L", 22),
      total: HSF.statBlock("总累", "L", 22),
    };
    var dfState = HSF.el("span.valve-badge", { text: "--" });
    var dfHead = HSF.el("div.valve-top", null, [
      HSF.el("span.valve-dot"),
      HSF.el("span.valve-name", { text: "加药流量计 · K24" }),
      dfState,
    ]);
    var dfRow1 = HSF.el("div.water-flow-grid", null, [
      df.instant.root, df.avg.root, df.dose.root,
      df.shift.root, df.total.root]);
    /* 参数行：单价 / 单位 / 系数 / 校正脉冲 / 时间戳 / 时间单位（六对
     * cfg-pair，窄屏自然折行）。 */
    function dfPair(label, valueNode, id) {
      if (id) valueNode.setAttribute("data-df-" + id, "1");
      return HSF.el("span.cfg-pair", null, [
        HSF.el("span.lbl", { text: label }), valueNode]);
    }
    var dfParamRow = HSF.el("div.form-row", null, [
      dfPair("单价", HSF.el("span", { text: "--" }), "price"),
      dfPair("单位", HSF.el("span", { text: "--" }), "unit"),
      dfPair("系数", HSF.el("span", { text: "--" }), "coef"),
      dfPair("校正脉冲", HSF.el("span", { text: "--" }), "pulse"),
      dfPair("时间戳", HSF.el("span", { text: "--" }), "ts"),
      dfPair("时间单位", HSF.el("span", { text: "--" }), "tunit"),
    ]);
    /* 设备信息行（小字）：产品 / 硬件 / 软件 + 站号总线注。 */
    var dfInfo = HSF.el("div.caption", { text: "" });
    var dfNote = HSF.el("div.card-note.hidden");
    var dfCard = HSF.el("div.card", null, [
      dfHead, dfRow1, dfParamRow, dfInfo, dfNote]);

    /* ---- 进水泵卡（2026-12-07 支持两台：index0=进水泵 DO6、
     * index1=加药搅拌泵 DO10；服务端 HSF_PUMP_COUNT=2，0x0114 带_index）----
     * 每台一组标题+按钮+状态行；count<2 时第 2 组显示「未配置」且整组
     * 灰掉（服务端没装配不编造）。 */
    var PUMP_SLOTS = [0, 1];
    function makePumpGroup(index) {
      var title = HSF.el("div.card-title", { text: "进水泵" });
      var btnOn = HSF.el("button.btn", {
        type: "button", text: "启动",
        onclick: function () { requestPump(index, true); },
      });
      var btnOff = HSF.el("button.btn", {
        type: "button", text: "停止",
        onclick: function () { requestPump(index, false); },
      });
      var btnRow = HSF.el("div.pump-btns", null, [btnOn, btnOff]);
      var state = HSF.el("div.pump-state", { text: "--" });
      return { index: index, title: title, btnOn: btnOn, btnOff: btnOff,
               state: state,
               root: HSF.el("div.pump-group", null,
                            [title, btnRow, state]) };
    }
    var pumpGroups = PUMP_SLOTS.map(function (i) { return makePumpGroup(i); });
    var pumpNote = HSF.el("div.caption",
      { text: "现场仅有接触器输出、无运行反馈点：此处显示的是" +
              "输出命令状态，不代表泵确实在转。" });
    var pumpCard = HSF.el("div.card", null,
      pumpGroups.map(function (g) { return g.root; }).concat([pumpNote]));

    /* ---- 趋势卡（流量计四序列；缺省 2s，本机有存档优先） ---- */
    var trend = HSF.trendCard([
      { key: "flow", name: "瞬时流量" },
      { key: "speed", name: "瞬时流速" },
      { key: "fwd", name: "正向累积" },
      { key: "rev", name: "反向累积" },
      /* [2026-12-01] 产水量/清洗量长期累计曲线（与首页/历史同源）。 */
      { key: "prod", name: "产水量" },
      { key: "clean", name: "清洗量" },
    ], "trendSampleMs", 2000, "normalized");
    /* [后台趋势 2026-11-24] 把离开本页期间继续采到的历史灌回来。 */
    HSF.trendHistory.seed(trend.chart, "flow");
    var trendHint = trend.hint;

    var bottom = HSF.el("div.water-bottom", null, [flowCard, pumpCard]);
    HSF.replaceChildren(host);
    host.appendChild(HSF.el("div.water-page", null, [
      HSF.el("div.water-head", null, [
        HSF.el("span.page-head-title", { text: "流量" }),
        HSF.el("span.page-head-sub.caption",
               { text: "电磁流量计 · 加药流量计 · 进水泵" }),
      ]),
      bottom, dfCard, trend.card,
    ]));

    function connected() {
      return !!((store.get("link") || {}).ready);
    }
    function blockedReason() {
      return HSF.controlBlockedReason(
        ctx.canPerm(HSF.app.PERM.DEVICE_CONTROL));
    }

    /* ---- 泵控制（逻辑全在服务端；应答整帧回显落地） ----
     * [2026-12-07 两台] index 0=进水泵 / 1=加药搅拌泵，载荷带 index 发上游
     * （0x0114 逐台）。 */
    var pumpBusy = false;
    function requestPump(index, wantOn) {
      var reason = blockedReason();
      if (reason) {
        HSF.statusMessage("禁止操作：" + reason);
        return;
      }
      if (pumpBusy) return;
      pumpBusy = true;
      var label = index === 1 ? "加药搅拌泵" : "进水泵";
      HSF.statusMessage(label + " → 正在" + (wantOn ? "启动" : "停止") + "…");
      HSF.api.pumpControl({ index: index, on: !!wantOn }).then(function (doc) {
        pumpBusy = false;
        if (doc && doc.ok) {
          HSF.statusMessage(label + "：" + (wantOn ? "已启动" : "已停止"));
        } else {
          HSF.statusMessage(label + "操作失败：" +
            ((doc && doc.err) || "未知原因"));
        }
        renderAll();
      });
    }

    /* ==================================================================
     *                          渲染
     * ================================================================== */

    var lastFlowMs = 0;

    function setNote(node, text) {
      text = String(text || "");
      if (node.textContent !== text) node.textContent = text;
      node.classList.toggle("hidden", !text);
    }

    function renderFlow() {
      var st = store.get("flowmeter") || {};
      var units = { flow: "m³/h", speed: "m/s", fwd: "m³", rev: "m³",
                    prod: "m³", clean: "m³" };
      if (!st.fresh) {
        Object.keys(flowBlocks).forEach(function (k) {
          flowBlocks[k].set("--", C_TEXT, units[k]);
        });
        setText(flowAlarm, "--");
        flowAlarm.style.color = C_SUB;
        setNote(flowNote, "未收到流量计数据（服务端未装配 / 从站失联）");
        return;
      }
      setNote(flowNote, "");
      flowBlocks.flow.set(typeof st.flow === "number"
        ? st.flow.toFixed(2) : "--", C_TEXT, st.flowUnitText || "?");
      flowBlocks.speed.set(typeof st.speed === "number"
        ? st.speed.toFixed(3) : "--", C_TEXT, "m/s");
      /* [累计量 3 位小数 2026-12-02] 积算单位已改 0.001m³。
       * [显示位数可配 2026-12-02] 正/反累计与产水/清洗量按本机偏好
       * （页 13「累计显示小数位」）显示；瞬时流量仍固定 2 位。 */
      flowBlocks.fwd.set(cumText(st.forwardTotal), C_TEXT,
                         st.totalUnitText || "?");
      flowBlocks.rev.set(cumText(st.reverseTotal), C_TEXT,
                         st.totalUnitText || "?");
      /* [产水量/清洗量 2026-12-01] 缺键（老服务端/该侧无数据）⇒ "--"，
       * 不拿 0 冒充（与首页流量计卡同一口径）。 */
      flowBlocks.prod.set(cumText(st.produceTotal), C_TEXT,
                          st.totalUnitText || "?");
      flowBlocks.clean.set(cumText(st.cleanTotal), C_TEXT,
                           st.totalUnitText || "?");
      var ok = (st.alarms || 0) === 0;
      setText(flowAlarm, ok ? "正常" : ("报警: " + (st.alarmText || "--")));
      flowAlarm.style.color = ok ? C_OK : C_FAULT;
    }

    function renderPump() {
      var st = store.get("pump") || {};
      var reason = blockedReason();
      var items = st.items || [];
      var has = !!(st.fresh && st.count > 0);
      pumpGroups.forEach(function (g) {
        var item = has ? items[g.index] : null;
        var name = item && item.name;
        if (name) setText(g.title, name);
        else if (g.index === 1) setText(g.title, "加药搅拌泵");
        else setText(g.title, "进水泵");
        if (!has || !item) {
          /* count<2 = 服务端没装配这台（老服务端只装进水泵）⇒ 「未配置」
           * 整组灰掉，不编造、不给可点的假象。 */
          setText(g.state, "未配置");
          g.state.style.color = C_OFFLINE;
          g.btnOn.disabled = true;
          g.btnOff.disabled = true;
          return;
        }
        var on = !!item.on;
        var ready = !!item.ready;
        var text, color;
        if (!ready) {
          text = "未就绪"; color = C_OFFLINE;
        } else if (on) {
          text = "运行（输出已开）"; color = C_OK;
        } else {
          text = "停止（输出已关）"; color = C_STOP;
        }
        setText(g.state, text);
        g.state.style.color = color;

        var can = ready && !reason && !pumpBusy;
        /* 已是该状态的那一侧置灰（服务端也幂等，但界面不给可点的假象）。 */
        g.btnOn.disabled = !can || on;
        g.btnOff.disabled = !can || !on;
      });
    }

    /* ---- 加药流量计渲染（K24；离线/停用/无数据 → "--"，不拿 0 冒充） ---- */
    var dfStateColors = {
      ok: C_OK, off: C_OFFLINE, stop: C_STOP, fault: C_FAULT,
    };
    function dfSetParam(id, text) {
      var node = dfParamRow.querySelector('[data-df-' + id + '="1"]');
      if (node && node.textContent !== text) node.textContent = text;
    }
    function renderDosing() {
      var st = store.get("dosingflow") || {};
      /* [2026-12-14 用户「禁用的时候不显示这个卡片」] 停用/未装配 ⇒ 整卡
       * 隐藏（重新启用自动回来）；其余状态照常。 */
      dfCard.style.display = st.disabled ? "none" : "";
      /* 徽标：停用（服务端权威态）> 离线/无数据 > 在线正常。 */
      var badgeText, badgeColor;
      if (st.disabled) {
        badgeText = "已停用"; badgeColor = dfStateColors.stop;
      } else if (!st.fresh || !st.online) {
        badgeText = st.fresh ? "离线" : "无数据";
        badgeColor = dfStateColors.off;
      } else {
        badgeText = "在线"; badgeColor = dfStateColors.ok;
      }
      if (dfState.textContent !== badgeText) dfState.textContent = badgeText;
      dfState.style.backgroundColor = badgeColor;
      var usable = !!(st.fresh && st.online);
      /* 主读数行：单位随 K24 单位码（服务端给的 unitText）。 */
      var unit = st.unitText || "?";
      /* [2026-12-15 对外展示统一 L/h] 流速寄存器按 timeUnit 解读：分钟档
       * ×60、小时档原值；累计量（体积 L）与参数不动。 */
      var flowMul = st.timeUnit === 0 ? 60 : 1;
      df.instant.set(usable && typeof st.instant === "number"
        ? (st.instant * flowMul).toFixed(3) : "--", C_TEXT, usable ? "L/h" : "");
      df.avg.set(usable && typeof st.avg === "number"
        ? (st.avg * flowMul).toFixed(2) : "--", C_TEXT, "L/h");
      df.dose.set(usable && typeof st.dose === "number"
        ? st.dose.toFixed(3) : "--", C_TEXT, unit);
      df.shift.set(usable && typeof st.shift === "number"
        ? st.shift.toFixed(3) : "--", C_TEXT, unit);
      df.total.set(usable && typeof st.total === "number"
        ? st.total.toFixed(3) : "--", C_TEXT, unit);
      /* 参数行：单价/单位/系数/脉冲/时间戳/时间单位。 */
      dfSetParam("price", usable && typeof st.price === "number"
        ? st.price.toFixed(2) : "--");
      dfSetParam("unit", usable ? (st.unitText || "--") : "--");
      dfSetParam("coef", usable && typeof st.coefficient === "number"
        ? st.coefficient.toFixed(3) : "--");
      dfSetParam("pulse", usable && typeof st.pulse === "number"
        ? String(st.pulse) : "--");
      dfSetParam("ts", usable ? (st.timestampText || "--") : "--");
      dfSetParam("tunit", usable ? (st.timeUnitText || "--") : "--");
      /* 设备信息行（小字）：产品/硬件/软件 + 站号/总线。 */
      var info = "";
      if (usable) {
        info = "产品 " + (st.product || "--") + " · 硬件 " +
          (st.hardware || "--") + " · 软件 " + (st.software || "--");
        if (st.bus) info += " · 485-" + String(st.bus).toUpperCase();
        if (typeof st.unitId === "number" && st.unitId > 0) {
          info += " #" + st.unitId;
        }
      }
      setText(dfInfo, info);
      /* 状态说明：服务端 text（停用/故障原因）优先。 */
      setNote(dfNote, usable ? (st.text || "") : (st.text || ""));
    }

    function renderAll() {
      renderFlow();
      renderPump();
      renderDosing();
      trendFeed();
      setText(trendHint, trend.chart.isFollowing()
        ? "" : "视口已接管：追点继续、窗口暂停右移");
    }

    /** 流量推送判重 + 节流（stream="flow"；四序列同一拍进图）。 */
    function trendFeed() {
      var fm = store.get("flowmeter") || {};
      if (fm.fresh && typeof fm.flow === "number" && fm.updatedMs &&
          fm.updatedMs !== lastFlowMs) {
        var fmMs = Date.now();          /* 数据点用墙上钟（见 trendchart 头注） */
        if (trend.chart.acceptSample(fmMs, "flow")) {
          lastFlowMs = fm.updatedMs;
          /* append 自行过滤 null/非数（缺字段的序列只是这一点没有）。 */
          trend.chart.append("flow", fmMs, fm.flow);
          trend.chart.append("speed", fmMs, fm.speed);
          trend.chart.append("fwd", fmMs, fm.forwardTotal);
          trend.chart.append("rev", fmMs, fm.reverseTotal);
          trend.chart.append("prod", fmMs, fm.produceTotal);
          trend.chart.append("clean", fmMs, fm.cleanTotal);
        }
      }
    }

    ["flowmeter", "pump", "dosingflow", "link", "mode"].forEach(function (kind) {
      unsubs.push(store.on(kind, renderAll));
    });
    unsubs.push((function () {
      var f = function () { renderAll(); };
      window.addEventListener("resize", f);
      return function () { window.removeEventListener("resize", f); };
    })());

    /* 入页拉一次快照（不依赖周期推送的首帧时机）。 */
    if (connected()) {
      HSF.api.flowmeterSnapshot().then(function () { renderAll(); });
      HSF.api.pumpSnapshot().then(function () { renderAll(); });
      HSF.api.dosingFlowSnapshot().then(function () { renderAll(); });
    }
    timers.push(setInterval(renderAll, 500));   /* 兜底重绘（同值早退） */

    renderAll();

    activeUnmount = function () {
      timers.forEach(function (t) { clearInterval(t); });
      timers = [];
      unsubs.forEach(function (off) { off(); });
      unsubs = [];
      trend.chart.destroy();
    };
  }
})();
