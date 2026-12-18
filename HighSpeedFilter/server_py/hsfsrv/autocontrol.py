# -*- coding: utf-8 -*-
"""自动运行控制层（**预留骨架，控制逻辑待扩展**）。

================================================================================
                              这个模块是干什么的
================================================================================

系统有两种运行模式：

    手动模式（MANUAL）：人在客户端上点按钮，命令经 XLink 下到服务端 →
                        写设备。**自动模式会拒绝全部远程控制**（双保险：
                        最前置闸 + 设备闸），这是既有的安全契约。

    自动模式（AUTO）  ：服务端**自己**决定怎么动设备（按工艺逻辑），
                        客户端只看不控。

自动模式下"服务端自己怎么动设备"这部分逻辑，就是本模块要生长的地方。
现在它是**空骨架**：每拍被调用一次，但不产生任何动作。

================================================================================
                          为什么现在就建这个文件
================================================================================

[理由一：把"模式"和"控制"分开]
自动模式在 app.py 里目前只是一个**门禁开关**（拒绝远程控制）。真正的自动
控制需要"读反馈 → 决策 → 下发动作"的循环，这是另一层职责。提前把它单独
成模块，等真做逻辑时不必再改动 app.py 的 tick 结构 —— 只要往
`AutoController.step()` 里填代码。

[理由二：接线现在就定死，避免将来各写一套]
下面这些接口是**唯一入口**。将来无论是阀门时序控制、液位联锁、还是
按模拟量阈值启停泵，都从这里访问设备，不直接碰 devices/valve_bank。
好处：动作能被统一记账、统一限速、统一在测试里替换成假的。

    ctx.read_di(index)            读 DI 位（数字量模块缓存）
    ctx.read_do(index)            读 DO 位（读回线圈）
    ctx.write_do(index, on)       写 DO（异步，走设备层）
    ctx.valve_state(index)        读某路阀状态（proto.HsfValveState）
    ctx.open_valve(index)         开阀（异步）
    ctx.close_valve(index)        关阀（异步）
    ctx.analog_ma(channel)        模拟量 mA
    ctx.vfd_snapshot()            变频器快照（只读）
    ctx.temphum()                 (温度℃, 湿度%RH)
    ctx.now_ms()                  单调毫秒

[理由三：安全默认值必须是"什么都不做"]
骨架的 `step()` 直接 return。哪怕有人在配置里误开自动模式、又没写任何
控制逻辑，系统行为也只是"不自动动作"，绝不会因为半成品逻辑乱动现场设备。

================================================================================
                            设计约束（写逻辑时必须遵守）
================================================================================

1. **只在自动模式运行**。手动模式下本模块的 step() 根本不会被调用
   （app 层判过 is_auto()），所以内部不必再判一次；但要记住：切到手动会
   让正在进行的自动动作**直接停摆**，故任何"做到一半的状态"都要能安全
   地停留在原地（见第 4 条）。

2. **动作要有超时与防抖**。阀动作实际需要几秒；每拍（~100ms）都重复下发
   同一条命令会把总线刷爆（该模块对高频连发敏感，实测无间隔连发会吃到
   空应答）。用 `ctx.throttle()` 做节流。

3. **不要在 step() 里阻塞**。它是事件循环的一部分，任何 await 超过几十
   毫秒都会拖慢遥测推送。设备读优先走缓存（`read_di/read_do/valve_state`
   都是缓存读，不发 IO）；需要现读时用 `ctx.refresh()`，它自带节流。

4. **失败要能停在安全侧**。写 DO 失败时不要重试到底把总线打爆，记录错误、
   等下一拍再说。`ctx.last_error` 供上层查询。

5. **决策依据只认反馈，不认命令回显**。命令发出去了只代表"发出去了"，
   阀有没有真动要看行程开关（与 valves.py 同一条口径）。

================================================================================
                              扩展示例（未实现）
================================================================================

液位联锁（伪代码，示意将来怎么用）：

    def step(self, now_ms):
        if not self._enabled:
            return
        # 低液位且出水阀关着 → 开进水阀
        level = self.ctx.analog_ma(0)
        if level < 4.0 and self.ctx.valve_state(1) == Closed:
            self._act(now_ms, "open_valve", 0)
        elif level > 19.0 and self.ctx.valve_state(0) == Open:
            self._act(now_ms, "close_valve", 0)

时序排水（伪代码）：

    if self._phase == "open_drain" and self.ctx.valve_state(2) == Open:
        self._phase = "drain_wait"; self._phase_at = now_ms
    elif self._phase == "drain_wait" and now_ms - self._phase_at > 30000:
        self._act(now_ms, "close_valve", 2); self._phase = "idle"
"""

import asyncio
import collections
import time

from . import devices
from . import proto


def _cycle_top_repeat_of(cfg):
    """从 cycle 配置字典取**顶层循环次数**（0 = 一直循环；2026-11-27）。

    [为什么收成一个助手] 读快照（`_cycle_config`）与读实时配置的调用点都
    要同一套钳位口径（0..AUTO_CYCLE_TOP_REPEAT_MAX、非整数/缺键回 0）——
    各写一遍迟早对不上（"界面显示 3 轮、实际一直跑"）。
    [两种拼写都认] 配置面是 snake_case（top_repeat，与 cycle 其它落盘键
    同风格）、协议面是 camelCase（topRepeat）→ 夹具/快照喂哪种都取得到。
    """
    doc = cfg if isinstance(cfg, dict) else {}
    raw = None
    for key in (proto.CFG_AUTO_CYCLE_TOP_REPEAT, "top_repeat"):
        if key in doc:
            raw = doc.get(key)
            break
    try:
        if isinstance(raw, bool):
            return proto.AUTO_CYCLE_TOP_REPEAT_DEF
        val = int(raw or 0)
    except (TypeError, ValueError):
        return proto.AUTO_CYCLE_TOP_REPEAT_DEF
    return max(0, min(proto.AUTO_CYCLE_TOP_REPEAT_MAX, val))


# ============================================================================
#                        设备访问上下文（唯一入口）
# ============================================================================

class AutoContext(object):
    """自动控制层访问设备的**唯一通道**。

    [为什么不让自动逻辑直接摸 app.py 的成员]
    app.py 的 digital/valve_bank/analog 是内部装配细节（列表下标、点位映射、
    缓存新鲜度口径全在里面）。自动逻辑只该关心"1 号阀开没开""第 3 路
    DI 通不通"。这层做三件事：
      · 把设备细节挡在外面（将来换模块/换接线只改这里）；
      · 统一节流与错误记录；
      · 让测试能整体替换成假实现（见 tests/test_autocontrol.py）。
    """

    def __init__(self, app, log=None):
        self._app = app
        self._log = log or (lambda msg: None)
        #: 节流表：key -> 上次放行时刻（单调毫秒）。
        #: [必须每实例一份] 曾写成类属性 + 惰性初始化，结果所有实例共享同一
        #: 张表，一个控制器设的节流点会把另一个也挡住。
        self._throttle = {}
        #: 最近一次动作失败原因（空串=无错误）。供上层/测试查询。
        self.last_error = ""
        #: 动作计数（诊断用；也用于测试断言"确实没动过"）。
        self.action_count = 0

    # ---- 时间 ----
    def now_ms(self):
        return int(time.monotonic() * 1000)

    # ---- 数字量（走缓存，不发 IO）----
    def _digital(self, index):
        """取第 index 台数字量模块（自动逻辑按 0 起连续编号）。"""
        mods = getattr(self._app, "digital", None) or []
        if not 0 <= index < len(mods):
            return None
        return mods[index]

    def read_di(self, channel, module=0):
        """读一路 DI。返回 True/False；模块不可用返回 None。"""
        dev = self._digital(module)
        if dev is None or not getattr(dev, "online", False):
            return None
        try:
            bits = dev.di
            ch = int(channel)
            if not 0 <= ch < len(bits):
                return None
            return bool(bits[ch])
        except Exception:                               # noqa: BLE001
            return None

    def read_do(self, channel, module=0):
        """读一路 DO 回显。返回 True/False；模块不可用返回 None。"""
        dev = self._digital(module)
        if dev is None or not getattr(dev, "online", False):
            return None
        try:
            bits = dev.do
            ch = int(channel)
            if not 0 <= ch < len(bits):
                return None
            return bool(bits[ch])
        except Exception:                               # noqa: BLE001
            return None

    async def write_do(self, channel, on, module=0):
        """写一路 DO（异步）。返回 (ok, err)。

        [调用方须知] 这是"命令已受理"，不是"已落定"——真的通没通要下一拍
        用 read_do() 回读确认（该模块的写应答就是原样回显，不代表线圈状态）。
        """
        dev = self._digital(module)
        if dev is None:
            return False, "数字量模块未装配"
        if not getattr(dev, "online", False):
            return False, "数字量模块离线"
        try:
            ok, err = await dev.write_do(int(channel), bool(on))
        except Exception as exc:                        # noqa: BLE001
            err = str(exc)
            ok = False
        if ok:
            self.action_count += 1
            self.last_error = ""
        else:
            self.last_error = err or "写 DO 失败"
            self._log("自动控制：写 DO%d=%d 失败：%s"
                      % (channel, 1 if on else 0, self.last_error))
        return ok, (err or "")

    # ---- 电磁阀 ----
    def _valves(self):
        return getattr(self._app, "valve_bank", None)
    def valve_state(self, index):
        """读某路阀状态（proto.HsfValveState）；未装配返回 None。"""
        bank = self._valves()
        if bank is None:
            return None
        try:
            return int(bank.items[int(index)].state)
        except (IndexError, TypeError, ValueError):
            return None

    def valve_ready(self, index):
        """该路阀点位是否配齐（未配置的路不能自动操作）。"""
        bank = self._valves()
        if bank is None:
            return False
        try:
            return bool(bank.items[int(index)].ready)
        except (IndexError, TypeError, ValueError):
            return False

    async def open_valve(self, index):
        """开阀（异步）。返回 (ok, err)。"""
        return await self._valve_cmd(index, True)

    async def close_valve(self, index):
        """关阀（异步）。返回 (ok, err)。"""
        return await self._valve_cmd(index, False)

    async def _valve_cmd(self, index, want_open):
        bank = self._valves()
        if bank is None:
            return False, "电动球阀组未装配"
        try:
            ok, err = await bank.set_valve(int(index), bool(want_open))
        except Exception as exc:                        # noqa: BLE001
            ok, err = False, str(exc)
        if ok:
            self.action_count += 1
            self.last_error = ""
        else:
            self.last_error = err or "阀操作失败"
            self._log("自动控制：%s阀%d 失败：%s"
                      % ("开" if want_open else "关", index, self.last_error))
        return ok, (err or "")

    # ---- 模拟量 / 变频器 / 温湿度（只读）----
    def analog_ma(self, channel):
        """模拟量通道电流（mA）；不可用返回 None。"""
        dev = getattr(self._app, "analog", None)
        if dev is None:
            return None
        try:
            return float(dev.ma(int(channel)))
        except Exception:                               # noqa: BLE001
            return None

    def vfd_snapshot(self):
        """变频器快照（只读；不可用返回 None）。"""
        return getattr(self._app, "vfd", None)

    def load_run_ms(self):
        """读已持久化的**累计自动运行时长**（毫秒；服务端重启后恢复用）。"""
        try:
            return int(self._app.cfg.auto_run_ms())
        except Exception:                           # noqa: BLE001
            return 0

    def persist_run_ms(self, total_ms):
        """把累计自动运行时长持久化（cfg 的 runtime 节，原子落盘）。"""
        try:
            self._app.cfg.save_auto_run_ms(int(total_ms))
        except Exception as exc:                    # noqa: BLE001
            self._log("累计运行时长持久化失败：%s" % exc)

    def load_mode(self):
        """读已持久化的**粘性自动模式**（服务端重启后恢复给物理启动键用）。"""
        try:
            return self._app.cfg.auto_mode()
        except Exception:                           # noqa: BLE001
            return ""

    def persist_mode(self, mode):
        """把粘性自动模式持久化（cfg 的 runtime 节，原子落盘）。

        [2026-11-13 板端实锅] 物理启动按钮用「上次选中的」（粘性）；粘性
        只存内存，服务端重启即清空 → 现场按启动被拒「未选择自动模式」
        （界面下拉显示的是客户端本地缺省，与服务端粘性无关）。落盘后
        重启恢复上次模式，物理键开箱即用。
        """
        try:
            self._app.cfg.save_auto_mode(str(mode or ""))
        except Exception as exc:                    # noqa: BLE001
            self._log("粘性模式持久化失败：%s" % exc)

    # ---- 长期累计量（产水量/清洗量）cfg 持久化（2026-12-15 用户口径）----
    def load_stat_totals(self):
        """读 cfg runtime 节里的产水量/清洗量；缺键返回 (None, None)。

        [cfg 优先、历史兜底] 本方法只读 cfg：返回 (produce, clean)，某一项
        缺键 -> None（!= 0：清零后的 0 是有效值）。App 启动恢复按「cfg 值
        优先；缺键才回落 history.latest_stat_totals()」组合。
        [假 app 兼容] 单测的假 cfg 没这几个方法（AttributeError）-> 当作
        缺键（None），行为与改动前一致（由 set_stat_totals 显式灌值）。
        """
        cfg = getattr(self._app, "cfg", None)
        fn_p = getattr(cfg, "produce_total_m3", None)
        fn_c = getattr(cfg, "clean_total_m3", None)
        produce = None
        clean = None
        try:
            if callable(fn_p):
                produce = fn_p()
        except Exception:                           # noqa: BLE001
            produce = None
        try:
            if callable(fn_c):
                clean = fn_c()
        except Exception:                           # noqa: BLE001
            clean = None
        return (produce, clean)

    def persist_stat_totals(self, produce, clean):
        """把产水量/清洗量落盘到 cfg runtime 节（一次 save）。

        [假 cfg 兼容] 优先 `save_stat_totals(produce, clean)`；没有则退
        `save_produce_total_m3` / `save_clean_total_m3` 逐项；都没有（旧
        单测的假 cfg）则静默不写（不抛异常，行为与改动前一致）。
        """
        cfg = getattr(self._app, "cfg", None)
        try:
            fn_both = getattr(cfg, "save_stat_totals", None)
            if callable(fn_both):
                fn_both(float(produce), float(clean))
                return
            fn_p = getattr(cfg, "save_produce_total_m3", None)
            fn_c = getattr(cfg, "save_clean_total_m3", None)
            if callable(fn_p):
                fn_p(float(produce))
            if callable(fn_c):
                fn_c(float(clean))
        except Exception as exc:                    # noqa: BLE001
            self._log("产水量/清洗量持久化失败：%s" % exc)

    def press_mpa(self):
        """压差计读数（**MPa**；不可用返回 None）。

        [口径与界面/历史同源] 按换算表名字「压差计」找通道（pressChannel 可
        远端改，CH0 只是缺省），经 cfg.analog.scales 的量程换算（4~20mA →
        MPa）—— 与 app._history_snapshot 的 press_mpa、首页压差卡同一条
        换算链，避免自动循环拿"mA 原始值"当阈值比。
        [2026-11-27 工作流] 原实现写死 CH0：改通道后返回 None → 压差保护
        不动作、组合循环按压差切相永不触发。
        [2026-11-30 委托权威入口] app.press_mpa()（press_value_note）按
        cfg.analog.press_source 取数：analog=压差计模拟量（与本函数逐位
        等价）；difference=压力1−压力2。循环切相的压差阈值必须跟用户选的
        来源走，不能停在压差计单源。下面的按名查表实现**只保留给老测试的
        假 app**（无 press_mpa 方法）。
        """
        fn = getattr(self._app, "press_mpa", None)
        if callable(fn):
            return fn()
        ai = getattr(self._app, "analog", None)
        if ai is None:
            return None
        try:
            scales = getattr(getattr(self._app, "cfg", None), "analog", None)
            scale = next(
                (s for s in (getattr(scales, "scales", None) or {}).values()
                 if getattr(s, "name", "") == proto.PRESSURE_LABEL), None)
            if scale is None or not getattr(scale, "configured", False):
                return None
            ch = int(getattr(scale, "index", -1))
            valid = getattr(ai, "valid", None) or []
            if ch < 0 or ch >= len(valid) or not valid[ch]:
                return None
            value, _note = scale.engineering(ai.ma(ch))
            return float(value)
        except Exception:                           # noqa: BLE001
            return None

    def press_channel_mpa(self, idx):
        """第 idx 路（1=进水压力 / 2=出水压力）压力读数（MPa）；读不到 → None。

        [与 protect 同链] 走 app._press_channel_mpa（包装
        `_history_analog_by_name(PRESS{idx}_LABEL)`）—— 与历史 press1/2 列、
        首页压力卡、压力过高保护同一条换算链。循环实例的压力触发
        （2026-11-26）用它；None（离线/未标定/本拍无数据）→ 调用方不判定。
        """
        try:
            return self._app._press_channel_mpa(int(idx))
        except Exception:                               # noqa: BLE001
            return None

    def turbidity_ntu(self, idx):
        """第 idx 路浊度（0=进水浊度仪 / 1=出水浊度仪），单位 NTU。

        [读不到就 None，不判定] 三闸：设备存在且 `online`、最近一次有效
        读在**新鲜度窗口**内（`cfg.turbidity_stale_ms` 或按台周期兜底）、
        读数本身非 None。拿"没数据"当 0 或当超限都会误切相（2026-11-27
        浊度触发新增，与压差/压力的 None 口径一致）。
        """
        try:
            devs = getattr(self._app, "turbidity", None) or []
            if idx < 0 or idx >= len(devs):
                return None
            dev = devs[idx]
            if not getattr(dev, "online", False):
                return None
            ntu = getattr(dev, "ntu", None)
            if ntu is None:
                return None
            last = int(getattr(dev, "last_ok_ms", 0) or 0)
            if last > 0:
                stale = int(getattr(self._app.cfg, "turbidity_stale_ms", 0)
                            or 0) or 30000
                if self.now_ms() - last > stale:
                    return None
            return float(ntu)
        except Exception:                               # noqa: BLE001
            return None

    def temphum(self):
        """(温度℃, 湿度%RH)；不可用返回 (None, None)。"""
        dev = getattr(self._app, "temphum", None)
        if dev is None or not getattr(dev, "online", False):
            return None, None
        try:
            # 设备层存的是 ×0.1 定点（温湿度两路同口径）。
            return dev.temp_tenths() / 10.0, dev.hum_tenths() / 10.0
        except Exception:                               # noqa: BLE001
            return None, None

    # ---- 按钮组 ----
    def is_auto(self):
        """当前是不是自动模式（手动 ⇄ 自动 是人拨的开关）。

        [为什么自动逻辑层要问] 「停止/急停时要不要关阀复位」这条口径在
        自动模式看**逐模式配置**（自动模式有工艺序列，阀可能正停在中间位）；
        在**手动模式**一律关阀复位（用户口径 2026-11-15：手动模式下按
        停止/急停要把设备与球阀全部停下来）。故这两个口径必须知道当前
        是哪个模式。

        [取不到时按**自动模式**处理] app 没暴露 is_auto（老夹具/异常）时
        返回 True —— 保持既有"逐模式配置"口径，不静默改成"手动模式强制
        关阀"（那会让测试夹具的阀复位行为悄悄变样）。
        """
        try:
            return bool(self._app.is_auto())
        except Exception:                               # noqa: BLE001
            return True

    def manual_running(self):
        """手动模式的「在动」判定（按钮组启动灯口径；2026-11-15 用户口径）。

        [口径] 现场还有设备在动即返回 True：
            · **搅拌泵**（变频器）在转 —— 遥测说在跑，或输出频率还 > 0
              （停机斜坡期间频率还没归零，电机确实还在转）；
            · **进水泵**在开（命令态；泵无反馈点，输出即状态）；
            · **任意一路电动球阀在开位** —— 开到位反馈为真，或最近一条命令
              是"开"（含正在开到位途中）。

        [与 C 端同口径] C 侧 HsfServerAutoMode.c 的 amManualRunning()
        逐条对应（VFD 遥测有效 ∧（运行中 ∨ 输出频率 > 0）；泵命令态；
        阀 = 开到位反馈 ∨ 开命令）。

        [为什么这样判"阀开着"] 阀动起来之后**两个到位反馈都不吸**（动作中，
        行程 ~9s）→ 单看反馈会漏掉"正在开到位途中"那 9s → 用"开到位 ∨
        开命令"兜住。命令侧（open_cmd）由 set_valve 与"外部直接写 DO 被
        接管"两条路径维护，与现场实际意图一致；下了关命令它就清零 → 灯灭。
        [为什么不用"还没到关位"] 现场只有 1 号阀接了行程开关（其余 5 路无
        反馈）→ "没到关位"会把 5 口没接线的阀判成"永远开着" → 灯常亮。
        """
        # 1) 搅拌泵（变频器）
        vfd = self.vfd_snapshot()
        if vfd is not None and self._vfd_telemetry_valid(vfd):
            try:
                if vfd.is_running():
                    return True
                hz = vfd.output_freq_hz()
                if hz is not None and float(hz) > 0.0:
                    return True
            except Exception:                           # noqa: BLE001
                pass
        # 2) 进水泵（命令态即状态：泵没有反馈点）
        bank = self.pump_bank()
        if bank is not None:
            for item in getattr(bank, "items", None) or []:
                try:
                    if bool(getattr(item, "on", False)):
                        return True
                except Exception:                       # noqa: BLE001
                    continue
        # 3) 电动球阀（开到位 ∨ 已下过开命令）
        vbank = self._valves()
        if vbank is not None:
            for item in getattr(vbank, "items", None) or []:
                try:
                    if (bool(getattr(item, "open_fb", False))
                            or bool(getattr(item, "open_cmd", False))):
                        return True
                except Exception:                       # noqa: BLE001
                    continue
        return False

    def _vfd_telemetry_valid(self, vfd):
        """变频器遥测是否**新鲜有效**（与 C 端 `vs->m_valid` 同口径）。

        [为什么必须有 2026-11-15 审计] 变频器掉线后，设备对象里**最后一帧
        遥测还留着**（输出频率 25Hz、状态字"运行中"）→ 用它判"在动"会把
        启动灯**永久钉亮**：现场什么设备都没在跑，灯却亮着（这正是
        2026-11-15 用户报的现象的另一半）。C 端有 `m_valid`（快照有效性）
        → 这边按同样的口径补上：遥测超过新鲜阈值（或从站失联）就**不认**
        它的运行状态。

        [判不出来时怎么办] 装配不齐（没有 now_ms / stale 阈值）时**放行**
        （沿用旧口径）——不能因为"判不了"就把"在动"抹掉（那会让灯该亮时
        不亮，比误亮更危险）。
        """
        app = getattr(self, "_app", None)
        cfg = getattr(app, "cfg", None)
        if app is None or cfg is None:
            return True
        try:
            now_ms = int(app._now_ms())
            stale_ms = int(getattr(cfg, "vfd_stale_ms", 0) or 0)
            health, _code, _online, _text = vfd.health(now_ms, stale_ms)
        except Exception:                               # noqa: BLE001
            return True
        return health in (proto.HEALTH_OK, proto.HEALTH_FAULT)

    def button_station(self):
        """按钮组对象（未装配**或已禁用**返回 None）。

        [禁用=不参与 2026-12-03] enable_buttons=false 时装配期仍建对象
        （健康表出「已停用」条目），但按键受理/急停回路/灯写必须按
        「未装配」口径 —— 否则没装操作柱的现场会突然被急停闸拦住
        （estop_configured() 从 False 翻 True，2026-11-06 实锅口径回退）。
        """
        st = getattr(self._app, "button_station", None)
        if st is None:
            return None
        cfg = getattr(self._app, "cfg", None)
        if cfg is not None and not bool(getattr(cfg, "enable_buttons", True)):
            return None
        return st

    def estop_ok(self):
        """急停回路是否正常（True=正常，可运行）。

        [三态语义] 返回 True/False/None：
            True  = 回路通（常闭触点未按下，允许启动）
            False = 无信号（按下或断线，**禁止启动**）
            None  = 按钮组未装配或数字量模块离线 —— 调用方必须当成
                    "不确定"并**按禁止处理**（安全侧默认，绝不能当放行）。
        """
        st = self.button_station()
        if st is None:
            return None
        return st.estop_ok

    def estop_configured(self):
        """现场**有没有配**急停回路（按钮组装配且急停点位有效）。

        [与 estop_ok 的分工 —— 决定"拦不拦"] 这是"有没有这道安全件"，
        `estop_ok` 是"这道安全件现在通不通"：

            未配置            → 不拦（没有的东西不能拿它当闸）
            配置了 + True     → 放行
            配置了 + False    → 拦（急停按下/断线）
            配置了 + None     → 拦（模块离线，读不到 = 回路可能断了）

        [为什么必须区分] 2026-11-06 实锅：初版只看 estop_ok，未装操作柱的
        现场（纯 TCP/无数字量）拿到 None 就被当成"禁止"，所有启动/调速全被
        拒，报"急停状态未知"，现场表现为"设备好好的但点不动"。
        """
        st = self.button_station()
        if st is None:
            return False
        try:
            return st._ch("estop_di") is not None
        except Exception:                               # noqa: BLE001
            return False

    def button_state(self):
        """按钮组当前灯态（"idle"/"running"/"estop"）；未装配 None。"""
        st = self.button_station()
        return None if st is None else st.state

    def take_button_edges(self):
        """取走本拍的按键沿（**读后即清**）。

        返回 (start, stop, reset) 三个 bool。没有按钮组时全 False。

        [为什么用 take 语义] 沿只该被消费一次。若用"读"语义，调用方两处都
        读到同一次按下就会执行两次启动/停止。读完立刻清，第二处拿到的必然
        是 False —— 让"一次按键只产生一个动作"成为结构性保证，而不是靠
        调用方自觉。
        """
        st = self.button_station()
        if st is None:
            return False, False, False
        edges = (bool(getattr(st, "start_edge", False)),
                 bool(getattr(st, "stop_edge", False)),
                 bool(getattr(st, "reset_edge", False)))
        st.start_edge = st.stop_edge = st.reset_edge = False
        return edges

    # ---- 自动模式配置 / 泵 / 阀数（模式序列用，2026-11-11）----
    def auto_mode_config(self, mode):
        """取一个模式的配置副本 {devices, stir_rpm, stir_reverse}；无则空表。"""
        cfg = getattr(self._app, "cfg", None)
        try:
            m = cfg.auto.get(mode)
            return dict(m) if m else {}
        except Exception:                               # noqa: BLE001
            return {}

    def stir_max_rpm(self):
        """搅拌泵最高转速限制（rpm；2026-11-25 全局安全上限）。"""
        try:
            return float(getattr(self._app.cfg, "stir_max_rpm",
                                 proto.AUTO_STIR_MAX_RPM_DEF))
        except Exception:                               # noqa: BLE001
            return float(proto.AUTO_STIR_MAX_RPM_DEF)

    def valve_count(self):
        """电动球阀路数（未装配返回 0）。"""
        bank = self._valves()
        try:
            return len(bank.items)
        except Exception:                               # noqa: BLE001
            return 0

    def pump_bank(self):
        """进水泵组（未装配返回 None）。"""
        return getattr(self._app, "pump_bank", None)

    # ---- 调节阀（进水调节阀 / 加药调节阀；2026-12-05）----
    def regulator(self, rid):
        """取一台调节阀设备对象（未装配/已停用返回 None）。

        [映射] inletValve = 智能执行器**第 1 台**（现场已改名「进水调节阀」；
        多台执行器时只有第 1 台参与自动流量闭环）；dosingValve = 加药调节阀。
        """
        app = self._app
        if rid == "inletValve":
            devs = getattr(app, "smart_valves", None) or []
            dev = devs[0] if devs else None
            if dev is None or not bool(getattr(dev, "enabled", True)):
                return None
            return dev
        if rid == "dosingValve":
            dev = getattr(app, "dosing_valve", None)
            if dev is None or not bool(getattr(dev, "enabled", True)):
                return None
            return dev
        return None

    async def set_regulator(self, rid, pct):
        """下发一台调节阀的开度（%）。返回 (ok, err)。"""
        dev = self.regulator(rid)
        if dev is None:
            return False, "调节阀未装配或已停用"
        try:
            await dev.set_position(max(0.0, min(100.0, float(pct))))
            self.action_count += 1
            self.last_error = ""
            return True, ""
        except Exception as exc:                        # noqa: BLE001
            self.last_error = str(exc)
            self._log("自动控制：调节阀[%s]下发 %.1f%% 失败：%s"
                      % (rid, float(pct), self.last_error))
            return False, self.last_error

    def filter_area_m2(self):
        """滤速计算面积（m²；0=未设置 → 不能做滤速闭环）。"""
        try:
            return float(getattr(self._app.cfg, "filter_area_m2", 0.0) or 0.0)
        except Exception:                               # noqa: BLE001
            return 0.0

    def flow_velocity_mh(self):
        """主流量计换算的**滤速**（m/h）；流量计离线/面积未设置返回 None。"""
        fm = getattr(self._app, "flowmeter", None)
        if fm is None or not bool(getattr(fm, "online", False)):
            return None
        area = self.filter_area_m2()
        if area <= 0.0:
            return None
        try:
            return float(fm.flow) / area
        except Exception:                               # noqa: BLE001
            return None

    def flow_ready(self):
        """主流量计是否可用（装配且启用；不要求当前在线）。

        [口径 2026-12-07] 与 dosing_flow_ready 对齐：闸只看"启用"，
        不看在线 —— 离线是运行期瞬态，不该把模式卡死在启动闸上；
        运行中读不到瞬时值走保持开度（_reg_log_hold）。
        """
        fm = getattr(self._app, "flowmeter", None)
        return fm is not None and bool(getattr(fm, "enabled", True))

    def flow_instant(self):
        """主流量计瞬时流量（m³/h，设备原值）；离线/数据过期返回 None。"""
        fm = getattr(self._app, "flowmeter", None)
        if fm is None or not bool(getattr(fm, "online", False)):
            return None
        try:
            return float(fm.flow)
        except Exception:                               # noqa: BLE001
            return None

    def dosing_flow_ready(self):
        """加药流量计是否可用（装配且未停用；不要求当前在线）。"""
        dev = getattr(self._app, "dosing_flow", None)
        return dev is not None and bool(getattr(dev, "enabled", True))

    def dosing_flow_instant(self):
        """加药流量计瞬时值（单位与 K24 快照一致）；离线返回 None。"""
        dev = getattr(self._app, "dosing_flow", None)
        if dev is None or not bool(getattr(dev, "online", False)):
            return None
        try:
            return float(dev.instant)
        except Exception:                               # noqa: BLE001
            return None

    def valve_control_config(self, mode, rid):
        """某模式某调节阀的生效控制配置（缺键/坏值回缺省，只读）。"""
        dflt = proto.default_valve_control(rid)
        try:
            mc = self.auto_mode_config(mode)
            sub = (mc.get(proto.AUTO_VC_KEY) or {}).get(rid)
        except Exception:                               # noqa: BLE001
            sub = None
        out = dict(dflt)
        if not isinstance(sub, dict):
            return out
        vm = str(sub.get(proto.AUTO_VC_MODE, out[proto.AUTO_VC_MODE]) or "")
        if vm in (proto.AUTO_VC_MODE_FIXED, proto.AUTO_VC_MODE_FLOW):
            out[proto.AUTO_VC_MODE] = vm
        # [PID 全局化 2026-12-09] 键表只剩工艺三键——kp/ki/kd 不再读
        # 模式级（闭环增益统一走 valve_pid()，见下面新方法）。
        # [停用计量泵呈现 2026-12-15] 加药阀在两设备都停用时该项存频率
        # 1~180（键名 openPct 不改），不能按 0~100 钳掉。
        _pf = False
        _cfg = getattr(getattr(self, "_app", None), "cfg", None)
        if rid == "dosingValve" and _cfg is not None:
            _pf = (not bool(getattr(_cfg, "enable_dosing_flow", True)) and
                   not bool(getattr(_cfg, "enable_dosing_valve", True)))
        for key, lo, hi in ((proto.AUTO_VC_OPEN_PCT,
                             proto.AUTO_VC_OPEN_PCT_MIN,
                             proto.AUTO_VC_OPEN_PCT_MAX),
                            (proto.AUTO_VC_FLOW_SET,
                             proto.AUTO_VC_FLOW_SET_MIN,
                             proto.AUTO_VC_FLOW_SET_MAX)):
            if _pf and key == proto.AUTO_VC_OPEN_PCT:
                lo, hi = proto.AUTO_VC_FREQ_MIN, proto.AUTO_VC_FREQ_MAX
            try:
                out[key] = max(lo, min(hi, float(sub.get(key, dflt[key]))))
            except (TypeError, ValueError):
                out[key] = dflt[key]
        return out

    def valve_pid(self, rid):
        """某台调节阀的**全局** PID 三元组（cfg.valve_pid；缺省兜底）。

        [PID 全局化 2026-12-09 用户「PID 不用每个模式都设置，挪出去单独
        设置」] 模式级/实例级 valveControl 不再携带 kp/ki/kd → 闭环增益
        统一从这里取。多层 getattr 防护：测试的假 ctx 没有 app/cfg 时回
        proto.default_valve_pid(rid)（与 valve_move_timeout_ms 同套路）。
        """
        try:
            cfg = getattr(getattr(self, "_app", None), "cfg", None)
            pid_map = getattr(cfg, "valve_pid", None)
        except Exception:                               # noqa: BLE001
            pid_map = None
        if isinstance(pid_map, dict):
            return proto.clamp_valve_pid(rid, pid_map.get(rid))
        return proto.default_valve_pid(rid)

    def valve_learn(self):
        """阀开度→流量自学习表（cfg.valve_learn；远端可配 jumpFlow）。

        多层 getattr 防护：测试的假 ctx 没有 app/cfg 时回缺省结构
        （与 valve_pid 同套路），闭环逻辑无需判空。

        [逐阀阈值 2026-12-10] 返回的 jumpFlow 一律是 **{dev: 阈值}**；
        老 cfg 存的是单值 → 经 proto.normalize_learn_jump 广播到两台
        （进水 m³/h 与加药 L/h 量纲不同，缺省值也不同——加药 0.3 为
        L/h 口径原值，2026-12-15 仅订正单位标签；实测 K24 仍 L/min，
        比较时经 _reg_flow_lph 换算）。
        """
        default = {"jumpFlow": {rid: proto.default_learn_jump(rid)
                                for rid in proto.AUTO_VC_DEVICES},
                   "tables": {rid: [] for rid in proto.AUTO_VC_DEVICES}}
        try:
            cfg = getattr(getattr(self, "_app", None), "cfg", None)
            learn = getattr(cfg, "valve_learn", None)
        except Exception:                               # noqa: BLE001
            learn = None
        if not isinstance(learn, dict):
            return default
        tables = learn.get("tables")
        return {
            "jumpFlow": proto.normalize_learn_jump(
                {"jumpFlow": learn.get("jumpFlow")}),
            "tables": {rid: proto.normalize_learn_table(
                tables.get(rid) if isinstance(tables, dict) else None)
                       for rid in proto.AUTO_VC_DEVICES},
        }

    def valve_move_timeout_ms(self):
        """阀动作超时口径（配置值；与手动阀控同一来源，读取失败回 20s）。"""
        try:
            return int(self._app.cfg.valve_move_timeout_ms)
        except Exception:                               # noqa: BLE001
            return 20000

    # ---- 节流 ----
    def throttle(self, key, interval_ms, now_ms=None):
        """按 key 做节流：距上次放行不足 interval_ms 返回 False。

        [为什么需要] 自动逻辑每拍（~100ms）跑一次；若每拍都下发同一条命令，
        一条阀动作就是几十帧。该模块对高频连发敏感（实测无间隔连发会吃到
        空应答），必须节流。
        """
        now = self.now_ms() if now_ms is None else now_ms
        last = self._throttle.get(key, 0)
        if last and (now - last) < interval_ms:
            return False
        self._throttle[key] = now
        return True


