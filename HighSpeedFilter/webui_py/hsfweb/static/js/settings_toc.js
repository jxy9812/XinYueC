/* -*- coding: utf-8 -*-
 * 设置页共用「卡片目录」工厂（2026-11-30 二级折叠目录）。
 *
 * [服务对象] 页 14 远端设置（原有平铺目录改造）与页 13 本地设置（新增
 * 目录）——两页一份工厂，避免各写一份拼漂。
 *
 * [结构] 一级 = 功能分组按钮（点击展开/收起，只影响自己组）；二级 =
 * 卡片按钮（点击走调用方给的 onJump 定位）。**默认全收起**（初始所有
 * 二级 hidden），展开态存内存 Set（不入偏好——目录展开是页内临时态，
 * 不该跨会话记）。
 *
 * [一级直达 2026-12-03] 组**恰好一个卡**且组名==该卡去括号短名 ⇒ 该组
 * 渲染成一级直达按钮（文本=组名，无 ▸/▾、无折叠、点击直接跳卡）；直达
 * 按钮记进 childButtons[卡号] ⇒ scrollspy 照常点亮（它永远可见）。其它
 * 单卡组（组名≠卡名）与全部多卡组保持折叠原样——两页既有组一个不变。
 *
 * [三级小节 2026-12-01] 卡内小节标题元素（.sec-title = 自动模式配置卡的
 * 模式块（动态 modeName）/按钮灯闪烁/自动循环；.press-cfg-dev-title =
 * 采集配置卡的四传感器块）自动收**第三级**进目录：有小节的卡，二级
 * 按钮改「span.toc-arrow（▸/▾，点击只展开/收起该卡三级容器，不跳卡）+
 * span 文本（点其余区域仍跳卡）」；三级按钮
 * button.settings-toc-btn.child.sub 点击定位到**小节本身**。**三级默认
 * 收起**（容器初始 hidden），展开态同款存内存 Set（键 = 卡 label）。
 * 没有小节标题元素的卡不出三级（按钮结构与 2026-11-30 版一致）——
 * 页 13 的卡没有这类元素 ⇒ 自然零三级。
 *
 * [样式复用] root = nav.settings-toc、二级按钮复用 .settings-toc-btn
 * （theme.css @media (min-width:1100px) 段），缩进走 .settings-toc-btn.child
 * 的 padding-left:18px；一级按钮 .settings-toc-group 同段新增。窄屏
 * (<1100px) 隐藏目录仍由既有 CSS 规则（.settings-toc { display:none }
 * 基础态 + 媒体查询覆盖）兜底，工厂内再按 opts.minWidth 同步一份
 * setVisible（双保险，口径同值 1100）。
 *
 * [匹配不到的卡] 归入「其它」组放最后（组顺序 = 调用方 groups 顺序，
 * 其它组恒殿后）——调用方补卡忘了登记分组时目录不会丢卡。
 */
(function () {
  "use strict";
  var HSF = (window.HSF = window.HSF || {});

  /**
   * 建一个二级折叠卡片目录。
   *
   * @param opts.cards  [{label, card, ...}] 卡片清单（顺序 = 页面卡片顺序；
   *                    card 元素本身由调用方持有，这里只存引用）
   * @param opts.groups [[组名, [卡片 label...]], ...] 分组映射（按卡片
   *                    label **精确**匹配，不依赖 cards 顺序）
   * @param opts.onJump (card, idx, item) => void  二级按钮点击回调（页面
   *                    提供滚动定位逻辑）；三级按钮也经它借调用方跳卡链路
   *                    （clickGuard 等），第一实参给 secEl、idx 仍给卡号
   *                    ⇒ 既有两页的 (card, idx) 回调零改动
   * @param opts.host   滚动宿主元素（.page-host；三级小节定位用它把滚动
   *                    细化到小节本身——二级跳卡仍走调用方 onJump）
   * @param opts.minWidth 目录可见的最小视口宽（缺省 1100，与 theme.css
   *                    媒体查询同值）
   * @return {root, groups, applyCurrent, setVisible, childButtons}
   *   root         nav.settings-toc（含「导航」标题）
   *   groups       [{name, button, kids, buttons}]（buttons = 该组二级按钮，
   *                按 cards 下标升序）
   *   applyCurrent(idx)  高亮第 idx 张卡的二级按钮——**只高亮可见按钮**
   *                （组收起时不硬点亮看不见的按钮）；aria-current 同步
   *   setVisible(on)     整体显隐（窄屏由媒体查询与 opts.minWidth 自动驱动）
   *   childButtons       按卡片下标排列的全部二级按钮（调用方 scrollspy 用）
   */
  function buildSettingsToc(opts) {
    opts = opts || {};
    var cards = opts.cards || [];
    var groupsDef = opts.groups || [];
    var onJump = (typeof opts.onJump === "function") ? opts.onJump : null;
    var minWidth = (typeof opts.minWidth === "number") ? opts.minWidth : 1100;

    /* 展开组名集合；**初始空 = 默认全收起**。 */
    var _expanded = new Set();
    /* [三级] 小节展开态集合（键 = 卡 label）；**初始空 = 三级默认全收起**
     * （与组同款口径：页内临时态，不入偏好、不跨会话记）。 */
    var _subsExpanded = new Set();

    var root = HSF.el("nav.settings-toc", { "aria-label": "设置导航" }, [
      HSF.el("div.card-title.settings-toc-title", { text: "导航" }),
    ]);

    /* ---- 分组：按卡片 label 精确匹配；匹配不到归「其它」组放最后 ---- */
    var taken = new Array(cards.length);
    for (var t = 0; t < taken.length; t++) taken[t] = false;
    var plan = [];
    groupsDef.forEach(function (g) {
      var name = String(g && g[0] != null ? g[0] : "").trim();
      var labels = (g && g[1]) || [];
      var idxs = [];
      cards.forEach(function (it, i) {
        if (!taken[i] && labels.indexOf(it.label) >= 0) {
          taken[i] = true;
          idxs.push(i);
        }
      });
      if (idxs.length) plan.push({ name: name, idxs: idxs });
    });
    var others = [];
    cards.forEach(function (it, i) {
      if (!taken[i]) others.push(i);
    });
    if (others.length) plan.push({ name: "其它", idxs: others });

    var childButtons = new Array(cards.length);
    /* 全部三级按钮（按卡序；applyCurrent/setActiveSub 收口高亮用，不对外）。 */
    var subButtons = [];
    var groups = [];

    function applyGroupOpen(g, open) {
      if (open) _expanded.add(g.name);
      else _expanded.delete(g.name);
      g.button.textContent = (open ? "▾ " : "▸ ") + g.name;
      g.button.setAttribute("aria-expanded", open ? "true" : "false");
      g.kids.classList.toggle("hidden", !open);
    }

    /* [三级展开/收起] 只动这一张卡的三级容器（.hidden 类），箭头字符与
     * aria-expanded 同步；展开态记 _subsExpanded（键 = 卡 label）。 */
    function toggleSubs(label, btn, arrow, wrap) {
      var open = !_subsExpanded.has(label);
      if (open) _subsExpanded.add(label);
      else _subsExpanded.delete(label);
      btn.setAttribute("aria-expanded", open ? "true" : "false");
      arrow.textContent = open ? "▾" : "▸";
      wrap.classList.toggle("hidden", !open);
    }

    /* [三级点击后的立即高亮] 只亮小节、清二级的 active/aria-current（同一
     * 时刻只有一个 current）；随后滚动 spy 收口时由 applyCurrent 统一接管
     * （与二级点击高亮的存活期同口径）。 */
    function setActiveSub(btn) {
      childButtons.forEach(function (b) {
        if (!b) return;
        b.classList.remove("active");
        b.removeAttribute("aria-current");
      });
      subButtons.forEach(function (sb) {
        var on = sb === btn;
        sb.classList.toggle("active", on);
        if (on) sb.setAttribute("aria-current", "true");
        else sb.removeAttribute("aria-current");
      });
    }

    /* [三级定位] 先走调用方 onJump 借「跳卡」链路的既有副作用（page13/14
     * 的回调签名都是 (card, idx) 且只消费 idx ⇒ tocGo 落卡顶 + clickGuard
     * 抑制滚动 spy 抢高亮），随后工厂把滚动**细化到小节本身**、把高亮落到
     * 三级按钮上——第一实参给 secEl（小节元素），既有两页零改动。 */
    function jumpToSection(secEl, cardIdx, sec, btn) {
      if (onJump) onJump(secEl, cardIdx, sec);
      setActiveSub(btn);
      var hostEl = opts.host;
      if (!hostEl || typeof secEl.getBoundingClientRect !== "function") {
        if (secEl && typeof secEl.scrollIntoView === "function") {
          secEl.scrollIntoView({ block: "start" });
        }
        return;
      }
      /* 与调用方 tocGo 同款偏移口径（顶端留 10px，不被上内边距/滚动条压住）。 */
      var top = secEl.getBoundingClientRect().top -
                hostEl.getBoundingClientRect().top + hostEl.scrollTop - 10;
      if (top < 0) top = 0;
      if (typeof hostEl.scrollTo === "function") {
        hostEl.scrollTo({ top: top, behavior: "smooth" });
      } else {
        hostEl.scrollTop = top;
      }
    }

    plan.forEach(function (g) {
      /* [单组平铺 2026-12-11] `opts.flatSingle` 且**只有一个组** ⇒ 不渲染
       * 组按钮，直接把该组每张卡当二级按钮铺出来（卡片按钮走下面
       * **完整的**二级/三级逻辑：卡名 + 三级小节箭头）。
       *
       * [为什么不用「每卡一组」凑出来] 那条路会命中下面的「一级直达」
       * 规则（组名==卡名 ⇒ 直达 button.settings-toc-group，且在扫描
       * 小节**之前 return**）⇒ 卡按钮没有 toc-arrow、没有三级容器，
       * 与桌面端 SettingsToc 的单组平铺（**平铺卡片 + 保留三级**）
       * 不一致（真浏览器实测：页 19 只出 4 个直达、自动模式配置卡的
       * 9 个小节整片丢失）。 */
      var flat = !!opts.flatSingle && plan.length === 1;
      /* [一级直达 2026-12-03] 恰好一个卡且组名==该卡短名 ⇒ 该组渲染成
       * **直达按钮**：文本 = 组名（无 ▸/▾ 前缀）、无折叠容器、无隐藏二级
       * 条目，点击直接走 onJump 跳卡；样式仍用 .settings-toc-group（与
       * 折叠一级一致）。直达按钮仍记进 childButtons[卡号] ⇒ applyCurrent
       * （scrollspy/点击收口）能点亮它——它直接挂在 root 上，永远可见
       * （btnVisible 判 offsetParent，不进 hidden 容器）。识别口径（DOM）：
       * 折叠一级带 aria-expanded，直达一级不带。只有这条规则命中才直达；
       * 其它单卡组（组名≠卡名，如 账户→登录策略）保持折叠原样。 */
      var directIdx = -1;
      if (!flat && g.idxs.length === 1) {
        var only = cards[g.idxs[0]];
        if (String((only && only.label) || "").trim() === g.name) {
          directIdx = g.idxs[0];
        }
      }
      if (directIdx >= 0) {
        var dIt = cards[directIdx];
        var dBtn = HSF.el("button.settings-toc-group", {
          type: "button",
          "aria-label": "跳转到" + g.name,
        });
        dBtn.textContent = g.name;
        dBtn.addEventListener("click", function () {
          if (onJump) onJump(dIt.card, directIdx, dIt);
        });
        childButtons[directIdx] = dBtn;
        root.appendChild(dBtn);
        /* groups 条目：直达组没有 kids（无折叠容器可动）⇒ kids=null。 */
        groups.push({ name: g.name, button: dBtn, kids: null,
                      buttons: [dBtn], direct: true });
        return;
      }
      var button = null;
      if (!flat) {
        button = HSF.el("button.settings-toc-group", {
          type: "button",
          "aria-expanded": "false",
          "aria-label": "展开或收起分组" + g.name,
        });
        button.textContent = "▸ " + g.name;
      }
      /* 二级容器：**初始 hidden = 默认全收起**（.hidden = display:none
       * !important，theme.css 既有口径；测试以 offsetParent===null 判收起）。
       * [单组平铺 flatSingle] 没有组按钮可开合 ⇒ 容器**不带 hidden**，
       * 卡片按钮一进页就全可见（与桌面「单组平铺」同口径）。 */
      var kids = HSF.el("div.settings-toc-kids");
      if (!flat) kids.classList.add("hidden");
      g.idxs.forEach(function (i) {
        var it = cards[i];
        /* [三级扫描 2026-12-01] 卡内小节标题元素（.sec-title = 自动模式
         * 配置卡的模式块（动态 modeName）/按钮灯闪烁/自动循环；
         * .press-cfg-dev-title = 采集配置卡的四传感器块）。querySelectorAll
         * 按 DOM 序返回 ⇒ 选择器书写顺序不影响小节顺序；空标题丢弃；
         * **没有小节标题元素的卡不出三级**（页 13 全部卡属此类）。 */
        var secEls = (it.card && typeof it.card.querySelectorAll === "function")
          ? it.card.querySelectorAll(".sec-title, .press-cfg-dev-title") : [];
        var secs = [];
        for (var s = 0; s < secEls.length; s++) {
          var t = String(secEls[s].textContent || "").trim();
          if (t) secs.push({ text: t, el: secEls[s] });
        }

        var cb;
        if (secs.length) {
          /* 有小节的卡：按钮 = span.toc-arrow（▸/▾，点击只展开/收起该卡
           * 三级容器，stopPropagation ⇒ 不触发跳卡）+ span 文本（点按钮
           * 其余区域仍跳卡）。三级容器 div.settings-toc-subs **初始
           * hidden = 默认收起**；三级按钮 child.sub 点击定位到小节本身。 */
          cb = HSF.el("button.settings-toc-btn.child", {
            type: "button",
            "aria-label": "跳转到" + it.label,
            "aria-expanded": "false",
          });
          var arrow = HSF.el("span.toc-arrow", { text: "▸" });
          cb.appendChild(arrow);
          cb.appendChild(HSF.el("span", { text: it.label }));
          var subWrap = HSF.el("div.settings-toc-subs");
          subWrap.classList.add("hidden");
          secs.forEach(function (sec) {
            var sb = HSF.el("button.settings-toc-btn.child.sub", {
              type: "button",
              text: sec.text,
              "aria-label": "跳转到" + sec.text,
            });
            sb.addEventListener("click", function () {
              jumpToSection(sec.el, i, sec, sb);
            });
            subWrap.appendChild(sb);
            subButtons.push(sb);
          });
          arrow.addEventListener("click", function (e) {
            e.stopPropagation();
            toggleSubs(it.label, cb, arrow, subWrap);
          });
          cb.addEventListener("click", function () {
            /* [点卡名=跳卡+自动展开小节 2026-12-01 用户实点反馈，与桌面
             * 同口径] 左缘箭头 span 才是纯折叠/展开；点按钮其余区域（含
             * 卡名）顺手展开小节再跳卡——直达一步到位。已展开则只跳卡。 */
            if (!_subsExpanded.has(it.label)) {
              toggleSubs(it.label, cb, arrow, subWrap);
            }
            if (onJump) onJump(it.card, i, it);
          });
          kids.appendChild(cb);
          kids.appendChild(subWrap);
        } else {
          /* 没有小节的卡：结构与 2026-11-30 版逐字一致（无箭头、无三级）。 */
          cb = HSF.el("button.settings-toc-btn.child", {
            type: "button",
            text: it.label,
            "aria-label": "跳转到" + it.label,
          });
          cb.addEventListener("click", function () {
            if (onJump) onJump(it.card, i, it);
          });
          kids.appendChild(cb);
        }
        childButtons[i] = cb;
      });
      /* [挂回 plan 项再接线] applyGroupOpen(g,…) 读 g.button/g.kids——
       * 必须先把这两个引用挂到 plan 项上，点击 toggle 才有东西可动
       * （首版漏挂 ⇒ 点击抛 TypeError、分组永远展不开，被 CDP 门抓出）。
       * [单组平铺] 没有组按钮 ⇒ button=null，不挂 toggle；kids 直接挂 root。 */
      g.button = button;
      g.kids = kids;
      if (button) {
        button.addEventListener("click", function () {
          applyGroupOpen(g, !_expanded.has(g.name));
        });
        root.appendChild(button);
      }
      root.appendChild(kids);
      groups.push({ name: g.name, button: button, kids: kids,
                    buttons: g.idxs.map(function (i) { return childButtons[i]; }) });
    });

    /* ---- 高亮：沿用原 setTocActive 口径，但只高亮**可见**的二级按钮 ---- */
    function btnVisible(b) {
      return !!(b && b.offsetParent !== null);
    }

    function applyCurrent(idx) {
      for (var i = 0; i < childButtons.length; i++) {
        var b = childButtons[i];
        if (!b) continue;
        var on = (i === idx) && btnVisible(b);
        b.classList.toggle("active", on);
        if (on) b.setAttribute("aria-current", "true");
        else b.removeAttribute("aria-current");
      }
      /* [三级候选] 高亮候选池含三级：scrollspy/二级点击收口到卡级时，
       * 小节高亮一并让位（与二级点击高亮的存活期同口径——下一次滚动
       * 定位即重算），避免两个 aria-current 并存。 */
      subButtons.forEach(function (sb) {
        sb.classList.remove("active");
        sb.removeAttribute("aria-current");
      });
    }

    /* ---- 整体显隐：.hidden 类（!important）压过媒体查询里的 flex ---- */
    var visible = true;
    function setVisible(on) {
      on = !!on;
      if (visible === on) return;
      visible = on;
      root.classList.toggle("hidden", !on);
    }

    /* 窄屏自动隐藏（与 theme.css 的 1100px 媒体查询同值；CSS 兜底为主，
     * 这里把同一口径落成 JS 侧 setVisible，两处改任一处都会被注意到）。 */
    if (typeof window.matchMedia === "function") {
      var mq = window.matchMedia("(min-width: " + minWidth + "px)");
      var syncVisible = function () { setVisible(mq.matches); };
      if (typeof mq.addEventListener === "function") {
        mq.addEventListener("change", syncVisible);
      } else if (typeof mq.addListener === "function") {
        mq.addListener(syncVisible);        /* 旧实现兼容 */
      }
      syncVisible();
    }

    return {
      root: root,
      groups: groups,
      applyCurrent: applyCurrent,
      setVisible: setVisible,
      childButtons: childButtons,
    };
  }

  HSF.buildSettingsToc = buildSettingsToc;
})();