# ============================================================================
#                              控制器骨架
# ============================================================================

def dosing_pump_freq_raw(flow_set, max_flow, max_freq):
    """自动模式计量泵频率公式：raw=clamp(round(flowSet/maxFlow×maxFreq),
    1,maxFreq)。

    [量纲 2026-12-15] flowSet 与 maxFlow **同为 L/h 口径**（加药阀流量设定
    闭环改 L/h 后同量纲；maxFlow 配置键 max_flow_lpm 沿用不改、数值实为泵
    最大流量 L/h）→ 60 倍换算取消：raw=flowSet/maxFlow×maxFreq（值域/钳位
    不变，仍 1~maxFreq）。

    [单一事实源] AutoController._dosing_pump_target_pct 与回归测试共用本
    函数；maxFreq 是可配的满标频率原始值（1~180，缺省 180）。
    [防御] max_flow<=0/非数回 1（不许除零）；max_freq 非法回缺省 180；
    返回 int。
    """
    try:
        _mf = float(max_flow)
    except (TypeError, ValueError):
        return 1
    if not _mf > 0:
        return 1
    try:
        _full = int(max_freq)
    except (TypeError, ValueError, OverflowError):
        _full = proto.DOSING_PUMP_MAX_FREQ_DEF
    if _full < proto.DOSING_PUMP_MAX_FREQ_MIN \
            or _full > proto.DOSING_PUMP_MAX_FREQ_MAX:
        _full = proto.DOSING_PUMP_MAX_FREQ_DEF
    try:
        _fs = float(flow_set)
    except (TypeError, ValueError):
        return 1
    raw = int(round(_fs / _mf * float(_full)))
    return max(1, min(_full, raw))


def dosing_pump_flow_of_raw(raw, max_flow, max_freq):
    """显示用互逆公式（返回 **L/h**）：flow = raw/maxFreq×maxFlow。

    [量纲 2026-12-15] flowSet 改 L/h 后，配置项 max_flow（键名
    max_flow_lpm 沿用不改）与返回值**同为 L/h**；raw=180（满标）即
    flow=maxFlow（10 L/h 满标）。与 dosing_pump_freq_raw 严格互逆
    （量化误差 ≤ 半档）。非法入参（max_flow/max_freq<=0、非数）
    fail-closed 回 0.0。**估算链/历史需要 L/min 时在调用点除 60**
    （见 app._dose_est_flow），本函数只负责同量纲互逆。
    """
    try:
        _mf = float(max_flow)
    except (TypeError, ValueError):
        return 0.0
    if not _mf > 0:
        return 0.0
    try:
        _full = float(max_freq)
    except (TypeError, ValueError, OverflowError):
        return 0.0
    if not _full > 0:
        return 0.0
    try:
        _raw = float(raw)
    except (TypeError, ValueError):
        return 0.0
    if _raw < 0:
        _raw = 0.0
    # 泵最大流量与返回值同为 L/h（调用点要 L/min 时自行除 60）。
    return _raw / _full * _mf


class AutoController(object):
    """自动运行控制器：按钮决策 + 急停/退自动的全停动作。

    生命周期：
        构造 → start()（人按「启动自动运行」或现场启动按钮）→ step() 每拍
             → stop()（人按停止 / 切回手动 / 急停）

    ======================================================================
                      本类就是"按钮逻辑"的家（2026-11-06）
    ======================================================================

    用户口径（原话）：
        「按钮的逻辑应该写在之前预留的自动模块文件中」
        「不是根据物理按钮，是根据设备是否开始自动运行，启动按钮只是给一个
          信号，要满足条件才切换状态」
        「按钮启动这些都是自动模式下的逻辑只能在自动模式下生效，一旦切换
          到手動，为了安全要停止全部设备，并且按钮在自动模式下启动后，
          客户端顶部的状态要显示更新状态」

    逐条落成代码：

    【1】按键只是**请求**，不是命令。
         启动按钮 = 请求进入自动运行；停止按钮 = 请求退出自动运行。
         请求能否成立要过下面全部条件，任何一条不满足就不切状态。

    【2】启动必须同时满足
         · 处于自动模式（手动模式按启动完全无效 —— 这是用户明确要求的
           "只能在自动模式下生效"）
         · 急停回路正常（True；False/None 一律禁止，安全侧默认）
         · 控制器当前没在跑（幂等）

    【3】停止**永远受理**（自动模式与否、急停与否都要能停）。

    【4】运行态由本类决定，写回 ButtonStation（灯跟着它亮）。
         灯说明的是"设备真的在不在自动运行"，不是"你按没按过启动"。

    【5】退出自动 / 急停 → **停全部设备**（变频器、泵、阀），不只停控制器。
         用户原话："一旦切换到手动，为了安全要停止全部设备"。

    [与旧实现的关键差别] 旧实现的状态机在 `buttons.ButtonStation` 里，按键
    直接推进 running —— 等于按钮就是设备启动按钮，绕过了模式授权。现在
    按键在 buttons 里只产生"沿"，判定全在这里。
    """

    #: 步进周期上限（毫秒）。tick 本身约 100ms；这里只做防御性节流，
    #: 避免将来 tick 频率提高时自动逻辑跑得过密。
    MIN_STEP_INTERVAL_MS = 50

    #: 切回手动/急停时"全停"的等待上限（秒）。超过就记日志不再等。
    #: [为什么设上限] 设备离线时写命令可能一直等到超时；全停是分批投递的
    #: 异步任务，不能无限挂在那儿拖住关闭流程。
    STOP_ALL_TIMEOUT_S = 5.0

    #: 在队报警容量（对齐 C 侧 XAUTO_CONTROL_ALARM_CAPACITY）。满了挤掉
    #: 最旧一条再入队 —— 远端可以丢最老历史，不能丢最新告警。
    ALARM_CAPACITY = 8

    #: 报警文字上限（字节；对齐 C 侧 XAutoControlAlarm.m_text[128]，超长截断，
    #: 且不得把 UTF-8 多字节字符拦腰截断）。
    ALARM_TEXT_MAX_BYTES = 128

    # ---- 模式序列相位（2026-11-11 三模式）----
    #: 相位值经 KEY_AUTO_PHASE 上报客户端（主界面模式卡显示）。
    PHASE_IDLE = "idle"          #: 停止态
    PHASE_PAUSED = "paused"      #: 暂停态（2026-11-19 停止＝暂停；按启动续跑）
    PHASE_VALVES = "valves"      #: 阀相：开选中阀/关未选阀，等全部到位
    PHASE_PUMPS = "pumps"        #: 泵相：按配置启动搅拌泵/进水泵
    PHASE_RUNNING = "running"    #: 运行相：设备保持运行，等停止/急停
    PHASE_ESTOP = "estop"        #: 急停态（锁存，复位回 idle）

    #: 阀相在「阀层动作超时」之外再等的宽限（毫秒）。阀层自己会按
    #: move_timeout_ms 判 Fault（带 VALVE_ALARM 告警）；本层盯的是
    #: 「序列是否推进」，多留一点余量再判本层的序列超时，避免两处
    #: 几乎同时报两条含义相近的告警。
    VALVE_PHASE_GRACE_MS = 2000

    #: 阀命令失败的节流重发间隔（毫秒）：下发失败（设备离线抖动）不放弃
    #: 整个模式，等一会再试；连发会打爆总线（模块头设计约束 2）。
    VALVE_CMD_RETRY_MS = 2000

    #: 调节阀开度"实际已到位"判据（百分点）：|pos_pct - target| ≤ 此值即认为
    #: 执行器已到目标位、跳过重发；大于此值说明阀卡住/未到位（如通信恢复后
    #: 阀还停在旧开度），需要补发一次目标开度把阀拉回来。
    #: [为什么取 2%] 执行器端点机械精度约 ±1%，取比到位死区(AUTO_VC_DEADBAND_PCT
    #: =1%)略大的 2%：避免端点附近机械爬行导致的反复刷写，同时能覆盖"卡在
    #: 99% 而目标 50%"这类明显未到位的情形。
    REG_POS_CORRECT_EPS = 2.0

    #: "目标没变但阀实际没到位"的纠正重发节流间隔（毫秒）：2s 内最多纠正
    #: 一次，防止对卡死的阀每拍刷总线。正常 PID 目标变化的下发路径不经过
    #: 此节流（只在 same-target 纠正分支调用）。
    REG_CORRECT_THROTTLE_MS = 2000

    #: [泵相宽限 2026-11-13·对齐 C AM_PUMP_PHASE_GRACE_MS=4000] 泵写路径
    #: 的前置在线判定是**单拍瞬时值**：总线一轮停滞的抖动窗会把"可写"
    #: 误报成"离线"，一次性失败即中止会把可跑的生产误杀。与阀相同款纪律：
    #: 首败起算宽限、留在泵相逐拍重投（重建任务重发），过限才按与一次性
    #: 失败相同的文字/类别（ACTION_FAILED）中止。C 端 HsfServerAutoMode.c
    #: 已是此口径，Python 端此前一次性下发、任一失败立即中止——两端对齐。
    PUMP_PHASE_GRACE_MS = 4000

    def __init__(self, ctx, log=None, on_reset=None):
        self.ctx = ctx
        self._log = log or (lambda msg: None)
        #: [现场复位按钮 → 变频器故障复位 2026-11-25] 由 app 装配时注入
        #: 的**同步**回调（app 内部用 ensure_future 投递异步的 0x2000=7）。
        #: 默认 None → 单测里构造 AutoController 不必提供，行为零变化。
        #: 现场复位按钮（DI15 的 reset_edge）触发，与界面 op=4 同源同效
        #: （两处都给变频器下发故障复位，否则变频器锁在故障里起不来）。
        self._on_reset = on_reset
        #: [设备掉线保护 2026-12-03] 启动前置闸的**可注入回调**（app 装配时
        #: 经 set_offline_block_fn 注入）：返回非空文本 → start_preconditions
        #: 拒启动（文本原样给调用方）。远程 op=1、现场启动按钮、启动灯
        #: ready 三处都走 start_preconditions → 一处注入全覆盖。
        #: 缺省 None → 单测里构造 AutoController 不必提供，行为零变化。
        self._offline_block_fn = None
        self._running = False
        self._last_step_ms = 0
        #: 相位：idle / valves / pumps / running / estop（PHASE_*，供
        #: status()/KEY_AUTO_PHASE/日志阅读）。
        self.phase = self.PHASE_IDLE
        #: 急停锁存（与 C 侧 XAutoController 同口径）：急停后必须复位才允许
        #: 再次启动，避免"按住急停松手就自动恢复运行"。由 app 的线协议
        #: 四板斧（AUTO_OP_ESTOP / AUTO_OP_RESET）驱动。
        self._estop_latched = False
        #: 是否**见到过**急停回路正常。见 _check_estop 里"两个必须区分的情形"：
        #: 首帧未到时读不到，不能当成急停锁存（否则开机就锁死）。
        self._estop_ever_ok = False
        self._estop_boot_warned = False
        #: 急停"状态未知"（None）的连续拍计数（见 _check_estop：
        #: 持续 ESTOP_NONE_LATCH_TICKS 拍才锁存，单拍读不算急停）。
        self._estop_none_streak = 0
        #: **累计自动运行时长**（毫秒；2026-11-12 用户定案：主界面显示
        #: 「自动运行 天 时 分 秒」）。
        #:
        #: [为什么在服务端计时] 客户端计时会因**断线/重启/换客户端**失真
        #: （客户端重启后本地计数从 0 开始，两端数字对不上）。服务端是唯一
        #: 事实源：控制器自己累加，客户端只显示。
        #:
        #: [只在 running 时累加] _run_accum_ms 是"已结算"的累计；running
        #: 期间的那一段用 _run_start_ms 到现在的差值补上（run_ms() 算）。
        #: 停止/急停时把这一段结算进累计（多次运行**累计**而非单次）。
        self._run_accum_ms = 0
        self._run_start_ms = 0
        # ---- 产水量/清洗量**长期累计**（2026-12-01 用户口径）----
        # 流量计的正累计值按**当前模式的统计归属**记入产水量或清洗量：
        #   · `_produce_total` / `_clean_total` = 已结算的长期累计（m³）；
        #   · `_stat_mode` = 当前归属（proto.AUTO_STAT_MODE_*；none=不计）；
        #   · `_stat_committed` = 本段开始时对应累计的**起点值**；
        #   · `_stat_zero` = 本段开始时流量计正累计读数（表复位/断线恢复时
        #     重新对齐）；`_stat_delta()` 用「当前读数 − 零点」算本段增量。
        # `_stat_stale` = 上一次读流量计失败（离线/无值）→ 恢复后先重新
        # 对齐零点，**不把断线期间表走过的量算进来**（那段时间不属于任何
        # 模式，算进去就是虚假产量）。`_stat_last_delta` = 最近一次成功
        # 算出的本段增量：读不到时**冻结**在它上面（累计停住而不是回落到 0）。
        self._produce_total = 0.0
        self._clean_total = 0.0
        self._stat_mode = proto.AUTO_STAT_MODE_NONE
        self._stat_zero = None
        self._stat_committed = 0.0
        self._stat_last_delta = 0.0
        self._stat_stale = False
        #: [长期累计 cfg 持久化 2026-12-15] 上一次把产水量/清洗量写进 cfg
        #: 的时刻（单调毫秒；0 = 还没写过）。运行中每 STAT_PERSIST_MS 节流
        #: 一次；结算沿/清零沿**强制**写（见 _persist_totals_throttled）。
        self._stat_last_persist_ms = 0
        #: 全停动作的投递记录（诊断：最近一次触发的批次序号）。
        self._stop_all_seq = 0
        #: [按钮灯 2026-11-24] 本次全停是否发了"关阀复位"命令、阀是否
        #: 还没全部到位（app 每拍据此把停止灯继续闪）。无反馈的阀不参与。
        self._stop_close_pending = False
        #: 在队报警（FIFO）。语义对齐 C 侧 XAutoController 报警面：
        #: raiseAlarm 入队（满挤最旧，永不因满而丢新告警）；takeAlarm 取走
        #: 即消费（一条只该推一次）。app 每拍循环 take 并经 XLink 发布
        #: （TOPIC_AUTO_ALARM），见 app._auto_step。
        self._alarms = collections.deque(maxlen=self.ALARM_CAPACITY)

        # ---- 模式序列状态（2026-11-11 三模式）----
        #: 本轮**正在跑**的自动模式 id（produce/backwash/rinse/drain）；
        #: 组合循环时是**当前子阶段**。
        self.mode = ""
        #: **用户选中的模式**（= C 端 s_mode；2026-11-18 板端实锅新增）。
        #:
        #: [为什么要与 self.mode 分账] 老口径把「粘性（下次启动按哪个模式
        #: 跑）」与「本轮运行中的模式/循环子阶段」挤在同一个 self.mode →
        #:   · 运行中改下拉被拒（op=5 怕改写正在跑的子阶段）→ 粘性停在
        #:     旧值 → **现场启动按钮按旧模式启动**（而屏幕上的启动带
        #:     模式下拉 → 两者不一致，现场以为按钮坏了）；
        #:   · 组合循环跑到一半时 self.mode 是子阶段，粘性信息丢失。
        #: C 端早就分账（s_mode / s_cycleStage）→ 本端口径向 C 端对齐：
        #: selected_mode 只记「用户的选择」（op=5 记它、落盘它），
        #: **现场启动按钮用它**；self.mode 只管运行中。
        #: 空串 = 从未选过（现场启动被拒，提示先在客户端选模式）。
        self.selected_mode = ""
        #: 报警锁存：模式序列报警（阀超时/设备不可用/启动失败）后必须按
        #: 复位才能再启动（用户口径「有报警没复位的话，不能启动」）。
        self._fault_latched = False
        #: 阀相目标表 {valve_index: want_open}（start() 时按配置定型）。
        self._valve_targets = {}
        #: 已收到"命令受理"的阀（避免每拍重发；失败阀按 VALVE_CMD_RETRY_MS
        #: 节流重发）。
        self._valve_cmd_acked = set()
        #: 本相位起始时刻（单调毫秒；阀相超时判定用）。
        self._phase_at = 0
        #: 阀相截止时刻（start() 时按 move_timeout+宽限定型）。
        self._valve_deadline_ms = 0
        #: 泵相的下发状态：None=未下发；否则是 [Task] 列表（等结果）。
        self._pump_tasks = None
        #: [泵相宽限 2026-11-13·对齐 C AM_PUMP_PHASE_GRACE_MS] 泵写路径的
        #: 前置在线判定是**单拍瞬时值**（总线一轮停滞的抖动窗会把"可写"
        #: 误报成"离线"）：首败起算宽限、留在泵相逐拍重投，过限才按
        #: ACTION_FAILED 中止。0 = 未在宽限中。
        self._pump_deadline_ms = 0
        #: 宽限期首败原因（过限中止时用它，与 C s_pumpFirstErr 同口径——
        #: 重试期间错误会刷，中止文案报**第一因**）。
        self._pump_first_err = ""
        #: 模式序列的异步任务（阀命令/泵启动），防 GC 并在完成时自动摘除。
        self._phase_tasks = set()
        #: [换相策略 2026-11-14] 走「保持上一模式状态」的泵，且**新模式
        #: 不选它** → 换相途中它仍在转 → 泵相必须把它停掉（否则一直转）。
        #: 存设备 id（"stirPump"/"inletPump"）。
        self._carry_pending_stop = set()
        # ---- 调节阀闭环（2026-12-05 用户口径：固定开度 / 流量 PID）----
        #: rid -> 最近一次**已受理**的开度（%）；None/缺键=本轮还没下过命令。
        self._reg_last = {}
        #: rid -> 在途命令 Task（同一台不叠发）。
        self._reg_tasks = {}
        #: rid -> 在途目标（成功受理后写回 _reg_last）。
        self._reg_pending = {}
        #: rid -> PID 状态 {"i","prev_err","t"}（换相/启动重置）。
        self._reg_pid = {}
        #: 下一拍闭环更新时间（AUTO_VC_TICK_MS 节流；执行器是慢设备）。
        self._reg_next_ms = 0
        # ---- 加药计量泵频率闭环（2026-12-12）----
        #: 最近一次**已下发**的频率百分比（float）；只下发变化的档位
        #: （避免每秒 FC06 刷总线）。None = 还没下发过。
        self._dosing_pump_last_pct = None
        #: 在途写频率 Task（同一台不叠发）。
        self._dosing_pump_task = None
        # ---- 阀开度→流量自学习（2026-12-10）----
        #: rid -> {"flow": 上拍流量, "ticks": 连续稳定拍数,
        #:          "open": 对应开度}（换相/启动重置，表本体存 cfg 不重置）。
        self._learn_stable = {}
        #: 本轮已跃迁过的阀（偏差回落到阈值内或换相时清除，防反复跳）。
        self._learn_jumped = set()
        # ---- 组合模式「自动」的循环调度（2026-11-12 用户定案）----
        #: 本轮是不是组合模式（"auto"）；组合模式下 self.mode 是**当前子
        #: 阶段**（produce/backwash/rinse），界面显示的也是它。
        self._cycle_root = ""
        #: 当前子阶段起始时刻（单调毫秒）；各子阶段的定时从它起算。
        self._cycle_stage_at = 0
        #: 循环配置快照（启动时取一次；运行期改配置不打断当前循环，
        #: 下一轮启动生效 —— 与"模式配置运行期生效、下次启动用"的口径一致）。
        self._cycle_cfg = {}
        #: **记住的循环子阶段**（2026-11-12 用户定案「停止/急停后从停止的
        #: 状态继续运行，除非按了复位」）：
        #:   · 停止/急停时把当前子阶段记在这里；
        #:   · 下次启动组合模式时**从它继续**（不是从头回到产水）；
        #:   · 按「复位」清空 → 下次从头开始。
        #: [为什么记在控制器里而不是客户端] 服务端是唯一事实源：客户端
        #: 重启/换端都不该丢"流程走到哪一步了"。
        #:
        #: [2026-11-26 实例化] 阶段记忆改按**实例下标**记
        #: （`_cycle_resume_idx`）——同 mode 可重复出现在实例列表里，
        #: mode id 无法区分是第几个。`_cycle_resume_mode` 降为**显示用**
        #: 的 mode id（与下标同进同退：快照/回显/老断言都还认它）。
        self._cycle_resume_mode = ""
        self._cycle_resume_idx = -1
        #: **当前实例下标**（运行态；0 基，-1=不在循环。实例化后循环的
        #: "当前阶段"以它为准——`self.mode` 只是当前实例的 mode id，同
        #: mode 多实例时分不清）。
        self._cycle_stage_idx = -1
        #: **暂停那一刻的实例下标**（停止＝暂停；与 `_pause_mode` 配对）。
        self._pause_stage_idx = -1
        #: **当前第几轮**（2026-11-27 顶层循环次数 topRepeat）：1-based，
        #: 0 = 不在循环。一轮 = 展开计划（含嵌套组重复）全部阶段跑完、
        #: **从末位回绕到首实例**（只有回绕点才 +1，见 `_cycle_tick`）。
        #: 人按停止＝暂停 → **保留**（再启动续跑不清零）；复位与「轮次跑完
        #: 自动停止」→ 归 0（下次启动第 1 轮）。
        self._cycle_round = 0
        #: **触发持续时间计时**（2026-12-01 用户「瞬时误差值不该触发切换」）：
        #: 键 = "press"/"press1"/"press2"/"turb1"/"turb2"，值 = 该触发
        #: **连续满足**的起始时刻（单调毫秒）。命中但未计满时保留继续观察，
        #: 非 hit / 读不到值（None）即清零重计；换相/复位/停止（暂停）清空
        #: → 恢复/换相后重新计时（安全侧）。hold=0 时计时照样记但不影响
        #: 判定（0>=0 恒真，与既有无去抖同拍切完全一致）。
        self._cycle_trig_since = {}
        # ---- 搅拌电机扩展（延迟启动/启动时长）2026-12-17 ----
        #: 当前实例的**延迟启动**时长（毫秒；0=未启用→泵相立即启动）。
        #: 在 `_begin_mode_phase` 按当前实例重算（前提 devices 勾 stirPump）。
        self._stir_delay_ms = 0
        #: 当前实例的**启动时长**上限（毫秒；0=未启用→一直跑到模式切换）。
        self._stir_run_limit_ms = 0
        #: 泵相待启标记：勾了延迟 → 泵相不下发搅拌 START，进运行相后才
        #: 按 `_stir_delay_due_ms` 排程（`_step_stir_schedule` 驱动）。
        self._stir_delay_pending = False
        #: 延迟启动到期时刻（单调毫秒；0=没有待启）。
        self._stir_delay_due_ms = 0
        #: 搅拌**真正启动**时刻（启动时长从这里起算；0=未在计时）。
        #: 立即启动＝进运行相那刻；延迟启动＝延迟到期真正下发 START 成功
        #: 那刻；换相 carry 保持运行的＝换相那刻。
        self._stir_run_started_ms = 0
        # ---- 暂停态（停止＝暂停）2026-11-19 用户口径 ----
        #: 「自动模式下**不管是哪个模式运行**，按下停止后都要**保留停止时候
        #: 的状态**，之后按启动是**继续运行**，而不是从头开始，**特别是
        #: 定时器时间要保留**，除非按过**复位按钮**（屏幕上的或实体的）」。
        #:
        #: [为什么要另立一套状态] 旧口径只有 `_cycle_resume_mode`（**只记
        #: 组合循环的子阶段**）且**不记计时** → ① 单模式根本不记（口径说
        #: "不管是哪个模式"）② 组合循环恢复时阶段计时**从 0 重来**
        #: （"定时器时间没保留"的根因：`_clear_phase_state()` 把
        #: `_cycle_stage_at` 清了，`start()` 又重新取 now）。
        #:
        #: [记三样] ① `_pause_root`：暂停时的**根模式**（"auto" 组合循环
        #: / 单模式 id）；② `_pause_mode`：暂停时的**模式**（组合循环时＝
        #: 子阶段，单模式时＝模式本身）；③ `_pause_elapsed_ms`：暂停**那一
        #: 刻**该阶段的**已用时长**（毫秒）—— 续跑时**接着走**的关键。
        self._paused = False
        self._pause_root = ""
        self._pause_mode = ""
        self._pause_elapsed_ms = 0
        # ---- 累计自动运行时长：**启动时从持久化恢复** ----
        # （2026-11-12 用户定案「这个时间要服务端持久化」：服务端重启不
        # 归零；写 cfg 的 runtime 节，与 run_mode 同一套路。）
        self._run_accum_ms = self.ctx.load_run_ms()
        self._run_start_ms = 0
        #: 运行中周期性落盘的间隔（毫秒）：断电/崩溃最多丢这个窗口的时长。
        self.RUN_PERSIST_MS = 60000
        #: [长期累计 cfg 持久化 2026-12-15] 运行中每 10 秒节流把产水量/
        #: 清洗量写进 cfg runtime 节；结算沿/清零沿立即强制写（不等节流）。
        self.STAT_PERSIST_MS = 10000
        # [粘性模式恢复 2026-11-13] 重启后从持久化恢复上次选中的模式——
        # 否则现场启动按钮被拒「未选择自动模式」（物理键路径用粘性）。
        restored = self.ctx.load_mode()
        if restored:
            self.mode = restored
            # [粘性分账 2026-11-18] 恢复的是「用户选中的模式」→ 运行中
            # 模式与粘性都归位（现场启动按钮按它跑）。
            self.selected_mode = restored
            self._log("自动运行：粘性模式从持久化恢复 [%s]" % restored)

    # ---- 生命周期 ----
    def start(self, now_ms=None, mode=""):
        """进入自动运行（幂等）。调用方**必须先自行判定条件**是否满足。

        :param mode: 本轮要跑的自动模式 id（produce/backwash/rinse）。
            空串 = 沿用上次选中的模式（现场启动按钮路径）；从未选过且
            又不给 → 返回 False（没有模式就没有动作序列，跑了等于没跑）。

        [为什么不在这里判条件] 条件（模式/急停/锁存/模式配置）的判定需要
        上下文，分散在两个入口：线协议 `_h_auto_control`（远程命令，要逐条
        回错因）和 `_handle_buttons`（现场按钮，只记日志）。两边判定条件
        相同但报错方式不同，故由调用方判、这里只做状态迁移。

        [停止＝暂停 2026-11-19] 用户口径：「自动模式下**不管是哪个模式
        运行**，按下停止后都要**保留停止时候的状态**，之后按启动是
        **继续运行**，而不是从头开始，**特别是定时器时间要保留**，除非
        按过复位按钮」→ 本方法启动时先问一句"有没有暂停态可续跑"：
          · 有且模式对得上 → **续跑**（同一模式/同一阶段，阶段计时**接着
            走**；相位机照常走一遍：阀相（等阀到位）→ 泵相（按该模式配置
            决定是否启泵）→ 运行相）；
          · 没有 → 与原来一样从头开始。
        """
        if self._running:
            return False
        # 重新启动 → 上一轮停止的"等阀关完"窗口作废（阀相会重新按目标动）。
        self._stop_close_pending = False
        # ---- ① 续跑判定（停止＝暂停）----
        #    请求的模式 = 载荷里的模式 / 粘性 / 上次的模式（与既有口径同）。
        want_mode = mode or self.selected_mode or self.mode
        plan = self._resume_plan(want_mode)
        resume_elapsed = 0
        if plan is not None:
            root, stage, resume_elapsed, resume_idx = plan
            # 续跑 → 根模式按**暂停态**（组合循环仍是 auto；客户端把服务端
            # 报的"子阶段"回填进下拉时也不能把粘性改成单模式 → 物理启动
            # 按钮仍按组合循环跑）。
            mode = root
            if root == proto.AUTO_MODE_AUTO:
                # 组合循环：从**记住的实例下标**继续（不是从头回到首实例）。
                self._cycle_resume_mode = stage
                self._cycle_resume_idx = int(resume_idx)
            # 暂停态被"消费"：这一轮跑起来后就不再是暂停态了。
            self._paused = False
            self._pause_root = ""
            self._pause_mode = ""
            self._pause_stage_idx = -1
            self._pause_elapsed_ms = 0
            self._log("自动运行：续跑（模式[%s]%s，已用 %d ms 接着走）"
                      % (self._mode_name_of(root),
                         ("阶段[%s]" % self._instance_title_of(stage))
                         if (root == proto.AUTO_MODE_AUTO and stage) else "",
                         resume_elapsed))
        elif self._paused:
            # 换了模式 → 旧的暂停态作废（它属于上一次运行）→ 从头开始。
            self._clear_pause("启动了其它模式")
        if mode:
            self.mode = mode
            # [粘性分账 2026-11-18] 这次启动用的模式也是「用户选中的模式」
            # → 粘性跟着更新 → 之后按现场启动按钮也是这个模式（与屏幕上
            # 的启动按钮同效）。
            self.selected_mode = mode
            self.ctx.persist_mode(self.selected_mode)
        if not self.mode:
            self._log("自动运行：拒绝启动 —— 未选择自动模式"
                      "（先在客户端主界面选模式）")
            return False
        self._running = True
        self.phase = self.PHASE_VALVES
        self._last_step_ms = 0
        # [累计运行时长起算 2026-11-12] 只有自动运行**真的起来了**才计时
        # （"已启动"这一刻起算；此前累计保留，多次运行是累加）。
        self._run_start_ms = self.ctx.now_ms() if now_ms is None \
            else int(now_ms)
        # [组合模式「自动」= 循环调度 2026-11-12] 启动时进入**参与列表的
        # 第一个**子阶段，后续由压差/定时在列表里推进（_cycle_tick）。
        # [2026-11-26 实例化] 列表=实例对象列表；当前阶段以**实例下标**
        # 记账（`_cycle_stage_idx`），同 mode 多实例不再混淆。
        if self.mode == proto.AUTO_MODE_AUTO:
            self._cycle_root = proto.AUTO_MODE_AUTO
            # [配置快照] 启动时取一次：运行期改配置不打断当前循环（下一轮
            # 启动生效），与"模式配置下次启动用"的口径一致。
            self._cycle_cfg = self._cycle_config()
            # [参与列表 2026-11-26 实例化] 实例列表**有序**：第一个＝起始
            # 实例，末位回绕首位。
            stages = self._cycle_stages()
            first_inst = stages[0] if stages else \
                {"mode": proto.AUTO_CYCLE_MODES_DEF[0]}
            first = str(first_inst.get("mode")
                        or proto.AUTO_CYCLE_MODES_DEF[0])
            # [从记住的实例继续 2026-11-12] 上次停止/急停时走到哪一步，就
            # 从那一步继续（不是从头）；按过复位则记忆已清 → 从头。
            # [按下标 2026-11-26] 记忆是实例下标（`_cycle_resume_idx`），
            # mode id 只作显示；下标越界（实例列表被改短）→ 记日志、从
            # idx=0 开始、阶段计时从头。
            resume_idx = int(getattr(self, "_cycle_resume_idx", -1))
            resume = self._cycle_resume_mode
            # [2026-11-27 工作流] 除下标越界外，还要比对**该下标的 mode 名**
            # 与记忆的 mode：暂停期间改过实例顺序/内容时，只判长度会按下标
            # 跑成新列表里的另一个模式（回显「从 rinse 继续」实际跑 produce）。
            _idx_mode_ok = False
            if 0 <= resume_idx < len(stages):
                try:
                    _idx_mode_ok = (
                        str((stages[resume_idx] or {}).get("mode") or "")
                        == str(resume or ""))
                except Exception:                   # noqa: BLE001
                    _idx_mode_ok = False
            if 0 <= resume_idx < len(stages) and _idx_mode_ok:
                self._cycle_stage_idx = resume_idx
                self.mode = str(stages[resume_idx].get("mode") or first)
            else:
                if resume or resume_idx >= 0:
                    # [记忆失效 2026-11-26 / 2026-11-27] 实例列表被改短、
                    # 或该下标的模式已变 → 记一行日志，从**首实例**开始。
                    self._log("自动循环：记住的阶段[%s]已不在参与循环的"
                              "实例列表里 → 从首个实例[%s]开始"
                              % (self._mode_name_of(resume), first))
                # 阶段换了（记忆失效）→ 阶段计时也从头（不能把上一个阶段的
                # 用时算到新阶段头上）。
                resume = ""
                self._cycle_resume_mode = ""
                self._cycle_resume_idx = -1
                self._cycle_stage_idx = 0
                self.mode = first
            # [粘性落盘落 "auto" 而不是子阶段 2026-11-16 审计·对齐 C]
            # 落盘的粘性是「现场启动按钮按哪个模式跑」的事实源。原来这里
            # persist_mode(子阶段 id) → 服务端重启后粘性="rinse" 而
            # _cycle_root/_cycle_resume_mode 都是内存态（已丢）→ 现场按键
            # 按**单模式**跑顺洗、永不回到产水（循环链断了）。C 端粘性恒存
            # "auto"（子阶段分账在 s_cycleStage）→ 两端对齐：粘性落
            # "auto"，重启后按键重跑循环（从产水开始——阶段记忆本就是
            # 进程内的，与 C 同口径）。
            # [粘性分账 2026-11-18 审计] 落盘**用户选中的模式**，不是
            # 硬写 "auto"：运行中 op=5 选了别的模式时，内存里是用户的
            # 选择，落盘必须保留 → 服务端重启后粘性不丢（否则物理
            # 启动按钮按旧模式跑）。正常循环路径 selected_mode 本来
            # 就是 "auto" → 行为与原来一致。
            self.ctx.persist_mode(self.selected_mode or
                                 proto.AUTO_MODE_AUTO)
            # [续跑 2026-11-19] 阶段计时**接着走**（不是从 0 重来）：把
            # 暂停那一刻的已用时长补回起点 → 剩余时间接着算。
            self._cycle_stage_at = (self.ctx.now_ms() - resume_elapsed
                                    if resume else self.ctx.now_ms())
            # [顶层循环次数 2026-11-27] 轮次记账：
            #   · 有记忆阶段（resume 非空）→ **续跑**（停止＝暂停）→ 保留
            #     已跑到的轮次（人按停止不清零；没有记录的老状态/夹具记 1）；
            #   · 无记忆（记忆失效/复位后/首次）→ 全新一轮 → 从第 1 轮开始。
            # 总轮数读启动快照 `_cycle_cfg`（运行期改 topRepeat 不打断当前
            # 循环 → 停止再启动才生效，与 instances 同口径）。
            if not resume:
                self._cycle_round = 1
            elif int(getattr(self, "_cycle_round", 0) or 0) <= 0:
                self._cycle_round = 1
            self._log("自动运行：组合模式从[%s]继续"
                      % self._mode_name())
        else:
            # [单模式 2026-11-27] 不在组合循环里 → 轮次不可用（0）。
            self._cycle_round = 0
        # [产量/清洗量累计 2026-12-01] 运行真的起来了才起算本模式的统计段
        # （续跑也一样：此时 self.mode 已是续跑的那一步）。
        self._stat_enter(self.mode)
        self._begin_mode_phase()
        self._sync_station()
        return True

    def _resume_plan(self, want_mode):
        """判定这次启动是不是"续跑"（停止＝暂停）。

        :param want_mode: 本次请求要跑的模式 id（组合循环＝"auto"）。
        :return: None（不是续跑 → 从头开始）或
                 **(root_mode, stage, elapsed_ms, stage_idx)**
            · root_mode  = 续跑时的**根模式**（"auto" 或单模式 id）
            · stage      = 续跑时的**模式**（组合循环＝子阶段；单模式＝模式）
            · elapsed_ms = 该阶段**已用时长**（毫秒；续跑时**接着走**）
            · stage_idx  = 该阶段的**实例下标**（2026-11-26 实例化；单模式
              = -1）——续跑从记忆下标继续（同 mode 多实例不再混淆）

        [为什么"记住的子阶段"也算续跑] 组合循环暂停时，服务端把
        autoMode 报成**子阶段**（"下次将从哪一步继续"）→ 界面把下拉
        对齐成子阶段 → 人再按启动时发上来的是**子阶段 id**。若不认它，
        "继续运行"会退化成"单模式重跑"（循环链与阶段计时全丢）→ 与用户
        口径相悖。但**用户主动选过单模式**时（op=5 改了粘性）那是新的
        意图 → 从头开始。
        """
        if not self._paused:
            return None
        want = str(want_mode or "")
        if self._pause_root == proto.AUTO_MODE_AUTO:
            if want in ("", proto.AUTO_MODE_AUTO):
                return (proto.AUTO_MODE_AUTO, self._pause_mode,
                        self._pause_elapsed_ms, self._pause_stage_idx)
            if (want == self._pause_mode
                    and self.selected_mode in ("", proto.AUTO_MODE_AUTO)):
                # 界面把"子阶段"回填进下拉后按启动 → 仍按组合循环续跑。
                return (proto.AUTO_MODE_AUTO, self._pause_mode,
                        self._pause_elapsed_ms, self._pause_stage_idx)
            return None
        # 单模式：只有**同一个模式**才续跑（换了模式＝新的意图 → 从头）。
        if want in ("", self._pause_root):
            return (self._pause_root, self._pause_root,
                    self._pause_elapsed_ms, -1)
        return None

    def _capture_pause(self, now_ms=None):
        """把"正在跑的运行态"记成**暂停态**（停止＝暂停）。

        [用户口径 2026-11-19] 「按下停止后都要保留停止时候的状态，之后
        按启动是继续运行，而不是从头开始，特别是定时器时间要保留」。

        [记四样] ① 根模式（组合循环 "auto" / 单模式 id）② 模式（组合
        循环时＝**子阶段**；单模式时＝模式本身）③ 该阶段的**已用时长**
        （毫秒）—— 续跑时**接着走**的关键；④ 该阶段的**实例下标**
        （2026-11-26 实例化：同 mode 多实例时按 idx 续跑）。

        [必须在 `_clear_phase_state()` 之前调] 那里会清掉 `_cycle_root`
        与 `_cycle_stage_at`（计时起点）→ 记晚了就什么都留不下。

        [只在真的在跑时记] 幂等的重复停止（本来就没在跑）不该动暂停态
        （模式轮询里每拍都会调 stop()）。
        """
        if not self._running:
            return
        now = self.ctx.now_ms() if now_ms is None else int(now_ms)
        was_cycle = (self._cycle_root == proto.AUTO_MODE_AUTO)
        self._paused = True
        self._pause_root = (proto.AUTO_MODE_AUTO if was_cycle else self.mode)
        self._pause_mode = self.mode
        if was_cycle:
            self._pause_stage_idx = self._cycle_stage_index()
        else:
            self._pause_stage_idx = -1
        if was_cycle and self._cycle_stage_at:
            self._pause_elapsed_ms = max(0, now - self._cycle_stage_at)
        else:
            # 单模式没有阶段定时（跑多久由人按停止决定）→ 无已用时长可留。
            self._pause_elapsed_ms = 0
        # [触发持续时间计时清零 2026-12-01] 暂停不保留"触发已连续满足多久"
        #（那不是暂停态要记的四样之一）→ 停止即清；续跑恢复后**重新计时**
        #（安全侧——停机窗口里工况已变，旧计时带过去会把"未观察过连续性"
        # 的切换放行）。
        self._cycle_trig_since = {}
        self._log("自动运行：已暂停（模式[%s]%s，已用 %d ms 保留）"
                  % (self._mode_name_of(self._pause_root),
                     ("阶段[%s]" % self._instance_title_of(
                         self._pause_stage_idx))
                     if was_cycle else "",
                     self._pause_elapsed_ms))

    def _clear_pause(self, reason=""):
        """清掉暂停态（模式 + 阶段 + 计时 + 实例下标）——下次启动从头开始。

        [谁会调] ① 复位（人工确认现场 → 状态与时间都重置，2026-11-19
        用户口径）② 启动时换了模式（旧的暂停态属于上一次运行）。
        """
        if not (self._paused or self._cycle_resume_mode):
            return
        self._paused = False
        self._pause_root = ""
        self._pause_mode = ""
        self._pause_stage_idx = -1
        self._pause_elapsed_ms = 0
        self._cycle_resume_mode = ""
        self._cycle_resume_idx = -1
        if reason:
            self._log("自动运行：暂停态已清空（%s）" % reason)

    @property
    def paused(self):
        """有没有"暂停的运行态"可续跑（停止＝暂停）。"""
        return bool(self._paused)

    def pause_info(self):
        """暂停态摘要（供状态快照/测试查询）。

        :return: {"paused":bool, "root":str, "mode":str, "elapsedMs":int,
                  "stageIdx":int}（stageIdx=实例下标，-1=无）
        """
        return {
            "paused": bool(self._paused),
            "root": self._pause_root,
            "mode": self._pause_mode,
            "elapsedMs": int(self._pause_elapsed_ms),
            "stageIdx": int(getattr(self, "_pause_stage_idx", -1)),
        }

    #: 循环子阶段（组合模式「自动」内部）的**协议稳定 id**。
    #:
    #: [2026-11-18 起不再决定链的形状] 参与循环的模式与顺序改由配置决定
    #: （auto.cycle 的 cycle_modes）→ 这三个常量只作**常见阶段 id**（默认
    #: 列表的首/中间/末阶段、日志与文案），不再用来拼链。
    _CYCLE_PRODUCE = "produce"
    _CYCLE_BACKWASH = "backwash"
    _CYCLE_RINSE = "rinse"

    def _mode_cfg_for(self, mode):
        """模式/实例**统一的参数表**（auto.modes 键形）。

        [2026-11-26 实例化] 组合模式运行中读**当前快照里的实例**（参数
        自带：设备/转速/方向/加速度/两复位/两换相策略——实例参数不再与
        auto.modes 公用）；单模式路径与旧快照（无实例）仍读 auto.modes
        （口径不变）。

        :return: dict，键形与 `ctx.auto_mode_config` 一致（camelCase 协议
            键）→ 下游（阀目标/泵启动/设备校验/复位开关/策略）零改动。
        """
        # [当前实例优先] 运行中按 `_cycle_stage_idx` 定位（同 mode 多实例
        # 时首个匹配 ≠ 当前实例）；传**别的** mode（换相目标）时退回按
        # mode id 找首个匹配。
        # [2026-11-27 工作流实证] **单模式绝不能取循环实例**：stop() 保留
        # `_cycle_cfg` 快照（供应暂停表盘）而 `_clear_phase_state` 只清
        # root/idx；原实现不看 root 就取 `_current_instance()` → 停过组合
        # 循环后再跑单模式，阀目标/转速/加速度/阀复位全取旧实例。现在只在
        # 组合循环（root=auto）时才走实例；单模式直接读 auto.modes。
        inst = None
        if self._cycle_root == proto.AUTO_MODE_AUTO:
            cur = self._current_instance()
            if cur is not None and str(cur.get("mode") or "") == str(mode or ""):
                inst = cur
            else:
                inst = self._cycle_instance_of(mode)
        if inst is not None:
            return {
                "devices": list(inst.get("devices") or []),
                "stir_rpm": inst.get("stir_rpm", proto.AUTO_STIR_RPM_DEF),
                "stir_reverse": bool(inst.get("stir_reverse", False)),
                proto.AUTO_MODE_STIR_ACCEL_RPM_S: inst.get(
                    "stir_accel_rpm_s", proto.AUTO_STIR_ACCEL_RPM_S_DEF),
                proto.AUTO_MODE_RESET_VALVES_ON_STOP: bool(inst.get(
                    "reset_valves_on_stop",
                    proto.AUTO_MODE_RESET_VALVES_ON_STOP_DEF)),
                proto.AUTO_MODE_RESET_VALVES_ON_ESTOP: bool(inst.get(
                    "reset_valves_on_estop",
                    proto.AUTO_MODE_RESET_VALVES_ON_ESTOP_DEF)),
                proto.AUTO_MODE_STIR_SWITCH: str(inst.get(
                    "stir_switch_policy") or proto.AUTO_SWITCH_POLICY_DEF),
                proto.AUTO_MODE_INLET_SWITCH: str(inst.get(
                    "inlet_switch_policy") or proto.AUTO_SWITCH_POLICY_DEF),
                # [2026-12-13] 加药计量泵/加药调节阀换相策略（逐实例）。
                proto.AUTO_MODE_DOSING_PUMP_SWITCH: str(inst.get(
                    "dosing_pump_switch_policy")
                    or proto.AUTO_SWITCH_POLICY_DEF),
                proto.AUTO_MODE_DOSING_VALVE_SWITCH: str(inst.get(
                    "dosing_valve_switch_policy")
                    or proto.AUTO_SWITCH_POLICY_DEF),
                proto.AUTO_MODE_DOSING_STIR_SWITCH: str(inst.get(
                    "dosing_stir_switch_policy")
                    or proto.AUTO_SWITCH_POLICY_DEF),
                # [产量/清洗量归属 2026-12-01] 逐实例配置（空串 = 按模式 id
                # 推导缺省，见 proto.resolve_stat_mode）。
                proto.CYCLE_INST_STAT_MODE: str(inst.get("stat_mode") or ""),
                # [逐实例调节阀 2026-12-05] 实例级覆盖表（空表 = 沿用模式级
                # 配置，见 _valve_control_for）。
                proto.AUTO_VC_KEY: dict(inst.get("valve_control") or {}),
            }
        return self.ctx.auto_mode_config(mode)

    def _valve_control_for(self, cfg_map, mode, rid):
        """调节阀生效配置：模式级配置 + 实例覆盖（缺省完全沿用模式级）。

        [键形宽取] `_mode_cfg_for` 产出的参数表是 camelCase（valveControl），
        而循环**展开计划**里的实例对象是内部 snake_case（valve_control）→
        两种都认，两个调用链（运行期 / 启动前设备校验）同一口径。
        """
        base = (self.ctx.valve_control_config(mode, rid) if mode
                else proto.default_valve_control(rid))
        sub = None
        if isinstance(cfg_map, dict):
            doc = cfg_map.get(proto.AUTO_VC_KEY)
            if not isinstance(doc, dict):
                doc = cfg_map.get("valve_control")
            if isinstance(doc, dict):
                sub = doc.get(rid)
        return proto.clamp_valve_control(rid, sub, base=base)

    def apply_runtime_valve_control(self, doc):
        """[2026-12-17 主界面过滤卡] 热改**运行中**自动对象的调节阀控制参数。

        载荷（= CONFIG_SET 的 `runtimeValveControl` 子节）：
            {rid: {mode, openPct, flowSet, ...}}
        rid ∈ proto.AUTO_VC_DEVICES；每个 rid 的三个工艺键**可部分更新**
        （只覆盖 doc 里出现的键，其余沿用当前生效值）。

        [硬约束] 只更新运行对象的 valveControl 配置，**不** stop/换相/清
        `_reg_pid`/改 `mode`/改 `phase`。下一拍 `_step_regulators` 现读生效。
          · 单模式：写 `cfg.auto[self.mode].valveControl[rid]`（模式级，
            由 app 收尾 save 落盘持久化）；
          · 组合循环：定位当前 stage 的顶层 `_owner`，写
            `_cycle_cfg["instances"][owner]["valve_control"][rid]`（展开计划
            是浅拷贝，必须改原始实例才生效）+ 同步写
            `cfg.auto_cycle["instances"][owner]["valve_control"][rid]` 并
            save 持久化（重启后也保留）。

        :return: (ok, err, echo)。echo = {rid: 生效值（clamp 归一化视图）}；
            失败 echo=None。
        """
        # 防御：调用方若把整个 CONFIG_SET 文档传进来，解开子节再处理。
        if isinstance(doc, dict) and "runtimeValveControl" in doc:
            doc = doc.get("runtimeValveControl")
        if not self.running:
            return (False,
                    "仅在自动运行时可热改（当前手动模式请用固定开度下发）",
                    None)
        if not isinstance(doc, dict) or not doc:
            return False, "runtimeValveControl 必须是非空对象", None

        app = getattr(self.ctx, "_app", None)
        cfg = getattr(app, "cfg", None) if app is not None else None

        # ---- 先整包校验（fail-closed），全部通过才统一写，避免半截生效 ----
        prepared = {}
        for rid, sub in doc.items():
            if rid not in proto.AUTO_VC_DEVICES:
                return False, "未知的调节阀：%s" % rid, None
            if not isinstance(sub, dict):
                return False, "%s 的控制参数必须是对象" % rid, None
            fields = {}
            if proto.AUTO_VC_MODE in sub:
                vm = str(sub.get(proto.AUTO_VC_MODE) or "")
                if vm not in (proto.AUTO_VC_MODE_FIXED,
                              proto.AUTO_VC_MODE_FLOW):
                    return False, (
                        "%s 控制方式非法：%s（fixed/flow）" % (rid, vm))
                fields[proto.AUTO_VC_MODE] = vm
            # [停用计量泵呈现] 与 _auto_vc_view / valve_control_config 同口径：
            # 两台都停用时的 dosingValve.openPct 存泵频率，值域放宽到 1~180。
            pump_freq = (rid == "dosingValve" and cfg is not None
                         and not bool(getattr(cfg, "enable_dosing_flow", True))
                         and not bool(getattr(cfg, "enable_dosing_valve", True)))
            for key, lo, hi in (
                    (proto.AUTO_VC_OPEN_PCT, proto.AUTO_VC_OPEN_PCT_MIN,
                     proto.AUTO_VC_OPEN_PCT_MAX),
                    (proto.AUTO_VC_FLOW_SET, proto.AUTO_VC_FLOW_SET_MIN,
                     proto.AUTO_VC_FLOW_SET_MAX)):
                if key not in sub:
                    continue
                if pump_freq and key == proto.AUTO_VC_OPEN_PCT:
                    lo, hi = proto.AUTO_VC_FREQ_MIN, proto.AUTO_VC_FREQ_MAX
                try:
                    val = float(sub.get(key))
                except (TypeError, ValueError):
                    return False, "%s.%s 需要数字" % (rid, key), None
                fields[key] = max(lo, min(hi, val))
            prepared[rid] = fields

        def _merge_into(vm):
            """按 prepared 部分更新一份 valveControl 表（只覆盖显式键）。"""
            for rid, fields in prepared.items():
                cur = vm.get(rid) or proto.default_valve_control(rid)
                new = dict(cur)
                new.update(fields)
                vm[rid] = new

        if self._cycle_root == proto.AUTO_MODE_AUTO:
            # ---- 组合循环：改原始实例（浅拷贝的展开 stage 改了不生效）----
            stages = self._cycle_stages()
            idx = self._cycle_stage_index()
            owner = None
            if 0 <= idx < len(stages):
                owner = stages[idx].get("_owner")
            instances = (self._cycle_cfg.get("instances")
                         if isinstance(self._cycle_cfg, dict) else None)
            try:
                oi = int(owner)
            except (TypeError, ValueError):
                oi = -1
            if not isinstance(instances, list) or not (0 <= oi < len(instances)):
                return False, "无法定位当前循环实例（组合模式热改失败）", None
            inst = instances[oi]
            if not isinstance(inst, dict):
                return False, "当前循环实例配置损坏（组合模式热改失败）", None
            # 原始实例（_cycle_cfg）必须改——展开计划是浅拷贝，改 stage 无效。
            vc_map = inst.get("valve_control")
            if not isinstance(vc_map, dict):
                vc_map = {}
                inst["valve_control"] = vc_map
            _merge_into(vc_map)
            # 同步持久化到 cfg.auto_cycle（与运行快照是两份独立 dict）。
            cyc = getattr(cfg, "auto_cycle", None) if cfg is not None else None
            cyc_insts = cyc.get("instances") if isinstance(cyc, dict) else None
            if isinstance(cyc_insts, list) and 0 <= oi < len(cyc_insts) \
                    and isinstance(cyc_insts[oi], dict):
                cvc = cyc_insts[oi].get("valve_control")
                if not isinstance(cvc, dict):
                    cvc = {}
                    cyc_insts[oi]["valve_control"] = cvc
                _merge_into(cvc)
            if cfg is not None:
                try:
                    cfg.save()
                except Exception:                       # noqa: BLE001
                    pass
        else:
            # ---- 单模式：写模式级 cfg.auto[self.mode]（收尾 save 落盘）----
            mode = self.mode
            mc = (getattr(cfg, "auto", None) or {}).get(mode) \
                if cfg is not None else None
            if not isinstance(mc, dict):
                return False, "当前自动模式配置缺失（热改失败）", None
            vc_map = mc.get(proto.AUTO_VC_KEY)
            if not isinstance(vc_map, dict):
                vc_map = {}
                mc[proto.AUTO_VC_KEY] = vc_map
            _merge_into(vc_map)

        # 回显生效值（模式级 + 实例覆盖，同 _valve_control_for 口径）。
        cfg_map = self._mode_cfg_for(self.mode)
        echo = {rid: self._valve_control_for(cfg_map, self.mode, rid)
                for rid in prepared}

        self._log("自动控制：运行中热改调节阀（%s）：%s"
                  % (getattr(self, "mode", ""),
                     ",".join(sorted(prepared))))
        return True, "", echo

    def _cycle_instance_of(self, mode):
        """当前循环快照里**首个** mode 匹配的实例；不在循环 → None。

        [单模式路径] `_cycle_root` 非组合 → None → 读 auto.modes（口径
        不变）。同 mode 多实例时返回首个——**设备/策略等逐实例消费**
        应走 `_cycle_stage_idx` 定位（见 `_current_instance`）。
        """
        if self._cycle_root != proto.AUTO_MODE_AUTO:
            return None
        for inst in (self._cycle_cfg.get("instances") or []):
            if isinstance(inst, dict) and \
                    str(inst.get("mode") or "") == str(mode or ""):
                return inst
        return None

    def _current_instance(self):
        """当前实例对象（按 `_cycle_stage_index` 定位）；取不到 → None。

        [用 hybrid 定位] `_cycle_stage_index` 先看状态量、不一致时按
        mode id 兜底 → 直改 `ctl.mode` 的老夹具/诊断路径也能拿到正确实例。
        """
        stages = self._cycle_stages()
        idx = self._cycle_stage_index()
        if 0 <= idx < len(stages):
            return stages[idx]
        return None

    def _instance_title_of(self, idx_or_mode):
        """实例标题（「产水模式#2」）——日志/错误文案的实例消歧。

        :param idx_or_mode: 实例下标（按快照定位）或 mode id（按首个匹配）。
        """
        stages = self._cycle_stages()
        titles = proto.cycle_instance_titles(stages)
        if isinstance(idx_or_mode, int):
            if 0 <= idx_or_mode < len(titles):
                return titles[idx_or_mode]
            return str(idx_or_mode)
        for i, inst in enumerate(stages):
            if str(inst.get("mode") or "") == str(idx_or_mode or ""):
                return titles[i] if i < len(titles) else str(idx_or_mode)
        return self._mode_name_of(idx_or_mode)

    def _inst_duration_ms(self, base):
        """**当前实例**某组 (启用,值,单位) ⇒ 毫秒（延迟/时长/强制共用）。

        :param base: "stir_delay" / "stir_run" / "force_run"。
        [为什么读原始实例] `_mode_cfg_for` 返回的是重建的固定键表（不透传
        新字段）。
        [必须先看 root] `_current_instance()` 在单模式下会按 mode id 兜底
        取**旧循环快照**里的实例（stop() 保留 `_cycle_cfg`、
        `_clear_phase_state` 只清 root/idx——2026-11-27 实锅同款）⇒ 不看
        root 的话「停过组合循环再跑单模式」会拿到旧实例的延迟/时长。
        非组合循环（root≠auto）→ 恒 0＝功能不生效。
        """
        if self._cycle_root != proto.AUTO_MODE_AUTO:
            return 0
        inst = self._current_instance()
        if inst is None:
            return 0
        return proto.cycle_inst_duration_ms(inst, base)

    def _begin_mode_phase(self, mode=None):
        """按当前（或指定）模式重建**阀相目标**并重置相位计时。

        [为什么抽出来] 手动启动与**循环换相**共用同一套"按模式配置开/关
        阀"的逻辑；换相时不能复用 start()（那会重置运行态与计时）。

        [2026-11-26 实例化] 阀目标按**目标实例**的设备清单定型（换相时
        `_cycle_switch` 先改 `_cycle_stage_idx` 再调这里 → `_mode_cfg_for`
        读到的就是目标实例）；单模式仍读 auto.modes。
        """
        if mode:
            self.mode = mode
            # [换相粘性 2026-11-18 审计] 同 start()：落**用户选中的模式**
            #（子阶段只在内存推进）；运行中改选过则保留用户的选择，
            # 否则服务端重启后粘性丢失 → 物理启动按钮按旧模式跑。
            self.ctx.persist_mode(self.selected_mode or
                                 proto.AUTO_MODE_AUTO)
        # ---- 阀相目标：选中阀开、未选阀关（2026-11-11 用户口径）----
        # 未配置点位的阀不进目标表（不能自动操作，也不等它到位）。
        selected = set(self._mode_cfg_for(self.mode).get("devices")
                       or [])
        # [搅拌电机扩展 2026-12-17] 本实例的延迟启动/启动时长：从**原始
        # 实例**读（`_mode_cfg_for` 的重建表不含这两组键；单模式无实例
        # → 0＝既有立即启动/不限时口径）。前提 devices 勾了 stirPump。
        if "stirPump" in selected:
            self._stir_delay_ms = self._inst_duration_ms("stir_delay")
            self._stir_run_limit_ms = self._inst_duration_ms("stir_run")
        else:
            self._stir_delay_ms = 0
            self._stir_run_limit_ms = 0
        # 新相位没有"待启的延迟"（泵相会按上面算出的 delay 重新置位）；
        # `_stir_run_started_ms` 不在这里清——换相 carry 保持运行的搅拌
        # 已在 `_apply_switch_policies` 里把锚点记成换相时刻。
        self._stir_delay_pending = False
        self._stir_delay_due_ms = 0
        self._valve_targets = {}
        for i in range(self.ctx.valve_count()):
            if not self.ctx.valve_ready(i):
                continue
            self._valve_targets[i] = ("valve%d" % (i + 1)) in selected
        self._valve_cmd_acked = set()
        self.phase = self.PHASE_VALVES
        now = self.ctx.now_ms()
        self._phase_at = now
        self._valve_deadline_ms = (now + self.ctx.valve_move_timeout_ms()
                                   + self.VALVE_PHASE_GRACE_MS)
        self._pump_tasks = None
        # [调节阀 2026-12-05] 换相/启动 → 闭环积分与节拍重置（新模式的
        # 设定/实测都变了，旧积分没有意义）；最近受理开度**保留**——模式
        # 不选该阀时要据此把它关回。
        self._reg_pid = {}
        self._reg_next_ms = 0
        # [加药计量泵 2026-12-12] 新模式/换相 → 允许按新公式重发一次频率。
        self._dosing_pump_last_pct = None
        self._dosing_pump_task = None
        # [自学习 2026-12-10] 换相/启动允许重新跃迁一次；稳定拍计数重置
        # （样本表本体存 cfg，跨模式/重启保留，不清）。
        self._learn_jumped = set()
        self._learn_stable = {}

        # [泵相宽限 2026-11-13] 新一轮泵相的宽限窗口重置（换相也走这里——
        # C 端 amStepValves 进泵相时同款清零）。
        self._pump_deadline_ms = 0
        self._pump_first_err = ""
        opens = [i + 1 for i, w in self._valve_targets.items() if w]
        closes = [i + 1 for i, w in self._valve_targets.items() if not w]
        self._log("自动运行：模式[%s] 阀相（开%s 关%s）"
                  % (self._mode_name(),
                     ("阀" + "、阀".join(str(n) for n in opens)) if opens
                     else "无",
                     ("阀" + "、阀".join(str(n) for n in closes)) if closes
                     else "无"))

    def stop(self, now_ms=None, stop_devices=False, reason="",
             reset_valves=None, clear_pause=False, capture_pause=True):
        """退出自动运行（幂等）。

        :param stop_devices: True = 顺带**停全部设备**（切手动/急停走这条）
        :param reason: 日志里写明原因（"切回手动" / "急停" / …）
        :param reset_valves: True/False = 强制"关阀复位/保持现状"；
            None（缺省）= **按当前模式的配置**（2026-11-12 用户定案：
            每个模式可分别设「停止时/急停时是否关阀复位」）。
        :param capture_pause: True（缺省）= 普通停止 → 记暂停态（停止＝
            暂停，下次启动续跑）；False = **不要暂停记忆**（2026-11-27
            「轮次跑完自动停止」用它：下次启动从首实例、第 1 轮开始）。

        [stop_devices 的默认值必须是 False] 线协议上人主动按"停止自动运行"
        只是停控制器，不该顺带把变频器断电 —— 那会让"停止自动运行"变成
        一个比"停设备"更重的动作，反而没人敢按。全停只在**安全场景**
        （切回手动、急停）发生，由调用方显式要求。
        [模式序列残留清理] stop 后阀目标/泵任务全部作废（phase 回 idle）；
        self.mode 保留（粘性：下次现场启动按钮仍跑上次选的模式）。
        [切模式不受本配置影响] 切回手动/切到自动走的是**既有安全契约**
        （「切换模式 → 关闭所有设备」，含阀），调用方显式传
        reset_valves=True；新配置只管"停止/急停"这两条路径。
        [记住循环子阶段] 停止时把当前子阶段记下来（下次启动从那一步继续），
        必须在 `_clear_phase_state()` **之前**记 —— 那里会清掉 _cycle_root。
        [停止＝暂停 2026-11-19] 用户口径：「自动模式下**不管是哪个模式运行**，
        按下停止后都要**保留停止时候的状态**，之后按启动是**继续运行**，不是
        从头开始，**特别是定时器时间要保留**，除非按过复位按钮」→ 停止把
        运行态记成**暂停态**（根模式 + 模式/阶段 + 阶段已用时长），相位报
        "paused"；下次 start() 命中暂停态 → **续跑**（同一模式、同一阶段、
        计时接着走）。**阀是否复位仍按本方法的 reset_valves 口径**（逐模式
        `resetValvesOnStop` / 急停 `resetValvesOnEstop`）—— 这条不动。
        [粘性模式还原 2026-11-13·对齐 C] start() 组合分支把 self.mode 改写
        成子阶段；C 端 s_mode 始终保持 "auto"（子阶段分账在 s_cycleStage）。
        不还原的话，停止后**不带 mode 的启动**（现场按钮/远程粘性）会把
        单个子模式当普通单模式跑（_cycle_root 不再置位 → 循环链断）。
        本轮是组合模式就在收尾把 self.mode 还原为 "auto"。
        """
        was_cycle = (self._cycle_root == proto.AUTO_MODE_AUTO)
        # [产量/清洗量累计 2026-12-01] 停止（人按停止/切模式/故障停机/轮次
        # 跑完都走这里）→ 结算当前统计段（幂等：不在段内直接返回）。
        self._stat_leave()
        # [阀复位配置要先于 mode 还原读取 2026-11-16 审计] 组合循环里
        # self.mode 是**当前子阶段**，「停止时是否关阀复位」按子阶段配置
        # 取（2026-11-12 逐模式口径）；而下面还原粘性会把 mode 改回 "auto"
        # → 之后 _reset_valves_on_stop() 读到的是组合根的配置（通常缺省）
        # → 子阶段配的「停止不复位阀」被静默忽略。→ 先取配置、再还原。
        if reset_valves is None:
            reset_valves = self._reset_valves_on_stop()
        # [停止＝暂停 2026-11-19] 把"停止时候的状态"记成暂停态（模式 +
        # 阶段 + 阶段已用时长）→ 之后按启动是**续跑**而不是从头开始。
        # 必须在 `_clear_phase_state()` **之前**记（那里清掉 _cycle_root 与
        # _cycle_stage_at＝计时起点）。
        # [capture_pause=False 2026-11-27] 「轮次跑完自动停止」不要暂停记忆
        # （下次启动从首实例、第 1 轮开始）→ 连"记住阶段"一起跳过（否则日志
        # 说"下次从这一步继续"、实际从头，现场看不明白）。
        if capture_pause:
            self._remember_cycle_stage()
            self._capture_pause(now_ms)
        self._clear_phase_state()
        # [切模式＝重来 2026-11-19 用户口径] 切模式路径传
        # clear_pause=True → 停止后**清掉暂停态**（下次启动从头），
        # 只有**人按停止**（普通停止命令）才保留暂停态等续跑。
        if clear_pause:
            self._clear_pause()
        if was_cycle and self.mode != proto.AUTO_MODE_AUTO:
            self.mode = proto.AUTO_MODE_AUTO
        if not self._running:
            # 即使控制器已经停了，安全场景仍要保证设备真停
            # （可能上一次全停部分失败，这里补一次）。
            if stop_devices:
                self.stop_all_devices(reason, reset_valves=reset_valves)
                self._sync_station()
            return False
        self._running = False
        # [相位＝暂停 2026-11-19] 有暂停态 → 报"paused"（界面据此显示
        # "暂停中（还剩 X）"）；没有（本来就没在跑 / 已复位）→ 仍是 idle。
        self.phase = self.PHASE_PAUSED if self._paused else self.PHASE_IDLE
        # [累计运行时长结算 2026-11-12] 把本次运行的一段并进累计。
        self._settle_run_time()
        self._log("自动运行：已停止%s（阀%s）"
                  % ("（%s）" % reason if reason else "",
                     "复位关回" if reset_valves else "保持现状"))
        if stop_devices:
            self.stop_all_devices(reason, reset_valves=reset_valves)
        self._sync_station()
        return True

    def _settle_run_time(self):
        """把本次运行的一段并进累计（停止/急停时调用），并**持久化**。"""
        if self._run_start_ms:
            now = self.ctx.now_ms()
            if now > self._run_start_ms:
                self._run_accum_ms += now - self._run_start_ms
        self._run_start_ms = 0
        # [持久化 2026-11-12] 累计是**跨重启**的总量 → 每次结算即落盘。
        self.ctx.persist_run_ms(self._run_accum_ms)

    def run_ms(self, now_ms=None):
        """**累计**自动运行时长（毫秒；running 时算到当前）。

        [为什么客户端不自己计] 客户端断线/重启就归零，两端数字对不上；
        服务端是唯一事实源（控制器自己累加，跨多次运行保留）。
        """
        total = self._run_accum_ms
        if self._running and self._run_start_ms:
            now = self.ctx.now_ms() if now_ms is None else int(now_ms)
            if now > self._run_start_ms:
                total += now - self._run_start_ms
        return int(total)

    # ---- 产水量 / 清洗量长期累计（2026-12-01 用户定案）----
    #
    # [口径] 流量计的**正累计**值按当前模式的统计归属（逐实例 statMode，
    # 空串按模式 id 推导：产水→产水量、反洗/顺洗→清洗量、其余不记）记入
    # 两个长期累计。累计是**长期**的：模式换相/停止/急停只"结算"不"
    # 清零"；人工复位（reset）也**不清**（那是"确认现场"，不是"清账"）。
    #
    # [为什么不用"停止时的表读数 − 启动时的表读数"] 停止那一刻若流量计
    # 离线/无值，差值会算错（拿上一次的旧读数）；故运行中每拍都按
    # 「当前读数 − 零点」记 live，结算时把它并进 committed。

    def set_stat_totals(self, produce, clean):
        """启动恢复：把两个长期累计灌进来（App 调用）。

        [cfg 优先、历史兜底 2026-12-15 用户口径] 服务端重启后累计不归零：
        恢复顺序由 App 的 start_storage 决定——先读 cfg runtime 节
        （produce_total_m3/clean_total_m3）；**缺键**（老配置/首次）才回落
        历史最新行（latest_stat_totals）。本方法只负责灌值：非法值按 0
        处理（坏库行不能让服务端起不来）。
        [历史行照写] 历史表 produce_total/clean_total 两列继续按采样写入
        （审计 + 历史页）；只是不再作为首选恢复源。
        """
        def _num(value):
            try:
                return max(0.0, float(value))
            except (TypeError, ValueError):
                return 0.0

        self._produce_total = _num(produce)
        self._clean_total = _num(clean)
        # 若当前已有统计段（正常启动路径没有），起点值跟着新总量走：
        # 零点清空 → 下一拍读到表读数时重新对齐（不把旧零点之前的量重算）。
        if self._stat_mode == proto.AUTO_STAT_MODE_PRODUCE:
            self._stat_committed = self._produce_total
            self._stat_zero = None
            self._stat_last_delta = 0.0
            self._stat_stale = False
        elif self._stat_mode == proto.AUTO_STAT_MODE_CLEAN:
            self._stat_committed = self._clean_total
            self._stat_zero = None
            self._stat_last_delta = 0.0
            self._stat_stale = False

    # ---- 长期累计：清零 / 节流落盘（2026-12-15 用户口径）----
    def _persist_totals_throttled(self, now_ms, force=False):
        """把产水量/清洗量写 cfg runtime 节（10s 节流；force=True 立即写）。

        [为什么节流] 运行中每拍累计都在涨——不能每 tick 写整份 cfg JSON。
        每 STAT_PERSIST_MS（10s）节流落一盘；结算沿（_stat_leave）、清零沿
        与退出（settle_on_exit）传 force=True 立即写（断电/崩溃最多丢一个
        10s 窗口）。
        [写 live 值] 运行中 _produce_total/_clean_total 还是**已结算**值，
        本段增量在 _stat_delta 里 → 落盘走 stat_totals()（含实时增量），
        否则 10s 节流在单个长时段里写的一直是段初值（断电丢整段）。
        重启加载后再进入新段时 _stat_enter 会以灌入值为 committed 起点
        （不双计）。
        [异常隔离] 落盘失败只记日志不外冒（本方法在 tick/结算路径被调）。
        """
        try:
            now = self.ctx.now_ms() if now_ms is None else int(now_ms)
        except Exception:                           # noqa: BLE001
            now = 0
        if not force:
            last = int(getattr(self, "_stat_last_persist_ms", 0) or 0)
            # [首次必须能写] 0 = 还没写过 → 不按"距上次不足"拒（last=0 是
            # 未写哨兵，不是"在 0 时刻写过"）。
            if last and (now - last) < int(self.STAT_PERSIST_MS):
                return False
        self._stat_last_persist_ms = now or 1
        try:
            produce, clean = self.stat_totals()
        except Exception:                           # noqa: BLE001
            produce, clean = self._produce_total, self._clean_total
        try:
            self.ctx.persist_stat_totals(float(produce), float(clean))
        except Exception as exc:                    # noqa: BLE001
            self._log("产水量/清洗量节流落盘失败：%s" % exc)
        return True

    def clear_produce_total(self):
        """产水量清零（0x0127 op=1；**只清产水量**，清洗量不变）。

        [运行中清零对齐] 若当前统计段归产水量（_stat_mode=produce）→
        `_stat_committed=0`、零点清 None 重新对齐（下一拍读到表读数时
        重新起算，不把旧零点之前的差值补回来）。清洗段不受影响。
        [落盘] 立即强制写 cfg runtime（清零沿不等 10s 节流）。
        [历史行] 不插 0 基准行（与加药量清零不同：产水/清洗量按实时累计
        写历史，下一采样行自然反映清零后的值）。
        """
        self._produce_total = 0.0
        if self._stat_mode == proto.AUTO_STAT_MODE_PRODUCE:
            self._stat_committed = 0.0
            self._stat_zero = None
            self._stat_last_delta = 0.0
            self._stat_stale = False
        self._persist_totals_throttled(self.ctx.now_ms(), force=True)
        return True

    def clear_clean_total(self):
        """清洗量清零（0x0127 op=2；**只清清洗量**，产水量不变）。

        口径同 clear_produce_total：正在统计清洗量时段时对齐零点/committed。
        """
        self._clean_total = 0.0
        if self._stat_mode == proto.AUTO_STAT_MODE_CLEAN:
            self._stat_committed = 0.0
            self._stat_zero = None
            self._stat_last_delta = 0.0
            self._stat_stale = False
        self._persist_totals_throttled(self.ctx.now_ms(), force=True)
        return True

    def _stat_flowmeter(self):
        """流量计设备对象（未装配 → None）。"""
        app = getattr(self.ctx, "_app", None)
        return getattr(app, "flowmeter", None)

    def _stat_reading(self):
        """流量计**正累计**当前读数（m³）；离线/无值/异常 → None。

        [不抛] 本方法在 tick（遥测/历史快照）里每拍调用一次；tick 里
        抛一条异常 = 本拍逻辑中断（AGENTS：tick 异常等于停摆）→ 设备对象
        的任何怪状态都只按"读不到"处理。
        """
        try:
            fm = self._stat_flowmeter()
            if fm is None or not getattr(fm, "online", False):
                return None
            raw = getattr(fm, "forward_total", None)
            if raw is None:
                return None
            return float(raw)
        except Exception:                           # noqa: BLE001
            return None

    def _stat_mode_for_mode(self, mode):
        """某模式/实例的**统计归属**（produce/clean/none）。"""
        cfg = self._mode_cfg_for(mode) or {}
        return proto.resolve_stat_mode(cfg, mode)

    def _stat_delta(self):
        """本统计段内流量计正累计的**增量**（m³；读不到 → 0）。

        [三个边界]
          · 读不到（离线/无值）→ **冻结**在最近一次成功增量上，并记
            `_stat_stale`：恢复后把冻结值并入 committed、**重新对齐零点**，
            断线期间表走过的量不算进任何模式（那不是本模式的产出）；
          · 零点未定 → 以当前读数为零点、增量为 0（进入模式时流量计还没
            上报）；
          · 表复位（读数**回落**）→ 先把已算出的增量并入 committed，再以
            新读数为零点、增量为 0（表清零不代表产量清零）。
        """
        cur = self._stat_reading()
        if cur is None:
            self._stat_stale = True
            return self._stat_last_delta
        if self._stat_zero is None:
            self._stat_zero = cur
            self._stat_stale = False
            self._stat_last_delta = 0.0
            return 0.0
        if self._stat_stale:
            # 断线恢复：断线前已走的量并入 committed；零点对齐到当前读数。
            self._stat_committed += self._stat_last_delta
            self._stat_zero = cur
            self._stat_stale = False
            self._stat_last_delta = 0.0
            return 0.0
        if cur < self._stat_zero - 0.001:
            # 表复位：已走的量并入 committed，零点对齐到复位后的读数。
            self._stat_committed += self._stat_last_delta
            self._stat_zero = cur
            self._stat_last_delta = 0.0
            return 0.0
        self._stat_last_delta = max(0.0, cur - self._stat_zero)
        return self._stat_last_delta

    def _stat_leave(self):
        """结算当前统计段（模式换相/停止/急停/中止时调用；**幂等**）。

        [幂等] 当前不在统计段（`_stat_mode=none`）→ 直接返回，不重复扣减
        —— stop() 会被多条路径调用（普通停止/切模式/轮次跑完/故障停机），
        结算只能发生一次。
        [为什么先算 delta 再取 committed] `_stat_delta()` 在断线恢复/表复位
        时会把已走的增量并进 `_stat_committed`（返回 0）→ 必须先调用它、
        再取 committed，否则 Python 先取了旧的 committed 值（左侧操作数
        先求值）→ 恢复那一拍累计**回落**。
        """
        mode = self._stat_mode
        if mode not in (proto.AUTO_STAT_MODE_PRODUCE,
                        proto.AUTO_STAT_MODE_CLEAN):
            self._stat_last_delta = 0.0
            return
        delta = self._stat_delta()
        live = self._stat_committed + delta
        if mode == proto.AUTO_STAT_MODE_PRODUCE:
            self._produce_total = live
        else:
            self._clean_total = live
        self._stat_mode = proto.AUTO_STAT_MODE_NONE
        self._stat_zero = None
        self._stat_committed = 0.0
        self._stat_last_delta = 0.0
        self._stat_stale = False
        # [结算沿强制落盘 2026-12-15] 换相/停止/急停/中止都会走到这里 →
        # 产水量/清洗量立即写 cfg runtime（不等 10s 节流）。
        self._persist_totals_throttled(self.ctx.now_ms(), force=True)

    def _stat_enter(self, mode):
        """进入某模式的统计段：先结算上一段，再按本模式归属重新起算。"""
        # [产量/清洗量累计 2026-12-01] 清零本段增量（按新归属重新起算）。
        self._stat_leave()
        self._stat_stale = False
        self._stat_last_delta = 0.0
        self._stat_mode = self._stat_mode_for_mode(mode)
        if self._stat_mode == proto.AUTO_STAT_MODE_PRODUCE:
            self._stat_committed = float(self._produce_total)
        elif self._stat_mode == proto.AUTO_STAT_MODE_CLEAN:
            self._stat_committed = float(self._clean_total)
        else:
            # 不归属（放水等）→ 不记；零点留空，避免误算。
            self._stat_committed = 0.0
            self._stat_zero = None
            return
        # 零点取"进入这一刻"的读数；此刻读不到 → None，下一拍成功读到
        # 时由 `_stat_delta` 重新对齐（不把进入之前的量算进来）。
        self._stat_zero = self._stat_reading()

    def stat_totals(self):
        """当前**产水量 / 清洗量**（m³；运行中的一段按实时增量算进去）。

        返回值给遥测（produceTotal/cleanTotal）与历史行（produce_total/
        clean_total）用 —— 同一次调用里 `_stat_delta` 的副作用（对齐零点）
        只影响下一次读数，不影响本次返回值。
        """
        produce = float(self._produce_total)
        clean = float(self._clean_total)
        if self._stat_mode == proto.AUTO_STAT_MODE_PRODUCE:
            delta = self._stat_delta()      # 先算（可能把增量并进 committed）
            produce = self._stat_committed + delta
        elif self._stat_mode == proto.AUTO_STAT_MODE_CLEAN:
            delta = self._stat_delta()
            clean = self._stat_committed + delta
        return (produce, clean)

    def settle_on_exit(self):
        """进程退出收尾：把"正在跑的这一段"结算并落盘（对齐 C shutdown）。

        [为什么要有它] _settle_run_time 只挂在 stop/急停/模式中止三处；
        进程正常退出时若控制器还在跑，最后一段不结算，落盘值最多旧一个
        RUN_PERSIST_MS 周期窗口。未在跑时是空操作（_run_start_ms 已在
        停止/急停/中止路径清零）。
        [长期累计退出结算 2026-12-15] 若此刻还有未结算的统计段（正常停止
        路径已结算过 → 幂等空操作），一并结算并强制落盘。"""
        self._settle_run_time()
        if self._stat_mode in (proto.AUTO_STAT_MODE_PRODUCE,
                               proto.AUTO_STAT_MODE_CLEAN):
            self._stat_leave()
        else:
            self._persist_totals_throttled(self.ctx.now_ms(), force=True)

    def stage_timing(self, now_ms=None):
        """当前阶段（模式）的 **（已运行毫秒, 总毫秒）**。

        总时长由**当前阶段自己的配置**决定（stageCfg）：该阶段启用了
        **定时触发** → 总时长 = 它的 timerMinutes；只按压差切（没启用
        定时）→ 总时长**不可知**（返回 0，客户端只显示「已用 X」）。

        :return: (elapsed_ms, total_ms)
            elapsed_ms = -1：不在自动运行 / 没有阶段（不可知，别编造）
            total_ms   = 0 ：本阶段没有定时（剩余时间不可知）

        [为什么计时起点是 _cycle_stage_at 而不是进 running 相]
        组合循环的有界阶段从**阀相**就开始算了（阀到位、泵启动都占用该
        模式的运行时间）；等进 running 相再起算，反洗就会比配置的 10
        分钟多跑阀/泵那几秒。
        [单模式 / 无界阶段也报"本次已用" 2026-11-23 用户口径]
        「原先所有模式都有运行时长显示，现在没了」：单模式（产水/反洗/
        顺洗/放水）与组合循环里**没有定时**的阶段原先一律 -1/0 → 界面
        显示「运行中 --」。现在只要**在运行**就报**本次运行已用时长**
        （= now - _run_start_ms，与 run_ms 同一套"本次运行"起算口径；
        只是这里不含历史累计），total 仍为 0（剩余时间不可知 → 客户端
        显示「已用 X」而不是编造倒计时）。_run_start_ms 为 0（未真正
        起跑 / 直接构造的状态）时不编造 → 仍 -1/0。
        [有界阶段维持现状] 组合循环里启用了定时的阶段仍报「阶段已用 /
        总时长」（阶段计时从阀相起算，与换相判定同源）。
        [时长口径只有一处 2026-11-18] 原先这里与 `_cycle_tick` **各写一遍**
        → 改一处忘一处就是隐性 bug 面（表盘显示 10 分钟、实际切相是 5
        分钟）。→ 统一走 `_cycle_stage_limit_ms`。
        [暂停态 2026-11-19] 停止（＝暂停）后**仍报记住的阶段与剩余时间**，
        且**冻结在停止那一刻**（暂停期间不继续走表）→ 界面能显示
        「暂停中（还剩 X）」；按启动续跑后表盘从冻结值**接着走**。
        """
        if not self._running:
            # [暂停态 2026-11-19] 停止＝暂停 → 仍报"记住的阶段与剩余时间"。
            # [2026-11-26 实例化] 按**记忆实例下标**（`_pause_stage_idx`）
            # 定位——同 mode 多实例时按 mode id 找 index 会拿错实例
            # （评审问题5）；越界（实例列表被改短）→ 不可知。
            if self._paused and self._pause_root == proto.AUTO_MODE_AUTO:
                stages = self._cycle_stages()
                idx = int(getattr(self, "_pause_stage_idx", -1))
                if not (0 <= idx < len(stages)):
                    return -1, 0
                total_ms = self._cycle_stage_limit_ms(stages[idx])
                return (int(self._pause_elapsed_ms),
                        max(0, int(total_ms)))
            return -1, 0
        now = self.ctx.now_ms() if now_ms is None else int(now_ms)
        if not self._cycle_root:
            # [单模式 · 2026-11-23] 没有阶段定时 → total=0，但"本次运行
            # 已用"是可知的（起跑时刻起算）；_run_start_ms=0 → 不编造。
            return self._run_elapsed_timing(now)
        idx = self._cycle_stage_index()
        if idx < 0:
            # 当前阶段不在参与列表里（配置被改过/记忆阶段失效）→ 不可知，
            # **不编造**一个倒计时。
            return -1, 0
        total_ms = self._cycle_stage_limit_ms(self._cycle_stages()[idx])
        if total_ms <= 0:
            # [组合循环的无界阶段 · 2026-11-23] 与单模式同款要显示"已用"，
            # 但口径取**本阶段**（_cycle_stage_at，换相时重置）——这一行的
            # 语义是"本阶段已用/共"；若拿全程（_run_start_ms）则同一行在
            # 换到有界阶段时数字会突然跳回阶段值，两副口径互相打脸。
            start = self._cycle_stage_at
            if start:
                return int(max(0, now - start)), 0
            return self._run_elapsed_timing(now)
        start = self._cycle_stage_at or now
        elapsed = max(0, now - start)
        return int(elapsed), max(0, int(total_ms))

    def _run_elapsed_timing(self, now):
        """「本次运行已用」的 (elapsed, 0)；未真正起跑 → (-1, 0)。

        [与 run_ms 同源] 同一个 `_run_start_ms`（start() 里"自动运行真的
        起来了"那一刻起算）；区别只是不算历史累计 `_run_accum_ms` ——
        界面这里要的是**本次**运行走了多久。
        """
        if not self._run_start_ms:
            return -1, 0
        return int(max(0, now - self._run_start_ms)), 0

    # ---- 参与循环的实例列表 / 各阶段时长（2026-11-18 配置化；2026-11-26
    #      实例化：阶段=实例对象，按下标记账）----

    def _cycle_stages(self):
        """**循环实例列表**（有序；快照口径；每项=一个实例对象）。

        [2026-11-26 实例化] 阶段列表从「模式 id 列表」改为「实例对象
        列表」：同 mode 可重复出现，当前阶段以 `_cycle_stage_idx` 记账，
        顺序＝循环顺序、末位回绕首位。

        [为什么读快照而不是实时读配置] 运行期改配置**不打断**正在跑的循环
        （口径与"模式配置下次启动生效"一致）→ 循环期间一律用启动时取的
        快照（`self._cycle_cfg`）。

        [旧键兜底] 快照里缺 instances / 为空 → 按旧键（cycle_modes/
        stageCfg/六扁平键）+ auto.modes **现场合成**实例（与 config.load
        同一段合成代码 `proto.synthesize_cycle_instances`）→ 直接喂旧键
        字典的老夹具/老 cfg 对象也能跑（2026-11-18 的承诺保留）。

        [防御] 合成后仍为空（配置坏）→ 返回空列表 → 下标算不出来（-1）→
        换相/表盘都**不动**（宁可不换相也不要崩，绝不 IndexError）。
        """
        # [嵌套组合 2026-11-27] 顶层可以是 group → **递归展开**成扁平
        # 执行序列（组内 children × repeat）；状态机照旧按 `_cycle_stage_idx`
        # 在展开序列上推进，换相/回绕/暂停记忆全部天然支持。展开项自带
        # `_title`（层级路径名，如「组合/产水模式2」）。
        raw = self._cycle_cfg.get("instances")
        if isinstance(raw, list) and raw:
            return proto.expand_cycle_plan(raw)
        # [旧键兜底合成] 用快照里的旧键 + 当前 auto.modes 合成（不入快照，
        # 每次现算——合成是纯函数，无副作用）。
        cfg = getattr(getattr(self.ctx, "_app", None), "cfg", None)
        modes_cfg = getattr(cfg, "auto", None) or {}
        insts = proto.synthesize_cycle_instances(self._cycle_cfg, modes_cfg)
        # [嵌套组合] 统一走 expand（旧键合成结果不含 group，展开是恒等
        # 变换 + 补 `_title`，标题口径与显式实例一致）。
        return proto.expand_cycle_plan(insts)

    def cycle_stages(self):
        """对外：当前**配置**（实时）的循环实例列表（实例对象）。

        [给谁用] 诊断/测试查看"现在这份配置会怎么循环"；app 层的状态回显
        已改按 `_cycle_resume_idx` 有效性判定（2026-11-26），不再做 mode id
        成员判断。
        """
        cfg = getattr(getattr(self.ctx, "_app", None), "cfg", None)
        raw = getattr(cfg, "auto_cycle", None) or {}
        if isinstance(raw.get("instances"), list) and raw.get("instances"):
            # [嵌套组合] 对外也返回**展开后**的执行序列（诊断/测试看到的
            # 就是实际会跑的顺序，含组内重复遍数）。
            return proto.expand_cycle_plan(raw["instances"])
        modes_cfg = getattr(cfg, "auto", None) or {}
        return proto.synthesize_cycle_instances(raw, modes_cfg)

    def cycle_round(self):
        """当前**第几轮**（2026-11-27 顶层循环次数；1-based，0 = 不在循环）。

        [口径] 一轮 = 展开计划（含嵌套组的重复遍数）全部阶段跑完、**从末位
        回绕到首实例**（只有真的回绕才 +1，见 `_cycle_tick`）。
        人按停止＝暂停 → 轮次**保留**（再启动续跑不清零）；复位 / 轮次跑完
        自动停止 → 归 0（下次启动第 1 轮）。
        [为什么还要判"在不在循环"] 轮次是内存量，单模式跑完/停止后停在一个
        历史值上会被界面当成"当前第 N 轮" → 没有运行、没有暂停态、也没有
        阶段记忆时一律报 0（= 不可用，客户端不显示）。
        """
        val = int(getattr(self, "_cycle_round", 0) or 0)
        if val <= 0:
            return 0
        if not (self._running or self._paused
                or self._cycle_resume_mode or self._cycle_root):
            return 0
        return val

    def cycle_round_total(self):
        """配置的**总轮数**（0 = 一直循环；2026-11-27；**快照口径**）。

        [快照口径] 读**启动时取的** `_cycle_cfg`：运行期改 topRepeat 不打断
        当前循环（停止再启动才生效——与 instances 同口径）。从未启动过
        → 快照为空 → 0。
        """
        return _cycle_top_repeat_of(self._cycle_cfg)

    def _cycle_stage_index(self):
        """当前实例下标（快照口径；无效 → -1，不抛异常）。

        [2026-11-26 实例化] 以状态量 `_cycle_stage_idx` 为准（同 mode 多
        实例时按 mode id 找 index 会拿错）。[兜底] 状态与 `self.mode`
        不一致（老夹具直改 mode / 记忆失效）→ 按 mode id 找**首个**匹配
        ——唯一 mode 的老行为逐字保留；重复 mode 的场景只能靠状态量。
        """
        stages = self._cycle_stages()
        idx = int(getattr(self, "_cycle_stage_idx", -1))
        if 0 <= idx < len(stages):
            if str(stages[idx].get("mode") or "") == str(self.mode or ""):
                return idx
        # 兜底：按 mode id 找首个匹配（唯一 mode 时与旧口径等价）。
        for i, inst in enumerate(stages):
            if str(inst.get("mode") or "") == str(self.mode or ""):
                return i
        return -1

    def _cycle_stage_cfg(self, mode=None):
        """当前（或指定 mode 首个）实例的**切换条件**（快照口径）。

        [2026-11-26 实例化] 触发条件直接长在实例上（press/press1/press2/
        timer 四组）。缺省回**定时缺省**（不返回空 dict → 下游不必到处
        判空；空 dict 会让"压差关 + 定时开"变成"两个都关"→ 阶段永不
        切换，是个很难查的坑）。
        """
        stages = self._cycle_stages()
        if isinstance(mode, dict):
            return mode                    # 直接传实例对象（暂停表盘用）
        inst = None
        if mode is None:
            inst = self._current_instance()
        else:
            for i in stages:
                if str(i.get("mode") or "") == str(mode or ""):
                    inst = i
                    break
        if inst is not None:
            return inst
        return dict(proto.CYCLE_INST_DEFAULTS,
                    mode=str(mode or ""), devices=[])

    def _cycle_stage_minutes(self, mode=None):
        """当前实例的**定时分钟数**（实例自带 timer_minutes；越界钳位）。

        [兜底] 实例缺键 → 旧键 backwash/rinse 分钟（向后兼容）→ 缺省
        10 分钟（与旧口径一致的兜底顺序）。
        """
        entry = self._cycle_stage_cfg(mode)
        val = entry.get("timer_minutes")
        if val is None:
            mid = str(entry.get("mode") or mode or "")
            if mid == self._CYCLE_BACKWASH:
                val = self._cycle_cfg_get(
                    "backwash_minutes", proto.AUTO_CYCLE_BACKWASH_MINUTES_DEF)
            elif mid == self._CYCLE_RINSE:
                val = self._cycle_cfg_get(
                    "rinse_minutes", proto.AUTO_CYCLE_RINSE_MINUTES_DEF)
            else:
                val = proto.AUTO_CYCLE_STAGE_MINUTES_FALLBACK
        try:
            val = int(val)
        except (TypeError, ValueError):
            val = proto.AUTO_CYCLE_STAGE_MINUTES_FALLBACK
        return max(proto.AUTO_CYCLE_MINUTES_MIN,
                   min(proto.AUTO_CYCLE_MINUTES_MAX, val))

    def _cycle_stage_limit_ms(self, mode=None, index=0):
        """当前实例的**总时长上限**（毫秒）；0 = 本阶段没有定时（不可知）。

        [统一口径 · 2026-11-18] `stage_timing`（表盘）与 `_cycle_tick`
        （换相判定）原先**各写一遍**时长口径 → 改一处忘一处就是隐性 bug
        （表盘显示 10 分钟、实际 5 分钟就切）。→ 两者都走这里。

        [2026-11-26 实例化] 上限由**实例自己的配置**决定：启用了**定时
        触发** → 上限 = 实例的 timerMinutes；没启用（按压差/压力触发切）
        → 总时长**不可知**（0 → 客户端不编造倒计时）。

        [定时切换支持秒/分钟 2026-12-18] 上限优先按 (值,单位) 三键现算
        （`cycle_inst_timer_ms` 内部先走 `cycle_inst_duration_ms`，三键
        无效——老配置未迁移/值 0——回落旧口径 timer_minutes×60000）。
        **两条路都保留**，老 cfg 零迁移继续跑。
        """
        entry = self._cycle_stage_cfg(mode)
        if not bool(entry.get("timer_enabled", False)):
            return 0
        ms = proto.cycle_inst_timer_ms(entry)
        if ms > 0:
            return ms
        return self._cycle_stage_minutes(mode) * 60000

    def _cycle_config(self):
        """取循环配置快照（cfg.auto_cycle；缺项回缺省）。

        [快照口径 · 2026-11-18] 启动时取一次；运行期改配置**不打断**正在
        跑的循环（下一次启动生效）。

        [2026-11-26 实例化] 快照的**实例列表优先**；缺键/为空（未显式）→
        保留旧键字段（cycle_modes/stage_cfg/六扁平键）——`_cycle_stages`
        会按旧键+auto.modes 现场合成实例（老配置/老 cfg 对象也能跑，
        2026-11-18 的承诺保留）。
        """
        cfg = getattr(getattr(self.ctx, "_app", None), "cfg", None)
        raw = getattr(cfg, "auto_cycle", None) or {}
        modes = proto.normalize_cycle_modes(
            raw.get("cycle_modes"), default=proto.AUTO_CYCLE_MODES_DEF)
        legacy = {
            "press_threshold": raw.get("press_threshold",
                                       proto.AUTO_CYCLE_PRESS_THRESHOLD_DEF),
            "press_compare": raw.get("press_compare",
                                     proto.AUTO_PRESS_COMPARE_GT),
            "timer_fallback": raw.get("timer_fallback",
                                      proto.AUTO_CYCLE_TIMER_FALLBACK_DEF),
            "timer_minutes": raw.get("timer_minutes",
                                     proto.AUTO_CYCLE_TIMER_MINUTES_DEF),
            "backwash_minutes": raw.get(
                "backwash_minutes", proto.AUTO_CYCLE_BACKWASH_MINUTES_DEF),
            "rinse_minutes": raw.get(
                "rinse_minutes", proto.AUTO_CYCLE_RINSE_MINUTES_DEF),
        }
        explicit = proto.normalize_cycle_stage_cfg(
            raw.get("stage_cfg"), default={})
        # [实例优先] 显式实例（≥1 个合法元素）直接用；否则留空 → 旧键
        # 兜底（_cycle_stages 现场合成）。
        insts = proto.normalize_cycle_instances(raw.get("instances"),
                                                default=None)
        out = {
            "enabled": bool(raw.get("enabled",
                                    proto.AUTO_CYCLE_ENABLED_DEF)),
            "press_threshold": float(legacy["press_threshold"]),
            "press_compare": str(legacy["press_compare"]),
            "timer_fallback": bool(legacy["timer_fallback"]),
            "timer_minutes": int(legacy["timer_minutes"]),
            "backwash_minutes": int(legacy["backwash_minutes"]),
            "rinse_minutes": int(legacy["rinse_minutes"]),
            # [2026-11-18 配置化] 参与循环的模式列表（有序）与各阶段的
            # **切换条件**（压差触发 / 定时触发）——旧键快照保留，供
            # 未显式实例时的现场合成。
            "cycle_modes": modes,
            "stage_cfg": proto.build_cycle_stage_cfg(
                modes, legacy=legacy, explicit=explicit),
            # [2026-11-26 实例化] 有序实例列表（可能为空 → 旧键兜底）。
            "instances": insts,
            # [顶层循环次数 2026-11-27] 轮次总数读**启动快照**（运行期改
            # topRepeat 不打断当前循环，停止再启动才生效）。越界/非法按
            # 0（一直循环）口径兜底，不抛异常。
            "top_repeat": _cycle_top_repeat_of(raw),
        }
        return out

    def _cycle_config_error(self):
        """组合模式「自动」的配置校验（**实例版**）。返回 ""（可跑）或拒绝原因。

        [2026-11-26 实例化] 校验对象=**循环实例列表**（旧键配置先合成成
        实例再校验——同一份实例既是启动闸的输入也是运行期的输入 → 闸拦
        住的和跑起来的一致）：
          ① 循环未启用 → 拒；
          ② 实例列表为空 → 拒（文案指路远端设置）；
          ③ **展开计划** < 2 项 → 拒（单项单模式 / 单个组合但只展开出 1 项
             都没有循环意义；与 `_cycle_tick` 的 len(stages)<2 同口径）；
          ④ **某个可运行实例六个触发（压差/压力1/压力2/进水浊度/
             出水浊度/定时）都没开** → 拒（组合按展开后的子实例判）
             （否则该实例永远不切换 → 流程卡死，属配置错误，必须说清楚；
             文案带实例序号「产水模式#2」）；
          ⑤ 每个实例 devices 非空 → 缺了点名（**不写死数量词**）；
          ⑥ 逐实例**设备级**校验（阀未配点位 / 变频器未装 / 泵组未装）
             —— 与单模式分支**同款**（原来循环分支漏了，跑到那个阶段才炸）。
        """
        cfg = self._cycle_config()
        if not cfg["enabled"]:
            return "「自动」循环模式未启用（远端设置 → 自动循环配置）"
        insts = list(cfg.get("instances") or [])
        if not insts:
            # [旧键兜底] 从**本份快照**（cfg 里已含旧键视图）合成实例——
            # 启动闸跑在 start() 之前，此时运行快照 `self._cycle_cfg` 还是
            # 空的 → 必须用刚取的这份（live 配置）合成，否则闸校验的是
            # 另一套配置。
            cfg_app = getattr(getattr(self.ctx, "_app", None), "cfg", None)
            insts = proto.synthesize_cycle_instances(
                cfg, getattr(cfg_app, "auto", None) or {})
        if not insts:
            return ("「自动」循环未配置实例"
                    "（远端设置 → 自动循环配置）")
        # ---- ④ 每个**可运行实例**至少要有一个切换条件 ----
        # [嵌套组合 2026-11-27 实锅] 组合是容器、自身不设触发 → 校验必须
        # 按**展开计划**（组合展开成子实例）逐项做；原实现直接遍历顶层
        # 实例 → 把组合当普通实例判"未设置切换条件"，用户配好组内触发也
        # 启动不了（现场报错「实例 清洗 未设置切换条件」）。
        # [空组显式拒 2026-11-27] 空组在展开时被丢（不参与执行），但用户
        # 建了组却没往里加模式时必须说清楚——否则"以为在跑组、实际跳过"。
        _empty_grp = [str(x.get("title") or "组合") for x in insts
                      if str(x.get("mode") or "") == proto.CYCLE_INST_GROUP
                      and not (x.get("children") or [])]
        if _empty_grp:
            return ("组合 %s 里没有任何模式（请添加或删除该组合）"
                    % "、".join(_empty_grp))
        plan = proto.expand_cycle_plan(insts)
        if not plan:
            return "「自动」循环展开后没有任何可运行模式（组合都是空的？）"
        # [2026-11-27 复核] 判据必须是**展开计划**的长度（不是顶层实例数）：
        # `_cycle_tick` 对 len(stages)<2 直接不换相 → 放行「展开只有 1 项」
        # 的配置会变成"启动成功但永不换相、topRepeat 永不计数/永不自动停"
        # （实测：单个组合只含 1 个子模式且 repeat=1 → 启动成功、10 拍后
        # 仍 running/round=1）。→ 单项单模式、以及"单个组合但展开仅 1 项"
        # 一律在启动闸拒绝，与运行期口径一致。
        if len(plan) < 2:
            return ("「自动」循环展开后只有 %d 个可运行模式（至少需要 2 个："
                    "组合里再加一个模式，或把组合的重复遍数调到 2 以上）"
                    % len(plan))
        for item in plan:
            if not (bool(item.get("press_enabled"))
                    or bool(item.get("press1_enabled"))
                    or bool(item.get("press2_enabled"))
                    or bool(item.get("turb1_enabled"))
                    or bool(item.get("turb2_enabled"))
                    or bool(item.get("timer_enabled"))):
                return ("实例 %s 未设置切换条件"
                        "（压差/进水压力/出水压力/进水浊度/出水浊度/定时"
                        "至少一个）" % item.get("_title"))
        # ---- ⑤ 每个**可运行实例**都配设备（组合本身不算，按展开项）----
        missing = [item.get("_title") for item in plan
                   if not (item.get("devices") or [])]
        if missing:
            return "需要参与循环的实例都配设备，缺：%s" % "、".join(missing)
        # [设备级校验 · fail-closed] 与单模式分支同款（逐实例）。
        for item in plan:
            err = self._device_error_for(item, item.get("_title"),
                                        mode=item.get("mode"))
            if err:
                return err
        return ""

    def _reset_valves_on_stop(self):
        """停止时是否关阀复位。

        [自动模式] **当前实例**配置（2026-11-26 实例化：读取源从
        auto.modes 改为循环快照里的当前实例；无模式/无配置按缺省 True）。
        [手动模式] **一律 True**（2026-11-15 用户口径「手动模式下按下停止
        也能全部关闭」「按下停止也关闭全部球阀」）。手动模式没有工艺序列，
        阀不会正停在"某个必须保持的中间位"，所以现场按停止/急停就该把
        设备与球阀全部停下来。逐实例配置只管自动模式那些序列。
        """
        if not self.ctx.is_auto():
            return True
        cfg_mode = self._mode_cfg_for(self.mode)
        return bool(cfg_mode.get(proto.AUTO_MODE_RESET_VALVES_ON_STOP,
                                 proto.AUTO_MODE_RESET_VALVES_ON_STOP_DEF))

    def _reset_valves_on_estop(self):
        """急停时是否关阀复位。

        [自动模式] **当前实例**配置（2026-11-26 实例化；无配置按缺省
        False —— 自动模式急停默认"阀保持现状"，见 2026-11-12 用户口径）。
        [手动模式] **一律 True**（2026-11-15 用户口径：手动模式下急停也要
        有效果，设备与球阀全部停下来）。手动模式没有工艺序列要保护，
        与自动模式那条"阀可能正停在中间位"的顾虑无关。
        """
        if not self.ctx.is_auto():
            return True
        cfg_mode = self._mode_cfg_for(self.mode)
        return bool(cfg_mode.get(proto.AUTO_MODE_RESET_VALVES_ON_ESTOP,
                                 proto.AUTO_MODE_RESET_VALVES_ON_ESTOP_DEF))

    def _remember_cycle_stage(self):
        """记住当前循环子阶段（停止/急停时调用；非组合模式不做）。

        [为什么要记] 用户口径「停止/急停后不是从头开始，而是从停止的
        状态继续运行，除非按了复位」——流程走到反洗被打断，恢复后应该
        接着反洗干，不是重跑产水。

        [2026-11-26 实例化] 按**实例下标**记（`_cycle_resume_idx`；同 mode
        多实例时 mode id 分不清是第几个）。`_cycle_resume_mode` 同步记
        **显示用** mode id。下标越界（快照异常）→ 不记（恢复不了）。
        """
        if self._cycle_root != proto.AUTO_MODE_AUTO:
            return
        stages = self._cycle_stages()
        idx = self._cycle_stage_index()
        if not (0 <= idx < len(stages)):
            return
        mode_id = str(stages[idx].get("mode") or "")
        if (self._cycle_resume_idx != idx
                or self._cycle_resume_mode != mode_id):
            self._log("自动循环：记住当前阶段[%s]（下次启动从这一步继续）"
                      % self._instance_title_of(idx))
        self._cycle_resume_mode = mode_id
        self._cycle_resume_idx = idx

    def _clear_phase_state(self):
        """作废模式序列的中间状态（阀目标/泵任务/相位时钟）。"""
        self._valve_targets = {}
        self._valve_cmd_acked = set()
        self._pump_tasks = None
        self._phase_at = 0
        self._valve_deadline_ms = 0
        # [换相策略 2026-11-14] 待停的 carry 泵作废（序列已中止/停止 →
        # 不再有"泵相收尾"来停它；停止路径另有全停逻辑兜底）。
        self._carry_pending_stop = set()
        # [循环状态清空 2026-11-12] 停止后不再处于任何子阶段（下一次启动
        # 重新从**首个阶段**开始——参与列表的第一个，2026-11-18 起可配）；
        # 累计运行时间不受影响（在 stop 里另行结算）。
        # [配置快照不清] `_cycle_cfg` 保留最后一次启动时的快照 → 停止后
        # 「记住的阶段」仍能按**当时生效的列表**校验（阶段记忆是内存态，
        # 进程重启即丢，与 C 同口径）。
        # [当前实例下标清 2026-11-26] 离开循环 → `_cycle_stage_idx` 归 -1
        # → `_mode_cfg_for` 对后续单模式运行回落 auto.modes（实例读取只
        # 在组合模式内生效）。
        self._cycle_root = ""
        self._cycle_stage_at = 0
        self._cycle_stage_idx = -1
        # [搅拌排程清理 2026-12-17] 序列已中止/停止 → 延迟待启/运行计时
        # 全部作废（下次启动由 `_begin_mode_phase`/`_on_running_enter`
        # 按当时配置重新记账）。
        self._stir_delay_ms = 0
        self._stir_run_limit_ms = 0
        self._stir_delay_pending = False
        self._stir_delay_due_ms = 0
        self._stir_run_started_ms = 0

    # ---- 报警面（对齐 C 侧 XAutoController_raiseAlarm/takeAlarm 语义）----
    def raise_alarm(self, kind, text, now_ms=None):
        """上报一条报警：入队即返回（满则挤掉最旧一条，**永不因满丢新**）。

        :param kind:  报警类型（proto.AUTO_ALARM_*，数值与 C 侧
                      XAutoControlAlarmKind 逐值一致）。
        :param text:  报警文字（给操作员看；超长按 UTF-8 字节截断）。
        :param now_ms: 发生时刻（单调毫秒；缺省取 ctx.now_ms()）。

        [为什么记账在这里] 与 C 同口径：用户逻辑几十个动作点若各自上报，
        "有没有报警/推没推出去"必然漂移；收敛到本入口后，"在队报警"是
        单一事实源，app 每拍统一 take + 发布 + 入库（一条只推一次）。

        [急停报警由框架自动入队] 见 e_stop()：逻辑层不必（也不该）在
        急停路径上再手动 raise 同一条。
        """
        if now_ms is None:
            now_ms = self.ctx.now_ms()
        self._alarms.append({
            "kind": int(kind),
            "atMs": int(now_ms),
            "text": self._clip_text(text or ""),
        })

    def take_alarm(self):
        """取走最旧一条在队报警（**取走即消费**；一条只该推一次）。

        :returns: {"kind":int, "atMs":int, "text":str}；队列空返回 None。

        [为什么用 take 不用读] 与按键沿（ctx.take_button_edges）同一
        理由：事件只该被消费一次。app 循环 take 到空为止，同一条报警
        绝不会出两次帧。
        """
        if not self._alarms:
            return None
        return self._alarms.popleft()

    def pending_alarm_count(self):
        """在队报警条数（诊断/测试用）。"""
        return len(self._alarms)

    @classmethod
    def _clip_text(cls, text):
        """报警文字按 UTF-8 字节截到 ALARM_TEXT_MAX_BYTES（不截断半字符）。"""
        raw = text.encode("utf-8")
        if len(raw) <= cls.ALARM_TEXT_MAX_BYTES:
            return text
        clipped = raw[:cls.ALARM_TEXT_MAX_BYTES]
        # 尾部若截在多字节字符中间，解码会失败 —— 逐字节回退到能解码为止。
        while True:
            try:
                return clipped.decode("utf-8")
            except UnicodeDecodeError:
                clipped = clipped[:-1]

    def e_stop(self, reason="急停"):
        """急停：停控制器 + 停全部设备 + **锁存**（复位前拒绝启动）。

        [报警随迁移自动入队] 对齐 C 侧 XAutoController_eStop：进入急停态
        即 raise EmergencyStop（"自动运行急停触发（等待人工复位）"）。
        已锁存时重复调用**不再重复报警**（C 同款：已是 EmergencyStop 态
        直接 return false）—— 锁存期间每拍 _check_estop 都会再进这里，
        不挡的话告警队列会被同一条急停灌满。
        [阀是否复位按模式配置 2026-11-12] 急停是人身安全事件：泵与变频器
        必须停（切断动力）；电动球阀在**自动模式**默认保持现状（用户口径
        「按下急停后要停止所有设备(电动球阀可以不动)」）——阀可能正停在中间
        位，此时叠一条"关"命令是叠加未知动作。需要"急停也关阀"的自动模式
        现场在模式配置里勾「急停时复位阀」。
        [手动模式一律关阀 2026-11-15] 手动模式没有工艺序列要保护 → 急停
        把设备与球阀**全部**停下来（用户口径「手动模式下…急停也有效果」）。
        """
        first = not self._estop_latched
        self._estop_latched = True
        self._running = False
        # [产量/清洗量累计 2026-12-01] 急停不走 stop() → 这里同样结算统计段
        # （急停后流量计可能还在走，不结算就会把别的时段的量算进本模式）。
        self._stat_leave()
        self.phase = self.PHASE_ESTOP
        # [累计运行时长结算 2026-11-12] 急停同样结束"正在运行"这一段。
        self._settle_run_time()
        # [阀复位配置要先于 mode 还原读取 2026-11-16 审计] 同 stop()：
        # 「急停时是否关阀复位」按**当前子阶段**配置取；先取后还原，否则
        # 还原成 "auto" 后读到的是组合根配置（子阶段配的「急停复位阀」
        # 被静默忽略）。手动模式强制 true 的口径在 _reset_valves_on_estop
        # 里，不受此处顺序影响。
        reset_valves = self._reset_valves_on_estop()
        # [记住循环子阶段 2026-11-12] 急停也是"停止" → 同样记住走到哪一步，
        # 复位后（解锁）再启动从那一步继续。
        # [粘性模式还原 2026-11-13·对齐 C] 本轮是组合模式 → self.mode 还原
        # 为 "auto"（与 stop() 同口径；否则急停后无 mode 再启动跑成单子模式）。
        if self._cycle_root == proto.AUTO_MODE_AUTO:
            self._remember_cycle_stage()
            if self.mode != proto.AUTO_MODE_AUTO:
                self.mode = proto.AUTO_MODE_AUTO
        # [2026-11-27 工作流实证] 急停同样**清循环运行态**（root/idx/相位）。
        # 原实现只 remember 不 clear → 急停→复位→选单模式启动后，poll 的
        # `if self._cycle_root:` 仍把单模式当组合循环，到实例定时/压差条件
        # 会换相到下一实例。remember 必须在 clear 之前（上面已做）。
        self._clear_phase_state()
        if first:
            # 报警在状态迁移之后入队：app 本拍 take 时快照已含本条。
            self.raise_alarm(proto.AUTO_ALARM_ESTOP,
                             "自动运行急停触发（等待人工复位）")
        self.stop_all_devices(reason, reset_valves=reset_valves)
        self._sync_station()
        self._log("自动运行：急停（已锁存，需复位后才能再次启动；阀%s）"
                  % ("复位关回" if reset_valves else "保持现状"))
        return True

    def reset(self):
        """复位：解除急停锁存与报警锁存，回到停止态（**不重新启动**）。

        [复位解除的是两把锁 2026-11-11] 急停锁存 + 模式序列报警锁存
        （阀超时等）。用户口径：「有报警没复位的话不能启动」「按下急停
        复位后必须再按复位，才可以用启动按钮启动」——两者都是"人工确认
        过现场没问题才准再跑"，由同一个复位按钮一次解除。

        [复位＝清零 2026-11-19] 用户口径：「除非按过**复位按钮**，屏幕上
        的或者**实体的复位**都可以，才会重置状态重置时间」→ 复位把
        **暂停态**（记住的模式/阶段 + 阶段已用时长）一起清掉 → 下次启动
        从头开始。**实体复位按钮走同一条 reset()**（按钮组 DI15 的沿 →
        `_handle_buttons` → `reset()`），所以屏幕与实体两处复位等效。
        """
        # [运行中不可复位 2026-11-18 联调深检] 运行中按复位会把 phase 打回
        # idle 但 _running 仍 True → 序列被架空（阀/泵/变频器保持当前状态
        # 无人管理：压差换相/定时切换全死、RUNNING 相的 60s 周期落盘不再
        # 执行），UI 还显示运行中——与 op=5「运行中不可改选模式」同款口径
        # → 运行中拒绝复位（远程 op=4 与现场复位按钮两个入口同样生效）：
        # 先按停止，再复位。
        if self._running:
            self._log("自动运行：运行中不可复位（请先停止自动运行）")
            return False
        was = self._estop_latched
        had_fault = self._fault_latched
        self._estop_latched = False
        self._fault_latched = False
        self.phase = self.PHASE_IDLE
        # [复位清空"记住的循环子阶段" 2026-11-12] 复位 = 人工确认现场、
        # 流程从头重来 → 下次启动组合模式回到**首个阶段**（参与列表的第一
        # 个，2026-11-18 起不再写死"产水"——列表可以配）。
        # [复位清空"暂停态" 2026-11-19] 用户口径：「除非按过**复位按钮**，
        # 屏幕上的或者**实体的复位**都可以，才会重置状态重置时间」→ 复位
        # 把暂停态（模式 + 阶段 + 阶段已用时长）一起清掉 → 下次启动从头。
        # （实体复位按钮走同一条 reset()，见 _handle_buttons 的 reset_edge。）
        had_pause = bool(self._paused or self._cycle_resume_mode)
        self._clear_pause()
        # [2026-11-27 工作流实证] 复位 = 人工确认现场、流程从头重来 → 循环
        # 运行态一并清空（root/idx/相位/阀目标）。否则急停后复位再启单模式，
        # 残留的 _cycle_root 仍会让 poll 走 _cycle_tick。
        self._clear_phase_state()
        # [顶层循环次数 2026-11-27] 复位 → 轮次归 0（下次启动从第 1 轮开始；
        # 「轮次跑完自动停止」走同一个清零口径，见 `_finish_cycle_rounds`）。
        self._cycle_round = 0
        # [触发持续时间计时清零 2026-12-01] 复位 = 人工确认现场、流程从头
        # 重来 → 触发的连续满足计时一并清掉（下次启动重新起算，安全侧）。
        self._cycle_trig_since = {}
        if had_pause:
            self._log("自动运行：已复位，暂停态与循环阶段记忆清空"
                      "（下次从头开始）")
        self._sync_station()
        if was or had_fault:
            self._log("自动运行：已复位（%s解除，处于停止态）"
                      % "、".join(x for x in
                                  ("急停锁存" if was else "",
                                   "报警锁存" if had_fault else "") if x))
        return was or had_fault

    # ---- 故障锁存（2026-11-15 用户定案）----
    #
    # [用户口径] 「进了报警表的报警要锁存，并自动停止设备，必须手动复位
    #  才可以启动设备」。落到本层的三件事：
    #   ① raise_fault()：设备级故障（变频器故障等）→ 报警 + **锁存** +
    #      **自动停设备**（VFD + 进水泵 + 电动球阀，按模式规则复位阀）；
    #   ② 锁存未解 → **手动模式的远程控制也被拒**（app 层各控制 handler
    #      的闸，见 app.py _fault_gate_blocked）；
    #   ③ clear_fault()：**人工复位**才解锁（自动模式的复位按钮 op=4，或
    #      设备侧的「故障复位」——那是人按的，一样算人工复位）。
    #
    # [与 _abort_mode 的区别] 模式序列中止（阀超时）**不动设备**：阀可能停在
    # 中间位，乱发"关阀"是叠加未知动作；这里是**设备故障**，停机本身就是
    # 保护动作（等价现场按停止）。

    def raise_fault(self, kind, text, now_ms=None, stop_devices=True,
                    enqueue_alarm=True):
        """设备级故障：报警（进报警历史表）+ **锁存** + 自动停设备。

        :param kind: 告警类型（proto.AUTO_ALARM_*）。
        :param text: 告警文字（给操作员看）。
        :param stop_devices: True=顺带停设备（默认）；False=只锁存+报警
            （保护动作类告警已经自己停了，别重复停）。
        :param enqueue_alarm: True=把告警排进自动告警队列（走统一的发布
            + 入库链路）；False=**调用方自己已经发过这条告警**（如运行保护
            ——它要带设备类别 dev 键单独发）→ 别再排一次（否则一条变两条）。
        :return: 是否新发生（False = 已在锁存中，不重复报）。
        """
        now = int(now_ms if now_ms is not None else self.ctx.now_ms())
        was = self._fault_latched
        self._fault_latched = True
        if enqueue_alarm:
            self.raise_alarm(kind, text, now)
        self._log(text + "（已锁存：需手动复位后才能再启动设备）")
        if stop_devices:
            # [与现场停止按钮同款] 停控制器 + 停设备（VFD 减速停 + 进水泵关
            # + 阀按模式规则复位）。
            self.stop(now, stop_devices=True, reason=text)
        else:
            self._sync_station()
        return not was

    def clear_fault(self, reason=""):
        """解除**报警锁存**（不动急停锁存）。

        [为什么单独一个入口] 「故障复位」（设备侧，人按的）与「复位按钮」
        （自动模式 op=4）都该解锁；但**急停锁存**只能由现场物理复位解除 ——
        绝不能被一个远程的故障复位顺手清掉。
        """
        if not self._fault_latched:
            return False
        self._fault_latched = False
        self._log("报警锁存已解除%s" % (("（%s）" % reason) if reason else ""))
        self._sync_station()
        return True

    @property
    def fault_latched(self):
        """报警锁存（True = 有未复位的报警，设备不许再启动）。"""
        return bool(self._fault_latched)

    @property
    def running(self):
        return self._running

    @property
    def estop_latched(self):
        return self._estop_latched

    def _sync_station(self):
        """把**真实运行态**写给按钮组（灯跟着它亮，不跟按键）。"""
        st = self.ctx.button_station()
        if st is not None:
            try:
                st.set_running(self._running)
                # [启动提示灯 2026-11-24] 停过一次后不再闪启动灯
                # （停止过程由 stopping/停止灯接管；停稳后停止灯常亮）。
                if not self._running:
                    st.set_start_prompt(False)
            except Exception:                           # noqa: BLE001
                pass

    # ---- 全停 ----
    def stop_all_devices(self, reason="", reset_valves=True):
        """停全部受控设备：变频器 / 进水泵 / 电磁阀。

        [为什么在框架层做而不是让每个调用点各写一遍] 切手动、急停、退出
        自动三个入口都要做这件事，任何一处漏了就是"手动模式下设备还在转"。
        集中一处，且**逐个设备独立 try** —— 一台失败不能挡住停其它台。

        [为什么不 await] 本方法可能被同步路径调用（step() 是同步入口）。
        全部动作以 asyncio 任务投递，失败只记日志：停机是"尽力而为且必须
        尝试"，不能因为一台设备离线就整批不做。

        :param reset_valves: True = 阀也关回原位；False = **阀保持现状**
            （2026-11-12 用户定案：停止/急停时是否复位电动球阀，逐模式
            可配）。False 时变频器与泵照常停 —— 停动力是必须的，阀复位
            是可选动作。
        """
        self._stop_all_seq += 1
        seq = self._stop_all_seq
        # [停止灯闪到阀关完 2026-11-24] 只有"这一轮真发了关阀命令"才等；
        # reset_valves=False（阀保持现状）时不能把灯拖成永久闪。
        self._stop_close_pending = bool(reset_valves)
        self._log("全停：开始（#%d%s，阀%s）"
                  % (seq, ("，" + reason) if reason else "",
                     "复位关回" if reset_valves else "保持现状"))
        try:
            # [get_running_loop 而不是 get_event_loop] 后者在没有运行中
            # loop 的线程会**新建**一个 loop → 任务投到没人跑的循环上
            # （退出时 "Task was destroyed but it is pending"），且全停动作
            # 实际不会执行。没有运行中的 loop → 投不了，也不该投。
            loop = asyncio.get_running_loop()
            if loop.is_closed():
                raise RuntimeError("事件循环已关闭")
        except Exception as exc:                        # noqa: BLE001
            self._log("全停：无法投递（%s）" % exc)
            loop = None

        async def _run_all():
            stopped = []
            failed = []
            # 1) 变频器：减速停机（保留停机过程，不用自由停车 —— 现场泵
            #    是搅拌设备，瞬断对机械冲击更大）
            vfd = self.ctx.vfd_snapshot()
            if vfd is not None:
                try:
                    ok, err = await vfd.apply_control(
                        proto.OP_STOP, False, 0.0, 0.0, 0.0, 0)
                    (stopped if ok else failed).append(
                        "变频器" + ("" if ok else "（%s）" % err))
                except Exception as exc:                # noqa: BLE001
                    failed.append("变频器（%s）" % exc)
            # 2) 进水泵：逐台关
            for i, ok_err in enumerate(await self._stop_pumps()):
                ok, err = ok_err
                (stopped if ok else failed).append(
                    "进水泵%d%s" % (i, "" if ok else "（%s）" % err))
            # 2b) [加药计量泵 2026-12-12] 全停/急停/切模式一律关使能
            # （与进水泵同款，set_running 幂等）。
            dp_dev = getattr(self.ctx._app, "dosing_pump", None)
            if dp_dev is not None:
                ok, err = await self._set_dosing_pump_running(False)
                (stopped if ok else failed).append(
                    "加药计量泵%s" % ("" if ok else "（%s）" % err))
            # 3) 电磁阀：逐路关（不判到位，只发关命令）
            #    [阀保持现状 2026-11-12] reset_valves=False → 这一段跳过：
            #    阀停在当前位置（可能正停在中间位，急停时再叠"关"是叠加
            #    未知动作）；变频器与泵照常停。
            if reset_valves:
                for i, ok_err in enumerate(await self._close_valves()):
                    ok, err = ok_err
                    (stopped if ok else failed).append(
                        "阀%d%s" % (i, "" if ok else "（%s）" % err))
                # [调节阀 2026-12-05] 与球阀同一口径：停止/急停复位时把
                # 两台调节阀也关回 0%（只对**装配且启用**的那台发，未装配
                # 不记失败——否则每次停止都凭空报一条全停失败）。
                # [先等在途 PID 命令落定] 否则在途的"开到 X%"可能晚于
                # 本关阀命令写入设备 → 停完阀还开着。
                _pending = [t for t in self._reg_tasks.values()
                            if t is not None and not t.done()]
                if _pending:
                    try:
                        await asyncio.wait(_pending, timeout=1.0)
                    except Exception:               # noqa: BLE001
                        pass
                self._reg_tasks.clear()
                self._reg_pending.clear()

                for rid in proto.AUTO_VC_DEVICES:
                    if self.ctx.regulator(rid) is None:
                        continue
                    ok, err = await self.ctx.set_regulator(rid, 0.0)
                    if ok:
                        self._reg_last[rid] = 0.0
                    (stopped if ok else failed).append(
                        "%s%s" % (self.REG_NAMES.get(rid, rid),
                                  "" if ok else "（%s）" % err))
            else:
                stopped.append("阀保持现状")
            self._log("全停：完成（#%d）已停 %s%s"
                      % (seq, "、".join(stopped) or "无设备",
                         ("；失败 " + "、".join(failed)) if failed else ""))
            if failed:
                # [全停失败必须让人看见] 停机失败是安全事件：设备层只记
                # last_error（被下一笔成功覆盖），这里补一条 ActionFailed
                # 报警进队列（app 每拍 take → 发布/入库），远端与告警历史
                # 都能查到"哪次全停没停干净"。对齐 C 侧"是否额外 raise
                # Alarm(ActionFailed) 由逻辑层决定"的设备语义归属。
                self.raise_alarm(
                    proto.AUTO_ALARM_ACTION_FAILED,
                    "全停部分失败（#%d）：%s" % (seq, "、".join(failed)))

        if loop is None:
            return
        try:
            task = loop.create_task(_run_all())
            self._track_stop_task(task)
        except Exception as exc:                        # noqa: BLE001
            self._log("全停：投递失败 %s" % exc)

    async def _stop_pumps(self):
        """逐台停泵，返回 [(ok, err), ...]（未装配返回空表）。

        [遍历全 bank = 安全侧 2026-12-07] bank 里有进水泵（DO6）与
        加药搅拌泵（DO10）两台后语义不变：急停/停止/换相收尾把
        **手动开着的加药搅拌泵一并停掉**（用户未要求豁免——安全侧宁可
        多停不停）。若将来要豁免某台，必须另开配置键明说，不能在这里
        悄悄跳过。
        """
        bank = getattr(self.ctx._app, "pump_bank", None)
        if bank is None:
            return []
        out = []
        for i in range(len(bank.items)):
            try:
                ok, err = await bank.set_pump(i, False)
            except Exception as exc:                    # noqa: BLE001
                ok, err = False, str(exc)
            out.append((ok, err))
        return out

    async def _stop_pumps_agg(self):
        """逐台停泵并汇总成**单个** (ok, err)。

        [为什么要单独一个 2026-11-15 审计] 泵相的任务表按**单结果**验收
        （`ok, err = t.result()`）。`_stop_pumps()` 返回的是**列表**
        [(ok, err), ...] → 直接塞进任务表 → 验收时解包炸 ValueError
        （"too many values to unpack"）→ 被当成"泵启动失败"→ **换相策略
        carry 的收尾停泵一失败就把整个模式中止**（而且报的错驴唇不对马嘴）。
        → 这里统一汇总成单结果。
        """
        results = await self._stop_pumps()
        failed = []
        for i, item in enumerate(results):
            ok, err = item
            if not ok:
                failed.append("进水泵%d停止失败（%s）" % (i, err or "未知"))
        if failed:
            return False, "、".join(failed)
        return True, ""

    async def _close_valves(self):
        """逐路关阀，返回 [(ok, err), ...]（未装配返回空表）。"""
        bank = self.ctx._valves()
        if bank is None:
            return []
        out = []
        for i in range(len(bank.items)):
            if not self.ctx.valve_ready(i):
                continue
            try:
                ok, err = await bank.set_valve(i, False)
            except Exception as exc:                    # noqa: BLE001
                ok, err = False, str(exc)
            out.append((ok, err))
        return out

    def _track_stop_task(self, task):
        """留住全停任务引用（防被 GC 提前回收），完成时自动摘掉。"""
        tasks = getattr(self, "_stop_tasks", None)
        if tasks is None:
            tasks = self._stop_tasks = set()
        tasks.add(task)
        try:
            task.add_done_callback(tasks.discard)
        except Exception:                               # noqa: BLE001
            pass

    # ---- 每拍 ----
    def step(self, now_ms):
        """每拍入口：**按钮请求 → 条件判定 → 状态迁移**。

        约定：
          · 只在 self._running 为真时被 app 调用，但**急停/停止按钮的受理
            不依赖 _running** —— 见 `poll_idle()`（app 每拍都会调它）。
          · 不要 await（这是同步入口）；需要异步动作时用
            `asyncio.ensure_future(...)` / `loop.create_task(...)` 投递；
          · 任何异常都必须自己吞掉 —— 自动逻辑崩了不能把整个服务端带死。
        """
        if not self._running:
            return
        if (self._last_step_ms
                and now_ms - self._last_step_ms < self.MIN_STEP_INTERVAL_MS):
            return
        self._last_step_ms = now_ms

        try:
            self._step_impl(now_ms)
        except Exception as exc:                        # noqa: BLE001
            # 自动逻辑异常绝不能外泄到 tick（会把采集/推送一起带死）
            self.ctx.last_error = "%s: %s" % (type(exc).__name__, exc)
            self._log("自动控制：本拍异常 %s" % self.ctx.last_error)

    def poll_idle(self, now_ms, auto_mode):
        """每拍受理按键（**无论控制器在不在跑**都由 app 调）。

        :param auto_mode: 当前是不是自动模式（手动模式下启动请求一律不生效）

        [为什么与 step() 分开] step() 只在自动运行中被调用；但**停止**按钮
        和**急停**必须在任何时刻都能受理（包括控制器没跑的时候）。如果只有
        step() 受理按键，"没在跑时按停止"就没人接，"急停"更没人接 —— 那是
        安全事故。故拆成两个入口：本方法管"请求受理"，step() 管"跑起来之后
        的工艺逻辑"。
        """
        try:
            self._handle_buttons(now_ms, auto_mode)
            self._check_estop(auto_mode)
        except Exception as exc:                        # noqa: BLE001
            self.ctx.last_error = "%s: %s" % (type(exc).__name__, exc)
            self._log("自动控制（按键受理）：本拍异常 %s" % self.ctx.last_error)

    # ---- 按键受理 ----
    def _handle_buttons(self, now_ms, auto_mode):
        """把按键沿翻译成"启动/停止自动运行"的请求，逐个判条件。"""
        start_edge, stop_edge, reset_edge = self.ctx.take_button_edges()

        # ---- 停止：无条件受理（停机类动作不该被任何闸门挡住）----
        if stop_edge:
            # [阀是否复位按模式配置 2026-11-12] 与远程停止同一口径。
            reset_valves = self._reset_valves_on_stop()
            if self._running:
                self.stop(now_ms, stop_devices=True,
                          reason="现场停止按钮",
                          reset_valves=reset_valves)
            else:
                # 没在跑也照样停一次设备：现场按停止是"我要设备停"，
                # 不是"我要控制器状态对齐"。
                self.stop_all_devices("现场停止按钮",
                                      reset_valves=reset_valves)
                self._sync_station()
                self._log("自动运行：未在运行，现场停止按钮仍执行全停")

        # ---- 复位：解除急停锁存（不启动）----
        if reset_edge:
            self.reset()
            # [现场复位按钮 → 变频器故障复位 2026-11-25] reset() 只清服务端
            # 锁存，变频器自己还锁在故障里（电机过载等）→ 再按启动被驱动器
            # 拒绝。回调由 app 注入（内部 ensure_future 下发 0x2000=7），
            # 与界面 op=4 的 _auto_reset_and_vfd 同源同效。
            # 回调是同步入口、内部自己吞异常；这里再兜一层，保证 tick 不被
            # 任何注入方异常带死（tick 是大 try，按键受理异常会记日志但
            # 不该因此漏掉后续急停闸检查）。
            # 运行中 reset() 本身会被拒（见 reset 守卫），此时不下发。
            if self._on_reset is not None and not self._running:
                try:
                    self._on_reset()
                except Exception as exc:                    # noqa: BLE001
                    self._log("现场复位：变频器故障复位回调异常 %s" % exc)

        # ---- 启动：必须同时满足全部条件（含模式配置可跑）----
        if start_edge:
            ok, why = self.start_preconditions(auto_mode)
            if not ok:
                self._log("自动运行：现场启动按钮被拒 —— %s" % why)
                # [被拒可见 2026-11-13 板端实锅] 被拒只进 journal，现场
                # 完全看不到（用户以为按键坏了）——报警入队推 TOPIC_
                # AUTO_ALARM，客户端报警页/状态栏可见。
                self.raise_alarm(proto.AUTO_ALARM_ACTION_FAILED,
                                 "现场启动按钮被拒 —— %s" % why, now_ms)
                return
            # [粘性分账 2026-11-18] 现场启动按钮按**用户选中的模式**跑
            # （= 客户端下拉选的那个；op=5 记在这里）→ 与屏幕上的启动
            # 按钮同效。此前这里用 self.mode（运行中模式/循环子阶段）→
            # 下拉改了但按钮按旧模式启动（板端实锅）。
            want_mode = self.selected_mode or self.mode
            why_mode = self.mode_config_error(want_mode)
            if why_mode:
                self._log("自动运行：现场启动按钮被拒 —— %s" % why_mode)
                self.raise_alarm(proto.AUTO_ALARM_ACTION_FAILED,
                                 "现场启动按钮被拒 —— %s" % why_mode, now_ms)
                return
            changed = self.start(now_ms, mode=want_mode)
            self._log("自动运行：现场启动按钮受理（%s）"
                      % ("已启动" if changed else "已在运行"))

    def set_offline_block_fn(self, fn):
        """注入「设备掉线 → 禁止启动自动模式」判定回调（app 装配时调用）。

        :param fn: 无参同步回调；返回非空文本 = 拒启动原因，"" = 放行。
            （app 侧 `_offline_block_text`：block=True 且当前掉线的设备清单。）
        """
        self._offline_block_fn = fn

    def start_preconditions(self, auto_mode):
        """启动的全部条件。返回 (ok, 拒绝原因)。

        [条件顺序] 先判模式再判锁存再判急停：模式不对是"操作员没切"（配置
        问题），报警/急停锁存是"上次出过事要人工确认"（安全问题），急停
        回路是"当下安全件"。从配置问题到安全问题的顺序报，现场看到的
        提示才一层层可理解。

        [设备掉线闸 2026-12-03] 追加在锁存条件之后：block=True 且当前掉线
        的设备存在 → 拒（文本由 app 注入的回调给，含设备名清单）。放在
        estop_configured 的**提前放行之前**——没配急停回路的现场同样要被
        本闸拦住（它不依赖按钮组）。
        """
        if not auto_mode:
            return False, "当前是手动模式（按钮启停只在自动模式下生效）"
        if self._fault_latched:
            return False, "有报警未复位，需先按复位再启动"
        if self._estop_latched:
            return False, "急停已锁存，需先复位"
        fn = self._offline_block_fn
        if fn is not None:
            try:
                why = fn()
            except Exception as exc:                    # noqa: BLE001
                # 判定回调坏了不能把启动闸变成永久拒绝（也不能外抛把
                # 现场按键路径带死）：记日志按放行走，app 侧回调自身
                # 已逐项 try 兜底，这里是最后一道防线。
                self._log("设备掉线保护：启动闸回调异常（按放行走）%s" % exc)
                why = ""
            if why:
                return False, why
        # [只拦"配了"的现场] 见 estop_configured 的说明：没配急停回路就
        # 没有这道安全件，不能拿它当闸（否则未装操作柱的现场永远起不来）。
        if not self.ctx.estop_configured():
            return True, ""
        estop = self.ctx.estop_ok()
        if estop is not True:
            return False, ("急停无信号（按下或断线）" if estop is False
                           else "急停状态未知（数字量模块离线）")
        return True, ""

    def mode_config_error(self, mode):
        """校验一个模式的配置能否跑。返回 ""（可跑）或拒绝原因。

        [两个入口同源] 远程启动（_h_auto_control，要回错因给界面）与现场
        启动按钮（_handle_buttons，只记日志）都调这里 —— 没有"远程能跑、
        现场不能跑"的分歧空间。
        """
        ids = tuple(m for m, _t in proto.AUTO_MODES)
        if mode not in ids:
            if mode == proto.AUTO_MODE_AUTO:
                # [组合模式 2026-11-12] 循环已实现 → 校验循环配置（参与
                # 循环的模式都得配设备，否则循环到那个阶段会无阀可动）。
                return self._cycle_config_error()
            return "未选择自动模式（先在客户端主界面选模式）"
        cfg_mode = self.ctx.auto_mode_config(mode)
        devices_sel = set(cfg_mode.get("devices") or [])
        if not devices_sel:
            return "模式[%s]未配置设备（远端设置 → 自动模式配置）" % mode
        return self._mode_device_error(mode)

    def _mode_device_error(self, mode):
        """模式的**设备级**校验（配了设备，但现场装不上 → 跑不起来）。

        [为什么抽出来] 单模式分支与**组合循环分支**共用同一份口径（原来
        循环分支只查"配没配设备"，漏掉这三类 → 循环跑到那个阶段才炸）。
        校验项：
          · 选中的阀**没有点位**（现场没接线）→ 无法参与该模式；
          · 选了搅拌泵但**变频器未装配**；
          · 选了进水泵但**泵组未装配**。

        :return: ""（可跑）或拒绝原因。
        """
        return self._device_error_for(self._mode_cfg_for(mode), mode,
                                      mode=mode)

    def _device_error_for(self, cfg_map, label, mode=None):
        """设备级校验本体（cfg_map=modes 键形参数表；label=报错点名）。

        [2026-11-26 实例化] 抽出 cfg_map 参数 → 单模式（读 auto.modes）与
        循环实例（读实例对象）共用同一份判定；文案里的模式名换成调用方
        给的 label（实例标题「产水模式#2」）。
        """
        devices_sel = set(cfg_map.get("devices") or [])
        for i in range(self.ctx.valve_count()):
            if ("valve%d" % (i + 1)) in devices_sel and \
                    not self.ctx.valve_ready(i):
                return "阀%d 未配置点位，无法参与[%s]" % (i + 1, label)
        if "stirPump" in devices_sel and self.ctx.vfd_snapshot() is None:
            return "搅拌泵（变频器）未装配，[%s]无法启动" % label
        if "inletPump" in devices_sel and self.ctx.pump_bank() is None:
            return "进水泵未装配，[%s]无法启动" % label
        # [加药搅拌泵 2026-12-07] 同走 PumpBank（index 1）；泵组未装配
        # 不能进模式（选了就跑不起来）。
        if "dosingStirPump" in devices_sel and self.ctx.pump_bank() is None:
            return "加药搅拌泵未装配，[%s]无法启动" % label
        # [加药计量泵 2026-12-12] 就绪判据 = dev.online 且 not stale
        # （配置对象恒建，选了但离线/数据陈旧 → 拒绝启动，fail-closed）。
        if "dosingPump" in devices_sel:
            dp = getattr(self.ctx._app, "dosing_pump", None)
            if dp is None:
                return "加药计量泵未装配，[%s]无法启动" % label
            if not getattr(dp, "online", False):
                return "加药计量泵离线，[%s]无法启动" % label
            stale_ms = getattr(self.ctx._app, "_dosing_stale_ms", None)
            if stale_ms is not None:
                try:
                    _h = dp.health(self.ctx.now_ms(), stale_ms(dp))
                    if _h[0] == proto.HEALTH_STALE:
                        return "加药计量泵数据过期，[%s]无法启动" % label
                except Exception:                        # noqa: BLE001
                    pass
        # [调节阀 2026-12-05] 两台调节阀：未装配/停用不能进模式；
        # 流量闭环还要求对应的测量源可用（进水=主流量计启用；加药=加药
        # 流量计启用；口径 2026-12-07 与加药阀对齐 —— 只查启用不查在线，
        # 稳的是瞬时流量，不再要求过滤面积）。
        if "inletValve" in devices_sel:
            if self.ctx.regulator("inletValve") is None:
                return "进水调节阀未启用/未装配，[%s]无法启动" % label
            _vc = self._valve_control_for(cfg_map, mode, "inletValve")
            if (_vc.get(proto.AUTO_VC_MODE)
                    == proto.AUTO_VC_MODE_FLOW
                    and not self.ctx.flow_ready()):
                return ("[%s] 进水调节阀流量闭环需要主流量计启用" % label)
        if "dosingValve" in devices_sel:
            if self.ctx.regulator("dosingValve") is None:
                return "加药调节阀未启用/未装配，[%s]无法启动" % label
            _vc = self._valve_control_for(cfg_map, mode, "dosingValve")
            # [加药计量泵闭环 2026-12-12] 计量泵勾选时，流量计禁用/离线走
            # 规格 §4 分支 b（泵按公式 + 阀全开）→ 启动闸不要求流量计启用。
            _has_pump = "dosingPump" in devices_sel
            if (_vc.get(proto.AUTO_VC_MODE)
                    == proto.AUTO_VC_MODE_FLOW
                    and not self.ctx.dosing_flow_ready()
                    and not _has_pump):
                return ("[%s] 加药调节阀流量闭环需要加药流量计启用"
                        % label)
        return ""

    #: 急停"状态未知"（None）要**连续**多少拍才按急停锁存（tick 100ms →
    #: 5 拍 = 500ms 持续无数据；单帧空应答/单拍超时不会触发假急停）。
    ESTOP_NONE_LATCH_TICKS = 5

    def _check_estop(self, auto_mode):
        """急停闸：无信号时立刻停控制器 + 停全部设备 + **锁存**（每拍检查）。

        [锁存与 running 无关 —— 2026-11-06 实锅] 初版只在控制器**正在跑**时
        才调 e_stop（也就是才锁存）。于是"没在跑的时候按下急停"不锁存，
        回路恢复后按启动立刻就能跑 —— 但现场明明是按过急停的，规矩是
        **必须人工复位确认**。急停是安全事件，跟当时在不在跑无关。

        [⚠ 两个必须区分的情形 —— 2026-11-06 板端实锅]
            ① 真实急停事件（有人按下/线断了）：必须锁存，等人工复位。
            ② 服务端刚启动、数字量还没采到第一帧：DI 读不到是**暂时的**，
               不是急停。此时若锁存，现场会遇到「刚开机就按不动、必须
               先按一次复位」——而且日志里那一下"急停锁存"是编造出来的
               安全事件，会让人去查根本不存在的急停回路（板端实测就是
               这个现象：重启后立刻 estop 锁存，之后 DI12=1 也解不开）。

        判据：**从没见过急停=正常**之前，只按"禁止启动"处理，**不锁存**。
        `_estop_ever_ok` 一旦为真（见到过回路通），后面所有无信号都按
        真实急停处理，锁存照旧。

        [None（读不到）与 False（无信号）要分开对待 —— 2026-11-16 审计]
            · **False** = 回路确实不通（按下 / 断线——常闭口径"断线=按下"
              是安全侧设计）→ **立即锁存**，不等待；
            · **None** = 数字量模块没采到数据（总线抖动 / 模块掉线）——
              与"有人按急停"是两回事。原来 None 也立即锁存，而
              `DigitalIo` 又是单拍失败即判离线 → **一帧空应答就全停 +
              锁存**（现场那台 MT3A 文档记载会间歇性空应答，这不是理论
              场景）。→ None 要**连续 ESTOP_NONE_LATCH_TICKS 拍**仍读不到
              才按"急停状态未知持续"锁存；期间只禁止启动，不惊动现场。
              任何一拍读到 True/False 都把计数清零。
        """
        if not self.ctx.estop_configured():
            # 没配急停回路：没有这道安全件，不能拿它当闸（同 start_preconditions）。
            if self.phase == "estop" and not self._estop_latched:
                self.phase = "idle"
                self._sync_station()
            return
        estop_ok = self.ctx.estop_ok()
        if estop_ok is True:
            self._estop_ever_ok = True
            self._estop_none_streak = 0
            if self.phase == "estop" and not self._estop_latched:
                self.phase = "idle"
                self._sync_station()
            return
        if estop_ok is None:
            # [未知要持续才锁存] 见上面 docstring 的 None/False 区分。
            if not self._estop_ever_ok:
                if not getattr(self, "_estop_boot_warned", False):
                    self._estop_boot_warned = True
                    self._log("自动控制：急停状态未知（首帧未到，暂不锁存；"
                              "采到急停正常后才按真实急停处理）")
                return
            self._estop_none_streak = getattr(self, "_estop_none_streak", 0) + 1
            if self._estop_none_streak < self.ESTOP_NONE_LATCH_TICKS:
                return
            reason = "急停状态未知（数字量模块持续无数据）"
        else:
            self._estop_none_streak = 0
            if not self._estop_ever_ok:
                # [首帧未到不锁存——对 False 同样适用 2026-11-16] DigitalIo
                # 没 poll 过时 di_bit 返回 0（=False），它同样是"首帧未到"
                # 的一种形态；2026-11-06 板端实锅的判据（没见过回路正常
                # 之前只禁启、不锁存）不能因为 None/False 拆分而丢掉。
                if not getattr(self, "_estop_boot_warned", False):
                    self._estop_boot_warned = True
                    self._log("自动控制：急停无信号（首帧未到，暂不锁存；"
                              "采到急停正常后才按真实急停处理）")
                return
            # False = 回路确实不通：按下或断线，立即锁存。
            reason = "急停无信号（按下或断线）"
        if not self._estop_latched:
            # [用 '→' 不用 '→'] '→'(U+21D2) **GBK 编不了** → 中文 Windows
            # 上这一条日志会把 print 打死（整个急停处理崩在日志里）。
            # '→'(U+2192) 在 GBK 里是有的（0xA1FA）→ 换它。
            self._log("自动控制：%s → 停止自动运行并全停设备" % reason)
            # [急停触发点] 报警在本方法调用的 e_stop() 里自动入队
            # （EmergencyStop），app._auto_step 每拍抽取发布 —— 这里不重复 raise。
            self.e_stop(reason)

    def _step_impl(self, now_ms):
        """运行中的工艺逻辑 = 模式序列状态机（异常由 step() 兜住）。

        [三模式序列 2026-11-11 用户口径]
            阀相(valves)：开设置中选中的阀、关没选中的阀 → 等全部到位；
                          超时/故障 → 报警 + 停止自动模式（锁存，复位后再启）。
            泵相(pumps) ：按配置启动搅拌泵（给定转速/方向）与进水泵。
            运行相(running)：设备保持运行，等停止按钮/急停。
        急停闸已在 `poll_idle` → `_check_estop` 每拍执行（控制器没跑也生效），
        这里不重复。组合模式「自动」（按压差/定时在三个模式间循环）长在
        running 相（_cycle_tick）。
        """
        if self.phase == self.PHASE_VALVES:
            self._step_valves(now_ms)
        elif self.phase == self.PHASE_PUMPS:
            self._step_pumps(now_ms)
        elif self.phase == self.PHASE_RUNNING:
            # running：设备保持运行；组合模式下这里做**循环换相**判定。
            # [调节阀闭环 2026-12-05] 运行相每拍驱动调节阀（内部 1s 节流）。
            self._step_regulators(now_ms)
            # [加药计量泵闭环 2026-12-12] 运行相每拍驱动计量泵频率 + 流量计
            # 离线时的阀全开分支（内部 1s 节流 + 只下发变化档位）。
            self._step_dosing_pump(now_ms)
            # [搅拌电机扩展 2026-12-17] 运行相每拍驱动延迟启动/启动时长
            # （先于 _cycle_tick：强制闸挡换相与搅拌排程互不相干）。
            self._step_stir_schedule(now_ms)
            if self._cycle_root:
                self._cycle_tick(now_ms)
            # [运行中周期性持久化累计时长 2026-11-12] 断电/崩溃最多丢
            # 一个持久化窗口的时长（60s）。
            if self.ctx.throttle("_run_ms_persist", self.RUN_PERSIST_MS,
                                 now_ms):
                self.ctx.persist_run_ms(self.run_ms(now_ms))
            # [长期累计节流落盘 2026-12-15] 运行中每 10s 把产水量/清洗量
            # 写 cfg runtime 节（结算沿/清零沿另有强制写）。
            self._persist_totals_throttled(now_ms, force=False)

    # ---- 组合模式「自动」的循环调度（2026-11-12 用户定案）----

    def _cycle_cfg_get(self, key, default):
        try:
            value = self._cycle_cfg.get(key, default)
        except Exception:                           # noqa: BLE001
            return default
        return default if value is None else value

    def _cycle_tick(self, now_ms):
        """循环换相判定（只在 running 相、组合模式下跑）。

        [顺序 · 2026-11-26 实例化] **按实例列表的位置推进**：设实例列表为
        stages、当前实例下标为 idx，目标实例 ＝ stages[(idx+1) % len]
        （**末位回绕首位** → 闭环）。

        [切换条件 · 每实例四触发，判定顺序固定] 对**当前实例**依次判：
          · **压差触发**（pressEnabled）：压差达标就切
            （pressThreshold + pressCompare；gt=大于 / lt=小于）；
            **压差读不到（None）→ 不切**（不按缺数据误判，沿用安全侧）；
          · **压力1 触发**（press1Enabled）：压力1 读数过/不及
            press1Threshold 就切（新；None → 不判定）；
          · **压力2 触发**（press2Enabled）：同上（新）；
          · **定时触发**（timerEnabled）：本实例已耗时 ≥ timerMinutes 就切；
          · **固定顺序 压差→压力1→压力2→定时**：同拍多命中取靠前者
            （可复现；配了持续时间的逐拍从靠前者起找第一个「命中且计满」
            者）；都没开 → 配置非法，**启动闸已拒**（跑不到这）。
          · [实例触发去抖 · 持续时间（2026-12-01）] 缺省**无去抖**——五个
            模拟量触发的 *HoldMs 全 0 = 命中即切（既有口径，老配置零迁移）；
            实例可配 pressHoldMs/press1HoldMs/press2HoldMs/turb1HoldMs/
            turb2HoldMs（毫秒，上限 AUTO_CYCLE_HOLD_MS_MAX）→ 条件**连续
            满足达到设定时长**才切相，中途不满足或读不到（None）清零重计
            （2026-12-01 用户「瞬时误差值不该触发切换」）。它仍是**工艺
            步骤**不是保护动作，且换相本身有 ~10s 阀行程缓冲（与既有压差
            触发同口径）；同通道若启用了运行保护的「压力过高保护」，protect
            的 2s 去抖会先停机+锁存 → 线都停了，循环随控制器停止而中止
            （互不合并，各管各的）。

        [时长口径] 统一走 `_cycle_stage_limit_ms`（与表盘同一处）。
        [防御] 当前实例不在列表里 → **什么都不做**（宁可不换相也不要崩）。
        [换相动作] 切换实例 = 停泵 + 按目标实例重建阀目标（走一遍阀相→
        泵相）——与手动启动同一条序列。
        """
        stages = self._cycle_stages()
        idx = self._cycle_stage_index()
        if idx < 0 or idx >= len(stages) or len(stages) < 2:
            # 防御：实例不在列表里（配置被改过/记忆失效）或列表只剩 1 个
            # （1 个没有循环意义 → 启动闸已拒）→ 不换相（宁可不换也不要
            # 崩，也不要拿同一个实例反复重启相位）。
            return
        nxt_idx = (idx + 1) % len(stages)
        elapsed_ms = now_ms - self._cycle_stage_at
        inst = stages[idx]
        # ---- 触发0：强制运行时间（2026-12-17 用户定案）----
        # 设定时间内**强制保持当前子模式不切换**：挡住压差/压力/浊度/定时
        # **全部**触发（闸放在所有触发判定之前）。SET 侧 fail-closed 已保证
        # 「timerEnabled 时 强制ms ≤ timerMinutes×60000」（手改配置也过不了
        # _load 的宽松校验？——宽松取会钳值，运行闸这里就是最后一道）；
        # 未启用（force_ms=0）→ 不挡。计时与阶段计时同源（_cycle_stage_at，
        # 暂停续跑接着走）。
        force_ms = proto.cycle_inst_duration_ms(inst, "force_run")
        if force_ms > 0 and elapsed_ms < force_ms:
            return

        def _advance(reason):
            """推进到下一实例（**末位回绕**时先按轮次契约判计数/自动停止）。

            [2026-11-27 顶层循环次数] 计数只挂在**真正的回绕点**上（本闭包
            在每次换相前调一次）→ 不会在 `_cycle_switch` 里重复计数；轮次
            到顶时 `_cycle_wrap_round()` 直接停控制器（不再进入新一轮）。
            """
            if nxt_idx == 0 and not self._cycle_wrap_round():
                return
            self._cycle_switch(str(inst.get("mode") or ""), reason,
                               new_idx=nxt_idx)

        # [持续时间去抖 2026-12-01] 「命中 + 持续」判定的理由文本后缀：
        # 计满切相时把连续时长报出来（hold=0 不加，理由与既有逐字一致）。
        def _hold_text(elapsed_ms, hold_ms):
            return ("（连续 %.0f 秒）" % (elapsed_ms / 1000.0)
                    if hold_ms > 0 else "")

        # ---- 触发1：压差（该实例开了才读压差计）----
        if bool(inst.get("press_enabled", False)):
            press = self.ctx.press_mpa()
            threshold = float(inst.get("press_threshold",
                                       proto.AUTO_CYCLE_PRESS_THRESHOLD_DEF))
            compare = str(inst.get("press_compare",
                                   proto.AUTO_PRESS_COMPARE_GT))
            if press is None:
                # 读不到 ≠ 满足 → 清该键计时（下次有值重新起算）。
                self._cycle_trig_since.pop("press", None)
            else:
                hit = (press > threshold
                       if compare == proto.AUTO_PRESS_COMPARE_GT
                       else press < threshold)
                hold_ms = int(inst.get("press_hold_ms", 0) or 0)
                if hit:
                    # [命中] 起算/沿用连续满足计时。未计满 → 保留该键、
                    # **不 return**，继续判下一触发（第一个「命中且计满」
                    # 者切；既有 hold=0 时 0>=0 恒真＝立即切）。
                    since = self._cycle_trig_since.setdefault("press",
                                                              now_ms)
                    if now_ms - since >= hold_ms:
                        # 计满 → 清空计时（换相后重新计时）再切。
                        self._cycle_trig_since = {}
                        _advance("压差 %.3f MPa %s 阈值 %.3f%s"
                                 % (press,
                                    ">" if compare == proto.AUTO_PRESS_COMPARE_GT
                                    else "<", threshold,
                                    _hold_text(now_ms - since, hold_ms)))
                        return
                else:
                    # [非 hit] 连续性被打断 → 清零重计。
                    self._cycle_trig_since.pop("press", None)
        # ---- 触发2：压力1（None → 不判定不切）----
        if bool(inst.get("press1_enabled", False)):
            v1 = self.ctx.press_channel_mpa(1)
            thr1 = float(inst.get("press1_threshold", 1.0))
            cmp1 = str(inst.get("press1_compare",
                                proto.AUTO_PRESS_COMPARE_GT))
            if v1 is None:
                self._cycle_trig_since.pop("press1", None)
            else:
                hit = (v1 > thr1 if cmp1 == proto.AUTO_PRESS_COMPARE_GT
                       else v1 < thr1)
                hold_ms = int(inst.get("press1_hold_ms", 0) or 0)
                if hit:
                    # [命中] 未计满 → 保留该键不 return（同触发1 注）。
                    since = self._cycle_trig_since.setdefault("press1",
                                                              now_ms)
                    if now_ms - since >= hold_ms:
                        self._cycle_trig_since = {}
                        _advance("%s %.3f MPa %s 阈值 %.3f%s"
                                 % (proto.PRESS1_LABEL, v1,
                                    ">" if cmp1 == proto.AUTO_PRESS_COMPARE_GT
                                    else "<", thr1,
                                    _hold_text(now_ms - since, hold_ms)))
                        return
                else:
                    # [非 hit] 清零重计。
                    self._cycle_trig_since.pop("press1", None)
        # ---- 触发3：压力2（None → 不判定不切）----
        if bool(inst.get("press2_enabled", False)):
            v2 = self.ctx.press_channel_mpa(2)
            thr2 = float(inst.get("press2_threshold", 1.0))
            cmp2 = str(inst.get("press2_compare",
                                proto.AUTO_PRESS_COMPARE_GT))
            if v2 is None:
                self._cycle_trig_since.pop("press2", None)
            else:
                hit = (v2 > thr2 if cmp2 == proto.AUTO_PRESS_COMPARE_GT
                       else v2 < thr2)
                hold_ms = int(inst.get("press2_hold_ms", 0) or 0)
                if hit:
                    # [命中] 未计满 → 保留该键不 return（同触发1 注）。
                    since = self._cycle_trig_since.setdefault("press2",
                                                              now_ms)
                    if now_ms - since >= hold_ms:
                        self._cycle_trig_since = {}
                        _advance("%s %.3f MPa %s 阈值 %.3f%s"
                                 % (proto.PRESS2_LABEL, v2,
                                    ">" if cmp2 == proto.AUTO_PRESS_COMPARE_GT
                                    else "<", thr2,
                                    _hold_text(now_ms - since, hold_ms)))
                        return
                else:
                    # [非 hit] 清零重计。
                    self._cycle_trig_since.pop("press2", None)
        # ---- 触发4/5：浊度（2026-11-27 用户「切换条件增加出水浊度」
        #      +「进水浊度也加进去」）。idx 0=进水浊度仪 / 1=出水浊度仪；
        #      读不到（离线/陈旧）→ 不判定不切（None 口径同压力）。
        #      两组各自独立计时键（turb1/turb2，2026-12-01 持续去抖）。----
        for _tkey, _tidx, _tlabel in (
                ("turb1", 0, proto.TURB1_LABEL),
                ("turb2", 1, proto.TURB2_LABEL)):
            if not bool(inst.get("%s_enabled" % _tkey, False)):
                continue
            ntu = self.ctx.turbidity_ntu(_tidx)
            thr = float(inst.get("%s_threshold" % _tkey, 1.0))
            cmp_ = str(inst.get("%s_compare" % _tkey,
                                proto.AUTO_PRESS_COMPARE_GT))
            if ntu is None:
                self._cycle_trig_since.pop(_tkey, None)
                continue
            hit = (ntu > thr if cmp_ == proto.AUTO_PRESS_COMPARE_GT
                   else ntu < thr)
            hold_ms = int(inst.get("%s_hold_ms" % _tkey, 0) or 0)
            if hit:
                # [命中] 未计满 → 保留该键不 return（同触发1 注）。
                since = self._cycle_trig_since.setdefault(_tkey, now_ms)
                if now_ms - since >= hold_ms:
                    self._cycle_trig_since = {}
                    _advance("%s %.2f NTU %s 阈值 %.2f%s"
                             % (_tlabel, ntu,
                                ">" if cmp_ == proto.AUTO_PRESS_COMPARE_GT
                                else "<", thr,
                                _hold_text(now_ms - since, hold_ms)))
                    return
            else:
                # [非 hit] 清零重计。
                self._cycle_trig_since.pop(_tkey, None)
        # ---- 触发6：定时（没开 → limit=0 → 永不触发）----
        limit_ms = self._cycle_stage_limit_ms(inst)
        if limit_ms and elapsed_ms >= limit_ms:
            # [秒/分钟 2026-12-18] 文案按实际时长（亚分钟显示秒），不写死
            # "N 分钟"（90 秒的定时不能再报"1 分钟到期"）。
            _advance("定时（%s %s 到期）"
                     % (self._instance_title_of(idx),
                        proto.cycle_duration_display_text(limit_ms)))

    def _cycle_wrap_round(self):
        """末位回绕到首实例时的**轮次记账**（2026-11-27 顶层循环次数）。

        :return: True = 允许进入新一轮（轮次已 +1）；
                 False = 已到设定轮数 → **本轮跑完 → 自动停止**（不再进入
                 新一轮）。

        [计数口径] 只有真正的回绕点（`nxt_idx == 0`）才调用 →「一轮 =
        展开计划（含嵌套组重复）全部阶段跑完、从末位回绕到 0 时算一轮」。
        `top_repeat=0`（缺省）→ 一直循环：只累加轮次（界面显示"第 N 轮"），
        永不自动停。
        [到点直接停] 第 N 轮跑完的那个回绕点**不进入第 N+1 轮** → 判据是
        `cur + 1 > total`（cur = 当前轮，1-based）。
        [防御] `_cycle_round` 为 0（老夹具/直改状态/升级前的运行态）按第 1
        轮起算 —— 不能因为记账缺失就把"第 1 轮跑完"当成"跑完 0 轮"直接停。
        """
        total = self.cycle_round_total()
        cur = int(getattr(self, "_cycle_round", 0) or 0)
        if cur <= 0:
            cur = 1
            self._cycle_round = cur
        nxt = cur + 1
        if total > 0 and nxt > total:
            self._finish_cycle_rounds(total)
            return False
        self._cycle_round = nxt
        return True

    def _finish_cycle_rounds(self, total):
        """设定轮数跑完 → **自动停止**（2026-11-27；等价现场按停止按钮）。

        [用户口径「指定循环次数后停止」]
          · **停设备**：`stop(stop_devices=True)`（阀按当前实例的
            `resetValvesOnStop` 配置决定是否关回 —— 与现场停止按钮同款）；
          · **清暂停记忆**：下次启动从**首实例、第 1 轮**开始（不是从停止
            那一刻续跑）；`capture_pause=False` 连"记住阶段"也不做（否则
            日志说"下次从这一步继续"、实际从头，现场看不明白）；
          · **不调 reset()**：不得清急停/报警锁存（那是"人工确认现场"的
            动作，与"轮次跑完"无关）。
        [日志] 用 '→' 不用 '→'：服务端日志直写 sys.stdout，中文 Windows
        控制台是 cp936，'→'(U+21D2) 编不了会抛 UnicodeEncodeError（在 tick
        里抛＝本拍逻辑中断，自动停止动作都执行不到）。
        """
        self._log("自动循环：已完成设定循环 %d 轮 → 自动停止" % total)
        # 轮次先归 0：自动停止后的快照要立刻报 autoRound=0（"不在循环"），
        # 而不是停在刚跑完的第 N 轮。
        self._cycle_round = 0
        # [计时清零 2026-12-01 复核 medium] 这是全仓唯一 capture_pause=False
        # 的 stop 调用点 → 绕过 _capture_pause 的清零；且此路径下 _advance
        # 因回绕被拒不会走到 _cycle_switch → 触发持续计时带过停止窗口。
        # 不清的话：轮次停止 → 不按复位直接再启动 → 首拍命中即秒切，理由
        # 「（连续 N 秒）」把停机窗口也算进"连续"（复核探针实证）。
        self._cycle_trig_since = {}
        self.stop(stop_devices=True,
                  reason="已完成设定循环 %d 轮" % total,
                  clear_pause=True, capture_pause=False)

    def _cycle_switch(self, new_mode, reason="", new_idx=None):
        """循环换相：按**目标实例**的换相策略处置泵 → 按目标实例重建阀目标
        （回阀相）。

        [为什么不整体 stop/start] 停机会清累计运行时间、也会把相位打回
        idle；换相是**同一个运行过程内**换实例，累计要连续。
        [泵怎么办 2026-11-14 用户定案] 换相窗口里阀要走 ~9s 行程，泵不
        一定该停 → 逐泵可配（见 `_apply_switch_policies`；策略取**目标
        实例**——「进入本实例时泵怎么处理」）。
        [2026-11-26 实例化] 先把 `_cycle_stage_idx` 记到**目标实例**再
        处置 → 策略/阀目标/泵参数读到的都是目标实例（同 mode 多实例时
        按 mode id 找会拿错）。
        """
        stages = self._cycle_stages()
        idx = int(new_idx) if new_idx is not None else -1
        if not (0 <= idx < len(stages)):
            idx = -1
            for i, inst in enumerate(stages):
                if str(inst.get("mode") or "") == str(new_mode or ""):
                    idx = i
                    break
        if 0 <= idx < len(stages):
            target_mode = str(stages[idx].get("mode") or new_mode or "")
            target_title = self._instance_title_of(idx)
        else:
            target_mode = str(new_mode or "")
            target_title = self._mode_name_of(target_mode)
        self._log("自动循环：%s → 切换到[%s]（%s）"
                  % (self._instance_title_of(self._cycle_stage_idx),
                     target_title, reason))
        # [搅拌排程清理 2026-12-17] 换相 → 旧实例的延迟/时长状态全部作废
        # （新实例的参数在 `_begin_mode_phase` 按目标实例重算；carry 保持
        # 运行的搅拌由 `_apply_switch_policies` 重新记运行起点）。
        self._stir_delay_pending = False
        self._stir_delay_due_ms = 0
        self._stir_run_started_ms = 0
        # [先记账再处置] 策略/阀目标/泵参数按目标实例读（_mode_cfg_for
        # 经 `_current_instance` 定位）；顺序沿用既有（先策略后阀相）。
        # [mode 必须同步切 2026-11-26 复核修复] 只记 `_cycle_stage_idx`
        # 还不够：`_cycle_stage_index()` 的状态下标要过「stages[idx].mode
        # == self.mode」一致性检查，此刻 self.mode 还是**旧** mode → 检查
        # 不过 → 回落「按 mode id 找首个匹配」→ 目标 mode 重复出现且目标
        # 不是首个时，换相策略/devices 读到**同 mode 首个实例**（拿错实例
        # ——carry/direct 的立即动作按错的 devices/策略执行）。→ 先把
        # self.mode 也切到目标（_begin_mode_phase 本就会再设同一个值，
        # 无副作用），状态下标检查命中目标实例。
        self._cycle_stage_idx = idx
        self.mode = target_mode
        # [产量/清洗量累计 2026-12-01] 换相 = 结算旧阶段的统计段、按**目标
        # 实例**的归属重新起算（累计运行时间不中断，统计也不会串段）。
        self._stat_enter(target_mode)
        self._apply_switch_policies(target_mode)
        self._begin_mode_phase(target_mode)
        # [触发持续时间计时清零 2026-12-01] 换相后重新计时（安全侧）——
        # 上一实例的触发满足史不该带到新实例头上（命中+持续判定见
        # `_cycle_tick`；计满切相路径上也清过一次，这里是兜底）。
        self._cycle_trig_since = {}
        self._cycle_stage_at = self.ctx.now_ms()

    # ---- 换相策略（2026-11-14 用户定案；2026-11-26 读取源改实例）----
    def _switch_policy(self, mode, key):
        """读某实例/模式某泵的换相策略（缺键/非法 → 缺省「先停再启」）。

        [2026-11-26 实例化] 组合模式读**目标实例**的策略（策略逐实例）；
        单模式/非循环路径仍读 auto.modes（`_mode_cfg_for` 已按此分账）。
        """
        cfg = self._mode_cfg_for(mode) or {}
        val = str(cfg.get(key) or "").strip()
        return val if val in proto.AUTO_SWITCH_POLICY_IDS \
            else proto.AUTO_SWITCH_POLICY_DEF

    def _apply_switch_policies(self, new_mode):
        """按**目标实例**的换相策略处置两个泵（只管**换相窗口内**）。

        [三种策略]
          stopRestart —— **保持之前的逻辑**：换相先停泵，阀到位后（泵相）
                        再按新模式配置启动；
          carry      —— **保持上一个模式的状态**：换相途中**不动**该泵
                        （物理现状就是上一模式的状态）；
          direct     —— **直接切到当前模式的状态**：换相**立即**按新模式
                        的目标启停该泵（与阀门切换并行）。
        [为什么要逐泵一份] 现场诉求是「搅拌泵要保持运行，进水泵可以先停」
        ——两个泵诉求不同 → 逐设备可配。
        [carry 的收尾] carry 且新模式**不选**该泵时，它在换相途中仍在转；
        换相完成（泵相）必须把它停掉，否则会一直转 → 记进
        `_carry_pending_stop`，由泵相收尾（见 `_step_pumps`）。
        [2026-11-26 实例化] devices/策略/转速/方向按**目标实例**
        （`_cycle_switch` 已先把 `_cycle_stage_idx` 记到目标实例 →
        `_mode_cfg_for` 读到的就是它）。
        """
        cfg_new = self._mode_cfg_for(new_mode) or {}
        selected = set(cfg_new.get("devices") or [])
        actions = {}
        policies = {}
        for dev_id, key in (("stirPump", proto.AUTO_MODE_STIR_SWITCH),
                            ("inletPump", proto.AUTO_MODE_INLET_SWITCH)):
            pol = self._switch_policy(new_mode, key)
            policies[dev_id] = pol
            want = dev_id in selected
            if pol == proto.AUTO_SWITCH_POLICY_CARRY:
                actions[dev_id] = "keep"
                # [搅拌启动时长 2026-12-17] carry 保持运行的搅拌：本实例的
                # 运行时长从**换相时刻**起算（上一实例的运行段不跨实例
                # 累计；此时 `_cycle_switch` 已清旧锚点、`_begin_mode_phase`
                # 尚未跑——锚点在这里记，时限在泵相/运行相由
                # `_step_stir_schedule` 收口）。
                if dev_id == "stirPump" and want:
                    self._stir_run_started_ms = self.ctx.now_ms()
            elif pol == proto.AUTO_SWITCH_POLICY_DIRECT:
                actions[dev_id] = "start" if want else "stop"
            else:
                actions[dev_id] = "stop"
            # [carry 收尾] 保持运行但新模式不要它 → 泵相必须停。
            if actions[dev_id] == "keep" and not want:
                self._carry_pending_stop.add(dev_id)
        # [加药搅拌泵换相策略 2026-12-13 用户「换相策略还要加加药搅拌泵」]
        # 与其它泵同款三选，逐循环实例；DO10 直控（命令即状态）。
        dosing_actions = {}
        dosing_policies = {}
        _ds_pol = self._switch_policy(
            new_mode, proto.AUTO_MODE_DOSING_STIR_SWITCH)
        _ds_want = "dosingStirPump" in selected
        dosing_policies["dosingStirPump"] = _ds_pol
        if _ds_pol == proto.AUTO_SWITCH_POLICY_CARRY:
            _ds_act = "keep"
        elif _ds_pol == proto.AUTO_SWITCH_POLICY_DIRECT:
            _ds_act = "start" if _ds_want else "stop"
        else:
            _ds_act = "stop"
        dosing_actions["dosingStirPump"] = _ds_act
        if _ds_act == "keep" and not _ds_want:
            self._carry_pending_stop.add("dosingStirPump")
        # [加药计量泵 / 加药调节阀换相策略 2026-12-13 用户「像搅拌泵一样
        # 三选可配」] 与 stirPump/inletPump 同款三选，逐**循环实例**配置：
        #   stopRestart（缺省）＝换相窗口先停泵/关阀，泵相再按目标模式恢复；
        #   carry      ＝换相途中不动（物理现状＝上一模式的状态）；
        #                目标模式不选它 → carry 泵由泵相收尾停（同搅拌泵），
        #                调节阀由泵相 `_step_regulators` 关回未选阀；
        #   direct     ＝换相立即切到目标模式的状态：泵选中就按公式启动、
        #                不选就停；阀选中就开到目标初始开度、不选就回 0。
        # [为什么阀的 direct 用 openPct] 流量闭环的 PID 只在泵相/运行相
        # 跑；换相窗口先给固定开度作为初始位置，随后 PID 在运行相接管。
        dosing_valve_pct = 0.0
        dp_dev = getattr(self.ctx._app, "dosing_pump", None)
        if dp_dev is not None and bool(getattr(dp_dev, "enabled", True)):
            _pol = self._switch_policy(new_mode,
                                       proto.AUTO_MODE_DOSING_PUMP_SWITCH)
            _want = "dosingPump" in selected
            dosing_policies["dosingPump"] = _pol
            if _pol == proto.AUTO_SWITCH_POLICY_CARRY:
                _act = "keep"
            elif _pol == proto.AUTO_SWITCH_POLICY_DIRECT:
                _act = "start" if _want else "stop"
            else:
                _act = "stop"
            dosing_actions["dosingPump"] = _act
            if _act == "keep" and not _want:
                self._carry_pending_stop.add("dosingPump")
        dv_dev = self.ctx.regulator("dosingValve")
        if dv_dev is not None:
            _pol = self._switch_policy(new_mode,
                                       proto.AUTO_MODE_DOSING_VALVE_SWITCH)
            _want = "dosingValve" in selected
            dosing_policies["dosingValve"] = _pol
            if _pol == proto.AUTO_SWITCH_POLICY_CARRY:
                _act = "keep"
            elif _pol == proto.AUTO_SWITCH_POLICY_DIRECT:
                if _want:
                    _act = "open"
                    _cfgv = self._valve_control_for(cfg_new, new_mode,
                                                    "dosingValve")
                    try:
                        dosing_valve_pct = float(
                            _cfgv.get(proto.AUTO_VC_OPEN_PCT, 50.0))
                    except (TypeError, ValueError):
                        dosing_valve_pct = 50.0
                    dosing_valve_pct = max(0.0, min(100.0,
                                                    dosing_valve_pct))
                else:
                    _act = "close"
            else:
                _act = "close"
            dosing_actions["dosingValve"] = _act
        self._log("自动循环：换相策略 搅拌泵=%s→%s 进水泵=%s→%s "
                  "加药泵=%s→%s 加药阀=%s→%s 加药搅拌泵=%s→%s"
                  "（目标模式[%s]）"
                  % (policies["stirPump"], actions["stirPump"],
                     policies["inletPump"], actions["inletPump"],
                     dosing_policies.get("dosingPump", "不适用"),
                     dosing_actions.get("dosingPump", "不适用"),
                     dosing_policies.get("dosingValve", "不适用"),
                     dosing_actions.get("dosingValve", "不适用"),
                     dosing_policies.get("dosingStirPump", "不适用"),
                     dosing_actions.get("dosingStirPump", "不适用"),
                     self._mode_name_of(new_mode)))
        if (actions["stirPump"] == "keep"
                and actions["inletPump"] == "keep"
                and all(v == "keep" for v in dosing_actions.values())):
            return                       # 都不用动
        async def _run():
            try:
                # ---- 进水泵 ----
                if actions["inletPump"] == "stop":
                    await self._stop_pumps()
                elif actions["inletPump"] == "start":
                    await self._start_inlet_pump()
                # ---- 加药计量泵（按实例策略）----
                _dp_act = dosing_actions.get("dosingPump")
                if _dp_act == "stop":
                    ok, err = await self._set_dosing_pump_running(False)
                    if not ok:
                        self._log("自动循环：换相关闭加药计量泵失败：%s"
                                  % err)
                elif _dp_act == "start":
                    ok, err = await self._start_dosing_pump(cfg_new)
                    if not ok:
                        self._log("自动循环：换相启动加药计量泵失败：%s"
                                  % err)
                # ---- 加药调节阀（按实例策略）----
                _dv_act = dosing_actions.get("dosingValve")
                if _dv_act in ("close", "open"):
                    _pct = 0.0 if _dv_act == "close" else dosing_valve_pct
                    ok, err = await self.ctx.set_regulator(
                        "dosingValve", _pct)
                    if ok:
                        self._reg_last["dosingValve"] = _pct
                    else:
                        self._log("自动循环：换相处置加药调节阀失败：%s"
                                  % err)
                # ---- 加药搅拌泵（按实例策略）----
                _ds_act = dosing_actions.get("dosingStirPump")
                if _ds_act == "stop":
                    ok, err = await self._stop_dosing_stir_pump()
                    if not ok:
                        self._log("自动循环：换相关闭加药搅拌泵失败：%s"
                                  % err)
                elif _ds_act == "start":
                    ok, err = await self._start_dosing_stir_pump()
                    if not ok:
                        self._log("自动循环：换相启动加药搅拌泵失败：%s"
                                  % err)
                # ---- 搅拌泵（变频器）----
                if actions["stirPump"] in ("stop", "start"):
                    vfd = self.ctx.vfd_snapshot()
                    if vfd is not None:
                        if actions["stirPump"] == "stop":
                            await self._stop_stir(vfd)
                        else:
                            await self._start_stir(vfd, cfg_new)
            except Exception as exc:                # noqa: BLE001
                self._log("自动循环：换相处置泵异常 %s" % exc)
        try:
            # [get_running_loop 而不是 get_event_loop] get_event_loop 在
            # **没有运行中 loop** 的线程会**新建**一个 loop（3.12 起是
            # 明确行为）→ 任务被投递到一个没人跑它的事件循环 → 退出时
            # "Task was destroyed but it is pending" 噪音 + 动作丢失。
            # 没有运行中的 loop → 本来就不该投递（换相同步入口不能 await）。
            loop = asyncio.get_running_loop()
        except RuntimeError:
            loop = None
        if loop is not None and not loop.is_closed():
            try:
                self._track_phase_task(asyncio.ensure_future(_run()))
            except Exception as exc:                # noqa: BLE001
                self._log("自动循环：换相处置泵投递失败 %s" % exc)
        else:
            self._log("自动循环：换相处置泵未投递（当前无运行中的事件循环）")

    # [旧的「换相一律停泵」实现 2026-11-14] 已被 `_apply_switch_policies`
    # 取代（逐泵策略：先停再启 / 保持上一模式 / 直接切到当前模式）→ 删除，
    # 免得两套逻辑并存（新的策略在 carry/direct 下**不能**先停泵）。

    def _mode_name_of(self, mode):
        for mid, name in proto.AUTO_MODES:
            if mid == mode:
                return name
        return mode

    # ---- 阀相 ----
    # ---- 调节阀闭环（2026-12-05 用户口径）----
    #: rid -> 中文名（日志/告警文案）。
    REG_NAMES = {"inletValve": "进水调节阀",
                 "dosingValve": "加药调节阀"}

    def _reg_selected(self):
        """当前模式（实例）设备清单（读不到返回空集）。"""
        try:
            return set(self._mode_cfg_for(self.mode).get("devices") or [])
        except Exception:                               # noqa: BLE001
            return set()

    def _reg_flow_lph(self, rid, measured):
        """把某阀实测流量折算到该阀设定量纲（dosingValve=L/h）。

        [2026-12-15] 加药阀 flowSet 改 L/h，但 K24 实测（ctx.dosing_flow_instant）
        仍保持仪表口径：time_unit=0 为 L/min（×60），time_unit=1 已是 L/h
        （原值）。拿不到 time_unit 时按分钟档处理（×60）——现场 K24 缺省档，
        注释说明；进水阀（m³/h）原样返回，绝不换算。
        """
        if rid != "dosingValve":
            return float(measured)
        tu = 0
        try:
            dev = getattr(self.ctx._app, "dosing_flow", None)
            tu = int(getattr(dev, "time_unit", 0) or 0)
        except Exception:                               # noqa: BLE001
            tu = 0
        return float(measured) * (60.0 if tu == 0 else 1.0)

    def _reg_pid_target(self, rid, cfgv, measured, now_ms):
        """增量式安全的位置式 PID：返回 0~100 的开度目标（未限幅）。

        [PID 全局化 2026-12-09] kp/ki/kd 改取全局一份（ctx.valve_pid）——
        cfgv 只再供 AUTO_VC_FLOW_SET（工艺设定仍逐模式/逐实例）。
        [量纲 2026-12-15] 加药阀设定 L/h 与实测（K24 L/min 或 L/h）先经
        _reg_flow_lph 统一到 L/h 再算误差；进水阀不变。
        """
        st = self._reg_pid.get(rid)
        pidv = self.ctx.valve_pid(rid)
        ki = float(pidv.get(proto.AUTO_VC_KI, 0.0))
        fresh = st is None
        if fresh:
            # [初值=当前开度] 积分初值让输出从"当前已受理开度"起步，避免
            # 一开始把阀猛地拉向 0（执行器满行程约 9s，来回摆代价很大）。
            base = self._reg_last.get(rid)
            # [加药阀首次全开 2026-12-14] 无记录时首次目标=100%，积分初值
            # 也按 100% 起步（而不是 0），下一拍 PID 从全开往下微调、不
            # 剧烈来回摆。只针对 dosingValve，进水阀维持原口径。
            if (rid == "dosingValve" and base is None
                    and self.ctx.regulator(rid) is not None):
                base = 100.0
            st = {"i": (float(base) / ki if (base is not None and ki > 0)
                        else 0.0),
                  "prev_err": None, "t": now_ms}
            self._reg_pid[rid] = st
        # 首拍 dt=0（不把"还没走过的这段时间"算进积分/微分）。
        dt = 0.0 if fresh else max(0.2, min(5.0,
                                            (now_ms - st["t"]) / 1000.0))
        st["t"] = now_ms
        # flowSet 已是 L/h（设定量纲）；只把实测折算到同量纲再比。
        err = float(cfgv.get(proto.AUTO_VC_FLOW_SET, 0.0)) - self._reg_flow_lph(rid, float(measured))
        st["i"] += err * dt
        if ki > 0.0:
            # 抗积分饱和：积分项最多贡献 ±100% 开度（输出本身还要再夹
            # 0~100）。[2026-12-05 本机闭环实锅] 原 ±50 太紧：默认
            # kp=5/ki=1 时阀需要 60% 开度才能到设定流量，积分卡在 50%
            # → 误差长期停在 0.5 m/h、永远"差一点"。
            st["i"] = max(-100.0 / ki, min(100.0 / ki, st["i"]))
        else:
            st["i"] = 0.0
        deriv = 0.0 if st["prev_err"] is None             else (err - st["prev_err"]) / dt
        st["prev_err"] = err
        out = (float(pidv.get(proto.AUTO_VC_KP, 0.0)) * err
               + ki * st["i"]
               + float(pidv.get(proto.AUTO_VC_KD, 0.0)) * deriv)
        return max(0.0, min(100.0, out))

    def _reg_log_cmd(self, rid, mode, target, cfgv, now_ms):
        if not self.ctx.throttle("reg_cmd_%s" % rid, 5000, now_ms):
            return
        name = self.REG_NAMES.get(rid, rid)
        # [PID 全局化 2026-12-09] 日志里的 PID 三值与闭环同源（全局）。
        pidv = self.ctx.valve_pid(rid)
        if mode == "close":
            self._log("调节阀[%s]：本模式未选中 → 关回 0%%" % name)
        elif mode == proto.AUTO_VC_MODE_FIXED:
            self._log("调节阀[%s]：固定开度 → %.1f%%" % (name, target))
        else:
            self._log("调节阀[%s]：流量闭环 → %.1f%%（设定 %.2f，"
                      "PID %.1f/%.2f/%.1f）"
                      % (name, target, cfgv.get(proto.AUTO_VC_FLOW_SET, 0.0),
                         pidv.get(proto.AUTO_VC_KP, 0.0),
                         pidv.get(proto.AUTO_VC_KI, 0.0),
                         pidv.get(proto.AUTO_VC_KD, 0.0)))

    def _reg_log_hold(self, rid, now_ms):
        if self.ctx.throttle("reg_hold_%s" % rid, 10000, now_ms):
            self._log("调节阀[%s]：流量读数不可用（离线/数据过期），"
                      "保持当前开度" % self.REG_NAMES.get(rid, rid))

    def _reg_log_fail(self, rid, err, now_ms):
        if self.ctx.throttle("reg_fail_%s" % rid, 5000, now_ms):
            self._log("调节阀[%s]：下发失败 %s"
                      % (self.REG_NAMES.get(rid, rid), err or "未知"))

    # ---- 阀开度→流量自学习（2026-12-10） ----

    def _reg_log_learn(self, rid, flow_set, measured, pred_open, count,
                       now_ms):
        """自学习跃迁日志（5s 限频，与 reg_cmd 同密度不刷屏）。"""
        if not self.ctx.throttle("reg_learn_%s" % rid, 5000, now_ms):
            return
        name = self.REG_NAMES.get(rid, rid)
        self._log("调节阀[%s]：自学习预测 → 设定 %.2f（当前 %.2f）"
                  "跳到 %.1f%%（样本 %d）"
                  % (name, float(flow_set), float(measured),
                     float(pred_open), int(count)))

    def _learn_maybe_sample(self, rid, open_pct, measured, now_ms):
        """稳定拍->样本表滚动更新（存 cfg 内存，节流落盘）。

        判据：开度已到位（_reg_last≈下发目标）、流量连续 N 拍变化很小
        → 这是稳态点，记 (开度, 流量)。设备用久了特性会漂，同开度样本
        按 0.7旧+0.3新 融合，不会一次学死后不变。
        """
        st = self._learn_stable.get(rid)
        prev = st.get("flow") if st else None
        # [逐阀容差 2026-12-10；量纲 2026-12-15] 两阀量纲不同（进水
        # m³/h 波动 ~0.1，加药容差 0.03 为 L/h 口径原值——用户确认数值
        # 对、仅单位标签曾错标 L/min）→ 共用 0.1 会让加药阀永远判
        # "不稳定"（样本表一条都记不上）；实测先经 _reg_flow_lph 换算
        # 到 L/h 再比。
        _tol = float(proto.AUTO_LEARN_STABLE_PCT.get(
            rid, 0.1)) if isinstance(proto.AUTO_LEARN_STABLE_PCT, dict) \
            else float(proto.AUTO_LEARN_STABLE_PCT)
        measured_lph = self._reg_flow_lph(rid, float(measured))
        stable = (prev is not None
                  and abs(measured_lph - float(prev)) < _tol)
        ticks = (st.get("ticks", 0) + 1) if stable else 1
        self._learn_stable[rid] = {"flow": measured_lph,
                                   "ticks": ticks,
                                   "open": float(open_pct)}
        if ticks < proto.AUTO_LEARN_STABLE_TICKS:
            return
        try:
            tables = getattr(getattr(self.ctx, "_app", None),
                             "cfg", None).valve_learn["tables"]
        except Exception:                               # noqa: BLE001
            return
        old = tables.get(rid) or []
        new = proto.learn_update(old, open_pct, measured_lph)
        if new != [list(r) for r in old]:
            tables[rid] = [list(r) for r in new]
            # 节流落盘（5 分钟一次，避免每拍写 flash）。
            if self.ctx.throttle("valve_learn_save", 300000, now_ms):
                try:
                    self.ctx._app.cfg.save()
                except Exception:                       # noqa: BLE001
                    pass

    def _step_regulators(self, now_ms):
        """驱动两台调节阀（固定开度 / 流量闭环 PID）。

        [在哪跑] 泵相与运行相每拍调用；内部 AUTO_VC_TICK_MS 节流（执行器
        是慢设备，流量计 500ms 一拍，1s 一次足够）。未选中的阀在泵相/
        运行相统一关回（只在**本轮曾下发过**时发，避免动了无关设备）。
        [读不到不动作] 流量计离线/数据过期 → 保持当前开度并
        限频记日志（不拿缺数据当 0 流量去猛开阀）。
        [失败重试] 下发失败不更新 _reg_last → 下一拍按同一目标重发。
        """
        if now_ms < self._reg_next_ms:
            return
        self._reg_next_ms = now_ms + proto.AUTO_VC_TICK_MS
        selected = self._reg_selected()
        cfg_map = self._mode_cfg_for(self.mode)
        for rid in proto.AUTO_VC_DEVICES:
            task = self._reg_tasks.get(rid)
            if task is not None:
                if not task.done():
                    continue
                self._reg_tasks.pop(rid, None)
                try:
                    ok, err = task.result()
                except Exception as exc:                # noqa: BLE001
                    ok, err = False, str(exc)
                pend = self._reg_pending.pop(rid, None)
                if ok and pend is not None:
                    self._reg_last[rid] = pend
                elif not ok:
                    self._reg_log_fail(rid, err, now_ms)
            cfgv = self._valve_control_for(cfg_map, self.mode, rid)
            mode = str(cfgv.get(proto.AUTO_VC_MODE,
                                proto.AUTO_VC_MODE_FIXED))
            target = None
            if rid not in selected:
                last0 = self._reg_last.get(rid)
                if last0 is not None and last0 > 0.05:
                    target = 0.0
                    mode = "close"
            elif mode == proto.AUTO_VC_MODE_FIXED:
                target = max(proto.AUTO_VC_OPEN_PCT_MIN,
                             min(proto.AUTO_VC_OPEN_PCT_MAX,
                                 float(cfgv.get(proto.AUTO_VC_OPEN_PCT,
                                                proto.AUTO_VC_OPEN_PCT_DEF))))
            else:
                # [稳瞬时流量 2026-12-07] 进水阀闭环测量值 = 主流量计瞬时
                # 流量（m³/h 原值），不再除面积换滤速 —— 闭环稳的是流量，
                # 面积只服务滤速显示（flow_velocity_mh 保留给滤速显示）。
                # [加药计量泵闭环 2026-12-12] 加药流量计被禁用且本模式勾选
                # 计量泵 → 规格 §4 分支 b：阀全开 100%（两个入口同口径，
                # 不能让 PID 用陈旧流量把全开又拉回去）。
                dp_full_open = (rid == "dosingValve" and
                                not getattr(self.ctx._app.cfg,
                                            "enable_dosing_flow", True) and
                                "dosingPump" in set(
                                    self._mode_cfg_for(self.mode).get(
                                        "devices") or []))
                if dp_full_open:
                    target = 100.0
                else:
                    measured = (self.ctx.flow_instant()
                                if rid == "inletValve"
                                else self.ctx.dosing_flow_instant())
                    if measured is None:
                        self._reg_log_hold(rid, now_ms)
                        continue
                if not dp_full_open:
                    # [开度→流量自学习 2026-12-10] 偏差大于阈值且有足够样本
                    # → 直接跳到预测开度（绕过每拍 20% 限速；这是"粗调"），
                    # 剩余误差下一拍起交 PID 微调。样本不足/表不覆盖 flowSet
                    # → 维持原 PID（不瞎外推）。
                    flow_set = float(cfgv.get(proto.AUTO_VC_FLOW_SET, 0.0))
                    learn = self.ctx.valve_learn()
                    table = learn["tables"].get(rid) or []
                    # [逐阀阈值 2026-12-10；量纲 2026-12-15] 两台阀量纲
                    # 不同（m³/h vs L/h）→ 阈值按阀取；加药实测 K24 先经
                    # _reg_flow_lph 换算到 L/h 再比；老 cfg 的单值形状在
                    # ctx.valve_learn() 里已归成映射（见 normalize_learn_jump）。
                    _jump_map = learn.get("jumpFlow")
                    if isinstance(_jump_map, dict):
                        jump_flow = float(_jump_map.get(
                            rid, proto.default_learn_jump(rid)))
                    else:
                        jump_flow = float(_jump_map)
                    deviation = abs(flow_set -
                                    self._reg_flow_lph(rid, float(measured)))
                    pred = -1.0
                    jumped = False
                    if (deviation > jump_flow
                            and rid not in self._learn_jumped
                            and len(table) >= 3):
                        pred = proto.predict_open(table, flow_set)
                        if pred >= 0:
                            target = max(0.0, min(100.0, pred))
                            self._learn_jumped.add(rid)
                            jumped = True
                            self._reg_log_learn(rid, flow_set, measured,
                                                target, len(table), now_ms)
                    else:
                        if deviation <= jump_flow:
                            self._learn_jumped.discard(rid)
                    if not jumped:
                        target = self._reg_pid_target(rid, cfgv, measured,
                                                      now_ms)
                        last0 = self._reg_last.get(rid)
                        if last0 is not None:
                            target = max(
                                last0 - proto.AUTO_VC_MAX_STEP_PCT,
                                min(last0 + proto.AUTO_VC_MAX_STEP_PCT, target))
                    # [加药阀首次全开 2026-12-14 用户口径] 自动模式里泵按
                    # 公式算到频率后，加药调节阀若"无已受理开度记录"且启用，
                    # 第一拍先全开 100%，再由 PID 修正 —— 避免开局按小误差
                    # 算出小开度把药量节流住（泵频率理论值可能偏大，先全开
                    # 更保险）。只针对 dosingValve：进水阀与其它阀保持原逻辑；
                    # ctx.regulator() 非 None 保证"已启用/已装配"。
                    if (rid == "dosingValve"
                            and self._reg_last.get(rid) is None
                            and self.ctx.regulator(rid) is not None):
                        target = 100.0
                        if self.ctx.throttle("reg_first_open_" + rid,
                                             5000, now_ms):
                            self._log("加药调节阀：无开度记录，首次全开 100%%"
                                      "（随后由 PID 修正）")
                    # 稳态样本滚动学习（不论这拍是跃迁还是 PID，到位后都学）。
                    last_open = self._reg_last.get(rid)
                    if last_open is not None:
                        self._learn_maybe_sample(rid, last_open, measured,
                                                 now_ms)
            if target is None:
                continue
            dev = self.ctx.regulator(rid)
            if dev is None:
                continue
            last = self._reg_last.get(rid)
            deadband = (0.1 if mode in ("close", proto.AUTO_VC_MODE_FIXED)
                        else proto.AUTO_VC_DEADBAND_PCT)
            if last is not None and abs(target - last) < deadband:
                # [卡位补发 2026-12-17] _reg_last 记的是"上次下发的目标"，
                # 不是阀实际位置。阀通信故障恢复后可能卡在旧开度（如目标
                # 50% 却卡在 99%），此前 abs(target-last)<deadband 恒成立
                # ⇒ 永不重发。现追加"设备实际开度已到位"判据：仅在
                # target≈last **且** pos_pct≈target 时才跳过；pos 读不到
                # （老桩/无该属性）退回原行为只比 last，保持兼容。
                #
                # 纠正重发必须限频（2s 一次），否则对卡死的阀每拍都刷总线；
                # 正常 PID 目标变化的下发不经过这里，不受此节流影响。
                pos = getattr(dev, "pos_pct", None)
                arrived = True if pos is None else (
                    abs(float(pos) - target) <= self.REG_POS_CORRECT_EPS)
                if arrived:
                    continue
                if not self.ctx.throttle("reg_correct_" + rid,
                                         self.REG_CORRECT_THROTTLE_MS, now_ms):
                    continue
                self._log("调节阀[%s]开度未到位（目标 %.1f%%，实际 %s%%），"
                          "补发一次" % (rid, target,
                                        "%.1f" % float(pos) if pos is not None
                                        else "未知"))
            self._reg_pending[rid] = target
            try:
                self._reg_tasks[rid] = asyncio.ensure_future(
                    self.ctx.set_regulator(rid, target))
            except Exception as exc:                    # noqa: BLE001
                self._reg_pending.pop(rid, None)
                self._reg_log_fail(rid, str(exc), now_ms)
                continue
            self._reg_log_cmd(rid, mode, target, cfgv, now_ms)

    def _step_valves(self, now_ms):
        """下发阀命令（节流重发）+ 校验全部到位；超时/故障即中止模式。"""
        # 1) 命令下发：未受理的阀逐个投递（失败按 VALVE_CMD_RETRY_MS 重试）。
        for idx, want in sorted(self._valve_targets.items()):
            if idx in self._valve_cmd_acked:
                continue
            if not self.ctx.throttle("autovalve%d" % idx,
                                     self.VALVE_CMD_RETRY_MS, now_ms):
                continue
            coro = (self.ctx.open_valve(idx) if want
                    else self.ctx.close_valve(idx))
            self._track_phase_task(asyncio.ensure_future(
                self._valve_cmd_done(idx, coro)))
        # 2) 到位校验：任何一路判故障（阀层超时/互斥反馈）→ 立即中止；
        #    还有没到位的 → 等下一拍，整体超过截止时刻 → 序列超时中止。
        # [等待口径 2026-11-13 用户定案] 未选阀打到关闭状态**是要等待的**
        # （确保未参与生产的阀确实关回才开泵）——目标表含未选阀（关目标），
        # 等待含未选阀。现场未接线的阀给不出关到位 → 超时报警=保护行为
        # （要么接线、要么接受该时段的报警）。
        for idx, want in sorted(self._valve_targets.items()):
            state = self.ctx.valve_state(idx)
            if state == proto.HsfValveState.Fault:
                self._abort_mode(now_ms, proto.AUTO_ALARM_VALVE_TIMEOUT,
                                 "模式[%s]：阀%d 动作超时未到位（判故障）"
                                 % (self._mode_name(), idx + 1))
                return
            target = (proto.HsfValveState.Open if want
                      else proto.HsfValveState.Closed)
            if state == target:
                continue
            if now_ms > self._valve_deadline_ms:
                self._abort_mode(now_ms, proto.AUTO_ALARM_VALVE_TIMEOUT,
                                 "模式[%s]：阀%d 动作超时未到位"
                                 % (self._mode_name(), idx + 1))
                return
            return                      # 还有阀在途中，等下一拍
        # 3) 全部到位 → 泵相。
        self.phase = self.PHASE_PUMPS
        self._phase_at = now_ms
        self._log("自动模式[%s]：阀全部到位 → 启动泵" % self._mode_name())

    async def _valve_cmd_done(self, idx, coro):
        """等一记阀命令的受理结果；成功才记账（失败的下一拍节流重发）。"""
        try:
            ok, _err = await coro
        except Exception:                           # noqa: BLE001
            ok = False
        if ok:
            self._valve_cmd_acked.add(idx)

    # ---- 泵相 ----
    # ---- 加药计量泵闭环（2026-12-12 用户定案，规格 §4 三分支）----
    #: 频率换算公式（服务端单一事实源，模块级 dosing_pump_freq_raw）：
    #: raw=clamp(round(flowSet/maxFlow×maxFreq), 1, maxFreq)——flowSet
    #: 与 maxFlow（配置键 max_flow_lpm 沿用不改，实为泵最大流量 L/h）
    #: 同为 L/h 口径（2026-12-15 加药阀设定改 L/h 后同量纲，60 倍取消）；
    #: maxFreq
    #: 可配（2026-12-14 用户拍板做成配置，满标频率原始值，缺省 180=固件
    #: 实测满量程），pct=raw/1.8（与 devices.DosingPump.RAW_FULL 单源），
    #: 再 set_frequency_pct。maxFlow 0/非法 fail-closed 回缺省 10.0
    #: 并记日志（不许除零）。
    DOSING_PUMP_TICK_MS = 1000

    def _dosing_pump_max_flow(self):
        try:
            val = float(getattr(self.ctx._app.cfg,
                                "dosing_pump_max_flow_lpm",
                                proto.DOSING_PUMP_MAX_FLOW_LPM_DEF))
        except (TypeError, ValueError):
            val = proto.DOSING_PUMP_MAX_FLOW_LPM_DEF
        if val < proto.DOSING_PUMP_MAX_FLOW_LPM_MIN or val > \
                proto.DOSING_PUMP_MAX_FLOW_LPM_MAX:
            self._log("加药计量泵：maxFlowLpm=%r 非法，按缺省 %.1f L/h"
                      % (val, proto.DOSING_PUMP_MAX_FLOW_LPM_DEF))
            return proto.DOSING_PUMP_MAX_FLOW_LPM_DEF
        return val

    def _dosing_pump_max_freq(self):
        """最大频率配置（满标频率原始值；镜像 _dosing_pump_max_flow 防御）。"""
        try:
            val = int(getattr(self.ctx._app.cfg,
                              "dosing_pump_max_freq",
                              proto.DOSING_PUMP_MAX_FREQ_DEF))
        except (TypeError, ValueError):
            val = proto.DOSING_PUMP_MAX_FREQ_DEF
        if val < proto.DOSING_PUMP_MAX_FREQ_MIN or val > \
                proto.DOSING_PUMP_MAX_FREQ_MAX:
            self._log("加药计量泵：maxFreq=%r 非法，按缺省 %d"
                      % (val, proto.DOSING_PUMP_MAX_FREQ_DEF))
            return proto.DOSING_PUMP_MAX_FREQ_DEF
        return val

    def _dosing_pump_selected(self):
        """当前运行模式是否勾选了 dosingPump（组合模式读实例）。"""
        return "dosingPump" in set(
            self._mode_cfg_for(self.mode).get("devices") or [])

    def _dosing_pump_target_pct(self, cfg_mode):
        """按当前模式配置算计量泵目标频率（%，服务端单一公式）。

        flowSet(L/h) / maxFlow(L/h) → raw=clamp(round(
        flowSet/maxFlow×maxFreq), 1, maxFreq)（maxFreq 可配，缺省
        180=100%；pct=raw/1.8，与 devices.DosingPump.RAW_FULL 单源；
        钳位在模块级 dosing_pump_freq_raw 里做），返回
        ``(pct, flow_set, max_flow)``（pct=raw/1.8，0~100%）。非 flow
        控制方式或无 flowSet → None。maxFlow 配置键沿用 max_flow_lpm，
        数值实为 L/h（2026-12-15 与 flowSet 同量纲口径）。
        """
        cfgv = self._valve_control_for(cfg_mode, self.mode, "dosingValve")
        if cfgv.get(proto.AUTO_VC_MODE) != proto.AUTO_VC_MODE_FLOW:
            return None
        flow_set = cfgv.get(proto.AUTO_VC_FLOW_SET)
        if flow_set is None:
            return None
        try:
            flow_set = float(flow_set)
        except (TypeError, ValueError):
            return None
        max_flow = self._dosing_pump_max_flow()
        max_freq = self._dosing_pump_max_freq()
        _full = devices.DosingPump.RAW_FULL
        # 钳位（1~maxFreq）与除零防御都在公式函数里。
        raw = dosing_pump_freq_raw(flow_set, max_flow, max_freq)
        return raw / (_full / 100.0), flow_set, max_flow

    def _step_dosing_pump(self, now_ms):
        """加药闭环三分支（规格 §4；1s 节流 + 只下发变化档位）。

        ① 加药阀配成 flow 且有 flowSet：
           a. 流量计启用且在线新鲜 → 泵按公式给频，阀继续既有 PID；
           b. 流量计禁用/离线/陈旧 → 泵仍按公式给频；若本模式配了
              加药阀（不论 fixed/flow）→ 阀全开 100%；没配阀不管。
        ② 无 flowSet/非 flow 模式 → 不动泵频率（泵本身按启停命令工作）。
        """
        if not self._dosing_pump_selected():
            return
        if self.ctx.throttle("_dosing_pump_tick", self.DOSING_PUMP_TICK_MS,
                             now_ms) is False:
            return
        dev = getattr(self.ctx._app, "dosing_pump", None)
        if dev is None:
            return
        cfg_mode = self._mode_cfg_for(self.mode)
        target = self._dosing_pump_target_pct(cfg_mode)
        if target is None:
            return
        pct, flow_set, max_flow = target
        # 频率只在变化时下发（避免每秒 FC06 刷总线）。
        if self._dosing_pump_last_pct is None or \
                abs(pct - self._dosing_pump_last_pct) > 1e-6:
            if self._dosing_pump_task is not None and \
                    not self._dosing_pump_task.done():
                return
            self._dosing_pump_task = asyncio.ensure_future(
                self._dosing_pump_write_freq(dev, pct))
        # ---- 分支判定：流量计在线（新鲜）与否 ----
        # [新鲜度 2026-12-12] "在线"不够：设备 online 但在阈值外没有新数据
        # （stale）时同样不可信 → 归入分支 b（泵按公式、有阀全开）。阈值
        # 用 app 的 _dosing_stale_ms（与健康表同一事实源，随周期联动）。
        df = getattr(self.ctx._app, "dosing_flow", None)
        _fresh = False
        if df is not None and bool(getattr(df, "online", False)):
            try:
                _fresh = (now_ms - int(df.last_ok_ms)
                          <= int(self.ctx._app._dosing_stale_ms(df)))
            except (AttributeError, TypeError, ValueError):
                _fresh = True          # 阈值算不出时按在线处理（不误全开）
        flow_ok = bool(getattr(self.ctx._app.cfg, "enable_dosing_flow",
                               True)) and _fresh
        if flow_ok:
            # 分支 a：阀继续走 _step_regulators 的 PID（本方法不动阀）。
            return
        # 分支 b：流量计禁用/离线/陈旧 → 有阀则全开（不论 fixed/flow）。
        if "dosingValve" in set(cfg_mode.get("devices") or []):
            reg = self.ctx.regulator("dosingValve")
            if reg is not None:
                last = self._reg_last.get("dosingValve")
                if last is None or abs(100.0 - last) >= 0.1:
                    self._reg_pending["dosingValve"] = 100.0
                    self._reg_tasks["dosingValve"] = asyncio.ensure_future(
                        self.ctx.set_regulator("dosingValve", 100.0))
                    self._reg_last["dosingValve"] = 100.0
                    self._log("加药计量泵：加药流量计不可用，加药调节阀全开"
                              "（formula flowSet=%.3f max=%.3f → %.1f%%）"
                              % (flow_set, max_flow, pct))

    async def _dosing_pump_write_freq(self, dev, pct):
        pct = max(0.0, min(100.0, float(pct)))
        try:
            ok, err = await dev.set_frequency_pct(pct)
        except Exception as exc:                        # noqa: BLE001
            ok, err = False, str(exc)
        if ok:
            self._dosing_pump_last_pct = pct
            self.last_error = ""
        else:
            self.last_error = str(err)
            self._log("加药计量泵：频率下发 %.1f%% 失败：%s" % (pct, err))
        return ok, err

    async def _set_dosing_pump_running(self, on):
        """启停加药计量泵（FC06 写 0x0003=1/0；设备层幂等）。"""
        dev = getattr(self.ctx._app, "dosing_pump", None)
        if dev is None:
            return False, "加药计量泵未装配"
        try:
            return await dev.set_running(bool(on))
        except Exception as exc:                        # noqa: BLE001
            return False, str(exc)

    async def _start_dosing_pump(self, cfg_mode):
        """泵相启动计量泵：**先按公式给频、再开使能**。

        [为什么先给频 2026-12-12 审查] 直接 set_running(True) 会带着上一轮
        的旧频率启泵，公式频率最晚要等运行相 1s 聪才下发 → 启泵后有一秒
        按旧档位加药。这里先算公式档位并写入，再开使能。
        """
        dev = getattr(self.ctx._app, "dosing_pump", None)
        if dev is not None:
            target = self._dosing_pump_target_pct(cfg_mode)
            if target is not None:
                pct = target[0]
                try:
                    ok, err = await dev.set_frequency_pct(pct)
                except Exception as exc:                # noqa: BLE001
                    ok, err = False, str(exc)
                if ok:
                    self._dosing_pump_last_pct = pct
                else:
                    self._log("加药计量泵：启动前频率 %.1f%% 下发失败：%s"
                              % (pct, err))
        return await self._set_dosing_pump_running(True)

    def _step_pumps(self, now_ms):
        """按配置下发泵启动；全部受理成功 → 进入运行相。

        [失败先重试再中止 2026-11-13·对齐 C 端泵相宽限] 泵写路径的前置
        在线判定是单拍瞬时值（总线一轮停滞的抖动窗会把"可写"误报成
        "离线"）：首败起 PUMP_PHASE_GRACE_MS 宽限、留在泵相逐拍重投
        （任务表置 None → 下一拍重建重发），过限仍失败才按与一次性失败
        完全相同的文字/类别中止（中止文案报首败原因，与 C s_pumpFirstErr
        同口径——重试期间错误会刷，报第一因）。
        """
        # [调节阀 2026-12-05] 泵相也开始驱动调节阀（固定开度=尽早到位；
        # 流量闭环在运行相持续调节；未选中的阀在这两相统一关回）。
        self._step_regulators(now_ms)
        if self._pump_tasks is None:
            # [2026-11-26 实例化] 泵启动参数（选了哪些泵/转速/方向/加速度）
            # 读**当前实例**（组合模式）；单模式仍读 auto.modes。
            cfg_mode = self._mode_cfg_for(self.mode)
            selected = set(cfg_mode.get("devices") or [])
            tasks = []
            if "stirPump" in selected:
                vfd = self.ctx.vfd_snapshot()
                if vfd is None:
                    self._abort_mode(now_ms,
                                     proto.AUTO_ALARM_DEVICE_UNAVAILABLE,
                                     "模式[%s]：搅拌泵（变频器）未装配"
                                     % self._mode_name())
                    return
                # [延迟启动 2026-12-17] 实例勾了延迟 → 泵相**不下发** START，
                # 进运行相后再延迟 N 才真正启动（`_on_running_enter` 排程、
                # `_step_stir_schedule` 每拍驱动）；未勾/延迟 0 → 立即启动。
                if self._stir_delay_ms > 0:
                    self._stir_delay_pending = True
                else:
                    tasks.append(asyncio.ensure_future(
                        self._start_stir(vfd, cfg_mode)))
            if "inletPump" in selected:
                tasks.append(asyncio.ensure_future(self._start_inlet_pump()))
            # [加药搅拌泵 2026-12-07] 照 inletPump（DO6 泵）先例：PumpBank
            # index 1（DO10）IO 直控。选中才启动；**停止路径不用单独写**——
            # _stop_pumps 遍历全 bank（急停/停止/换相收尾都经它），天然把
            # 本泵一并关掉。
            if "dosingStirPump" in selected:
                tasks.append(asyncio.ensure_future(
                    self._start_dosing_stir_pump()))
            # [加药计量泵 2026-12-12] 选中即在泵相启动泵使能（0x0003=1）。
            # 启动前先按公式写频率（_start_dosing_pump），避免带旧档启泵；
            # 运行相 _step_dosing_pump 只做变化维护。
            if "dosingPump" in selected:
                tasks.append(asyncio.ensure_future(
                    self._start_dosing_pump(cfg_mode)))
            # [换相策略收尾 2026-11-14] carry 的泵在换相途中仍在转，而新
            # 模式**不选**它 → 这里（泵相＝换相完成）必须把它停掉，否则
            # 它会一直转（泵相只"启动选中的"，从不停"没选的"）。
            #
            # [待停集合只在成功后清 2026-11-16 审计] 原来建表后立刻把
            # `_carry_pending_stop` 清空 → 收尾停泵一旦失败（总线抖动）进
            # 宽限重投时集合已空 → 重投只重建"选中泵"的启动任务 → 那台
            # carry 泵**永远没人停**（新模式没选它，运行相更不会停它）。
            # → 集合保留到验收：全部成功（进运行相）才清；失败重投时
            #   这里的 for 会再次为仍在集合里的泵建停止任务（STOP 幂等，
            #   重复下发无害）。宽限耗尽仍失败 → _abort_mode 中止（本来
            #   就该把"没停干净"当失败报出来）。
            for dev_id in sorted(self._carry_pending_stop):
                if dev_id in selected:
                    continue
                if dev_id == "stirPump":
                    vfd = self.ctx.vfd_snapshot()
                    if vfd is not None:
                        tasks.append(asyncio.ensure_future(
                            self._stop_stir(vfd)))
                elif dev_id == "inletPump":
                    tasks.append(asyncio.ensure_future(self._stop_pumps_agg()))
                # [加药搅拌泵 2026-12-07] 收尾单停（不 `_stop_pumps_agg`：
                # 那会把全 bank 重停一遍——已选泵刚启动又被关掉）。
                elif dev_id == "dosingStirPump":
                    tasks.append(asyncio.ensure_future(
                        self._stop_dosing_stir_pump()))
                elif dev_id == "dosingPump":
                    tasks.append(asyncio.ensure_future(
                        self._set_dosing_pump_running(False)))
            # 配置至少有泵之外还可能有纯阀模式：无泵任务直接进运行相。
            self._pump_tasks = tasks
            if not tasks:
                self._carry_pending_stop = set()
                self.phase = self.PHASE_RUNNING
                self._log("自动模式[%s]：无泵配置，进入运行" % self._mode_name())
                # [搅拌排程 2026-12-17] 进运行相的排程记账（延迟/时长锚点）
                # ——与下方"全部成功"入口同款。
                self._on_running_enter(now_ms)
            return
        # 等全部下发任务落定，逐个验收。
        if not all(t.done() for t in self._pump_tasks):
            return
        first_err = ""
        for t in self._pump_tasks:
            try:
                ok, err = t.result()
            except Exception as exc:                # noqa: BLE001
                ok, err = False, str(exc)
            if not ok and not first_err:
                first_err = err or "未知"
        if not first_err:
            # 全部成功（含 carry 收尾停泵）→ 待停集合使命完成。
            self._carry_pending_stop = set()
            self._pump_deadline_ms = 0
            self._pump_first_err = ""
            self.phase = self.PHASE_RUNNING
            self._log("自动模式[%s]：设备全部启动，进入运行" % self._mode_name())
            # [搅拌排程 2026-12-17] 进运行相的排程记账（延迟/时长锚点）。
            self._on_running_enter(now_ms)
            return
        # ---- 宽限窗口：首败起算、逐拍重投；过限才中止 ----
        if self._pump_deadline_ms == 0:
            self._pump_deadline_ms = now_ms + self.PUMP_PHASE_GRACE_MS
            self._pump_first_err = first_err
            self._log("自动模式[%s]：泵启动失败 %s（%.1fs 内重试）"
                      % (self._mode_name(), first_err,
                         self.PUMP_PHASE_GRACE_MS / 1000.0))
        if now_ms <= self._pump_deadline_ms:
            # 留在泵相：任务表置 None → 下一拍重建重发（含已受理的泵——
            # START 类命令幂等，重发无害；C 端只重投未受理项，效果一致）。
            self._pump_tasks = None
            return
        self._abort_mode(now_ms, proto.AUTO_ALARM_ACTION_FAILED,
                         "模式[%s]：泵启动失败 %s"
                         % (self._mode_name(), self._pump_first_err or "未知"))

    # ---- 搅拌电机扩展：延迟启动 / 启动时长（2026-12-17 用户定案）----
    def _on_running_enter(self, now_ms):
        """进入**运行相**的搅拌排程记账（泵相两个成功入口都会调）。

        · 勾了延迟 → 记到期时刻（泵相没启动，`_step_stir_schedule` 到点
          真正下发 START）；
        · 未勾延迟（含延迟=0）→ 搅拌已被泵相下发 START ⇒ 运行时长锚点
          ＝进运行相这一刻；
        · carry 保持运行的搅拌已在 `_apply_switch_policies` 记过锚点
          （换相时刻）→ **不覆盖**（先记的更接近"真正启动时刻"）。
        """
        selected = set(self._mode_cfg_for(self.mode).get("devices") or [])
        if "stirPump" not in selected:
            return
        if self._stir_delay_pending:
            self._stir_delay_pending = False
            if self._stir_delay_ms > 0:
                self._stir_delay_due_ms = now_ms + self._stir_delay_ms
                self._log("自动模式[%s]：搅拌电机延迟 %s 后启动"
                          % (self._mode_name(),
                             proto.cycle_duration_display_text(
                                 self._stir_delay_ms)))
                return
        if not self._stir_run_started_ms:
            self._stir_run_started_ms = now_ms

    def _step_stir_schedule(self, now_ms):
        """运行相每拍驱动搅拌的**延迟启动**与**启动时长**。

        [延迟启动] 到期 → 真正下发 START（成功才起算启动时长）。
        [启动时长] 从真正启动时刻起算，到点关闭；不启用（0）→ 一直跑
        到模式切换。模式没勾 stirPump → 两个都不生效（时限在
        `_begin_mode_phase` 已按前提归 0）。
        [为什么先于 _cycle_tick] 排程只动搅拌一台设备，与换相闸无关；
        顺序只影响同拍日志可读性。
        """
        if self._stir_delay_due_ms and now_ms >= self._stir_delay_due_ms:
            self._stir_delay_due_ms = 0
            self._stir_delayed_start()
        if (self._stir_run_started_ms and self._stir_run_limit_ms > 0
                and now_ms - self._stir_run_started_ms
                >= self._stir_run_limit_ms):
            self._stir_run_started_ms = 0
            self._stir_stop_by_schedule()

    def _stir_delayed_start(self):
        """延迟到期 → 真正启动搅拌（成功才起算启动时长；失败记日志）。

        [失败不重试] 单次下发 + 日志留痕（延迟启动失败不影响其它设备
        继续跑；重试策略现场有需要再加）。cfg 用 `_mode_cfg_for` 的
        重建表（转速/方向/加速键形），**不要**把原始实例直接传
        `_start_stir`（snake_case 键形对不上）。
        """
        cfg_mode = self._mode_cfg_for(self.mode) or {}
        vfd = self.ctx.vfd_snapshot()
        if vfd is None:
            self._log("自动模式[%s]：搅拌电机延迟到期启动失败 —— 变频器未装配"
                      % self._mode_name())
            return

        async def _go():
            try:
                ok, err = await self._start_stir(vfd, cfg_mode)
            except Exception as exc:                # noqa: BLE001
                ok, err = False, str(exc)
            if ok:
                self._stir_run_started_ms = self.ctx.now_ms()
                self._log("自动模式[%s]：搅拌电机延迟到期 → 已启动"
                          % self._mode_name())
            else:
                self._log("自动模式[%s]：搅拌电机延迟到期启动失败：%s"
                          % (self._mode_name(), err or "未知"))
        self._spawn_stir_task(_go(), "延迟启动搅拌")

    def _stir_stop_by_schedule(self):
        """启动时长到期 → 关闭搅拌（时长从真正启动时刻起算）。"""
        limit_text = proto.cycle_duration_display_text(self._stir_run_limit_ms)

        async def _go():
            vfd = self.ctx.vfd_snapshot()
            if vfd is None:
                return
            try:
                ok, err = await self._stop_stir(vfd)
            except Exception as exc:                # noqa: BLE001
                ok, err = False, str(exc)
            if ok:
                self._log("自动模式[%s]：搅拌电机运行 %s 到期 → 已停止"
                          % (self._mode_name(), limit_text))
            else:
                self._log("自动模式[%s]：搅拌电机运行时长到期停止失败：%s"
                          % (self._mode_name(), err or "未知"))
        self._spawn_stir_task(_go(), "运行时长到期停搅拌")

    @staticmethod
    def _spawn_stir_task(coro, what):
        """投递搅拌排程的异步动作（**运行中 loop 守卫**，与
        `_apply_switch_policies` 同款）：没有运行中的 loop（同步夹具/
        诊断直调）→ 不投递只记日志，不炸 tick。"""
        try:
            loop = asyncio.get_running_loop()
        except RuntimeError:
            loop = None
        if loop is not None and not loop.is_closed():
            asyncio.ensure_future(coro)
        else:
            coro.close()

    async def _start_stir(self, vfd, cfg_mode):
        """启动搅拌泵：按配置给定转速（rpm）与方向。返回 (ok, err)。

        [2026-11-25 逐模式加速度] 本模式配了 `stirAccelRpmS`（rpm/s）且
        该泵**当前是停的** → 先把「额定转速/加速度」换算成变频器满量程
        加速时间（0xF011，0.1s 定点）写下去，再发 START → 实际从 0 加到
        设定转速约 `stirRpm / stirAccelRpmS` 秒。0 = 跟随变频器当前值。
        [运行中不写] 换相策略 carry/direct 可能让泵保持运行；真机参数
        可能是 RunLocked，而且运行中改斜坡也不安全 → 只在停机启动时写。
        [写失败不阻断启动] 参数锁/总线偶发不该让整条自动序列停掉；记日志
        后按变频器原加速时间启动（行为仍正确，只是斜坡不是用户设的值）。
        """
        rpm = float(cfg_mode.get("stir_rpm", proto.AUTO_STIR_RPM_DEF))
        rev = bool(cfg_mode.get("stir_reverse"))
        # [最高转速 2026-11-25] 配置面已夹过，这里再兜一道（防御旧配置/
        # 运行期改上限的边角）。
        max_rpm = self.ctx.stir_max_rpm()
        if rpm > max_rpm:
            self._log("自动模式[%s]：搅拌转速 %.0f rpm 超过上限 %.0f，"
                      "按上限启动" % (self._mode_name(), rpm, max_rpm))
            rpm = max_rpm
        accel = float(cfg_mode.get(
            proto.AUTO_MODE_STIR_ACCEL_RPM_S,
            proto.AUTO_STIR_ACCEL_RPM_S_DEF) or 0.0)
        if accel > 0.0:
            try:
                running = bool(vfd.is_running())
            except Exception:                       # noqa: BLE001
                running = False
            setter = getattr(vfd, "set_accel_time_s", None)
            if not running and setter is not None:
                rated_rpm = float(getattr(vfd, "rated_rpm", 1440.0) or 1440.0)
                full_scale_s = rated_rpm / accel
                try:
                    ok, err = await setter(full_scale_s)
                except Exception as exc:            # noqa: BLE001
                    ok, err = False, str(exc)
                if not ok:
                    self._log(
                        "自动模式[%s]：写搅拌加速时间失败（加速度 %.0f "
                        "rpm/s → 满量程 %.2fs，%.1fs 到 %.0frpm）：%s；"
                        "按变频器原加速时间启动"
                        % (self._mode_name(), accel, full_scale_s,
                           rpm / accel, rpm, err))
        try:
            return await vfd.apply_control(proto.OP_START, rev,
                                           0.0, rpm)
        except Exception as exc:                    # noqa: BLE001
            return False, str(exc)

    async def _stop_stir(self, vfd):
        """停搅拌泵（变频器停机）。返回 (ok, err)。"""
        try:
            return await vfd.apply_control(proto.OP_STOP, False,
                                           0.0, 0.0, 0.0, 0)
        except Exception as exc:                    # noqa: BLE001
            return False, str(exc)

    async def _start_inlet_pump(self):
        """启动进水泵（1 台，index 0）。返回 (ok, err)。"""
        bank = self.ctx.pump_bank()
        if bank is None:
            return False, "进水泵未装配"
        try:
            return await bank.set_pump(0, True)
        except Exception as exc:                    # noqa: BLE001
            return False, str(exc)

    async def _start_dosing_stir_pump(self):
        """启动加药搅拌泵（PumpBank index 1，DO10，IO 直控无反馈）。

        [照 inletPump 先例 2026-12-07] 与 `_start_inlet_pump` 同一套路：
        命令即状态（泵没有反馈点，界面显示的是命令回显）。停止/急停/
        换相收尾**不在此处理**——`_stop_pumps()` 遍历全 bank，天然把本泵
        一并停掉（安全侧：宁可多停不停）。
        """
        bank = self.ctx.pump_bank()
        if bank is None:
            return False, "加药搅拌泵未装配"
        try:
            return await bank.set_pump(1, True)
        except Exception as exc:                    # noqa: BLE001
            return False, str(exc)

    async def _stop_dosing_stir_pump(self):
        """单停加药搅拌泵（只 index 1；泵相收尾的待停集合专用）。

        [为什么不用 _stop_pumps_agg] 收尾时同拍可能刚启动了选中的泵——
        全 bank 停会把刚启动的进水泵又关掉（自相矛盾）。这里只停自己。
        普通停止/急停路径照旧走 `_stop_pumps()` 全停（安全侧多停）。
        """
        bank = self.ctx.pump_bank()
        if bank is None:
            return True, ""
        try:
            return await bank.set_pump(1, False)
        except Exception as exc:                    # noqa: BLE001
            return False, str(exc)

    # ---- 中止 ----
    def _abort_mode(self, now_ms, kind, text):
        """模式序列异常收场：报警 + 锁存 + 停控制器（**不动设备**）。

        [为什么不全停] 阀相超时时阀可能停在任意中间位——这时乱发"关阀"
        命令是叠加一个未知动作；泵相还没启动（中止只发生在阀相/泵相下发）。
        用户口径就是「发出报警，并停止自动模式」：设备保持现状，等人工
        处理；报警锁存保证必须按复位才能再启动。
        """
        self._fault_latched = True
        self._running = False
        # [产量/清洗量累计 2026-12-01] 模式中止不走 stop() → 这里同样结算
        # 统计段（幂等）。
        self._stat_leave()
        # [累计运行时长结算 2026-11-12] 模式中止（阀超时等）同样结束
        # "正在运行"这一段。
        self._settle_run_time()
        # [粘性模式还原 2026-11-13·对齐 C] 中止的是组合模式 → self.mode 还原
        # 为 "auto"（复位后无 mode 再启动重进循环，与 C s_mode 口径一致）。
        was_cycle = (self._cycle_root == proto.AUTO_MODE_AUTO)
        self._clear_phase_state()
        if was_cycle and self.mode != proto.AUTO_MODE_AUTO:
            self.mode = proto.AUTO_MODE_AUTO
        self.phase = self.PHASE_IDLE
        self.raise_alarm(kind, text, now_ms)
        self._log(text + "（已停止自动模式，需复位后才能再启动）")
        self._sync_station()

    def _track_phase_task(self, task):
        """留住模式序列的异步任务引用（防 GC），完成自动摘除。"""
        self._phase_tasks.add(task)
        try:
            task.add_done_callback(self._phase_tasks.discard)
        except Exception:                           # noqa: BLE001
            pass

    def _mode_name(self):
        """当前模式的显示名（未知道 id 原样返回）。"""
        for mid, name in proto.AUTO_MODES:
            if mid == self.mode:
                return name
        return self.mode or "未选择"

    # ---- 诊断 ----
    def status(self):
        """当前状态（供日志/健康/测试查询）。"""
        st = self.ctx.button_station()
        snap = st.snapshot() if st is not None else None
        return {
            "running": self._running,
            "phase": self.phase,
            "mode": self.mode,
            "faultLatched": self._fault_latched,
            "estopLatched": self._estop_latched,
            # [暂停态 2026-11-19] 停止＝暂停 → 状态里带上"暂停中"的记忆
            # （模式/阶段/已用时长），诊断与测试都能看到。
            "paused": self._paused,
            "pauseRoot": self._pause_root,
            "pauseMode": self._pause_mode,
            "pauseElapsedMs": int(self._pause_elapsed_ms),
            "actions": self.ctx.action_count,
            "lastError": self.ctx.last_error,
            "pendingAlarms": self.pending_alarm_count(),
            "estopOk": self.ctx.estop_ok(),
            "buttonState": (None if st is None else st.state),
            "buttons": snap,
        }
