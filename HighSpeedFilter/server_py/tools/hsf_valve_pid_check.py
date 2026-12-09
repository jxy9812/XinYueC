# -*- coding: utf-8 -*-
"""本机闭环验证：虚拟设备 + 注入"阀开度 → 流量"被控对象，看调节阀 PID 收敛。

[两种阀都支持]
    --device inlet （缺省）进水调节阀：闭环量 = 主流量计瞬时流量（m³/h）
    --device dosing        加药调节阀：闭环量 = 加药流量计瞬时值
    [稳瞬时流量 2026-12-07] 闭环稳的是**瞬时流量**，不再除面积换滤速——
    面积只服务滤速显示列（下表仍打印滤速，仅作参考，不进收敛判据）。
    [PID 全局化 2026-12-09] 闭环增益走 auto 节**全局 valvePid**（一份）——
    模式级 valveControl 只发工艺三键（mode/flowSet），kp/ki/kd 发模式级
    会被服务端宽松丢弃（静默失效，调参无效）。

[为什么需要这个脚本]
    服务端 `--sim` 的虚拟流量计是**恒定基准值**（3.6 m³/h ±2%），它不随
    阀门开度变化 —— 直接拿它测流量闭环，PID 只会一路把阀开到 100%，看不出
    "闭环是否真的在工作"。本脚本在**进程内**给虚拟总线补一条最简单的被控
    对象关系：

        流量计瞬时流量 = MAX_FLOW × 进水调节阀当前开度 / 100
        （--device dosing 时：加药流量计瞬时值 = MAX × 加药调节阀开度 / 100）

    于是"设定流量 → PID 调阀 → 流量变化 → 测量值回来"整条闭环在本机就能
    跑起来（只在测试工具里注入，**不改变产品 `--sim` 的行为**）。

[链路] 真 App + 真 XLink + 真协议客户端（与回归同一套）：
    1. 起临时程序根的 sim 服务端（虚拟 485：变频器/浊度/流量计/执行器/加药）；
    2. 注入被控对象 + 把执行器满行程缩到 2s（加快演示，不改产品缺省）；
    3. collect SET 过滤面积（仅滤速显示换算用：滤速 = 流量 ÷ 面积）；
    4. auto SET 产水模式：设备只选进水调节阀，流量闭环设定 = SETPOINT
       m³/h（瞬时流量）+ 全局 valvePid（--kp/--ki/--kd，缺省 5/1/0）；
    5. 切自动 + 启动，逐秒打印：相位/目标开度/实际开度/瞬时流量/滤速/误差；
    6. 连续 3 拍 |瞬时流量-设定| ≤ 0.3 m³/h ⇒ 判收敛；
    7. 停止 ⇒ 校验全停把调节阀关回 0%。

[怎么跑]
    python server_py/tools/hsf_valve_pid_check.py
    python server_py/tools/hsf_valve_pid_check.py --setpoint 6 --area 0.8 --seconds 60
退出码 0=闭环收敛且停止关回，1=失败（打印原因）。
"""

import argparse
import asyncio
import os
import shutil
import sys
import tempfile
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
SERVER_PY = os.path.dirname(HERE)
sys.path.insert(0, SERVER_PY)
sys.path.insert(0, os.path.join(SERVER_PY, "tests"))

for _stream in (sys.stdout, sys.stderr):
    try:
        _stream.reconfigure(encoding="utf-8", errors="replace")
    except (AttributeError, ValueError, OSError):
        pass

from hsfsrv import app as app_mod          # noqa: E402
from hsfsrv import auth as auth_mod        # noqa: E402
from hsfsrv import bson, config as cfgmod  # noqa: E402
from hsfsrv import proto, xlink            # noqa: E402
from test_vfd_ops import Client            # noqa: E402


class Plant(threading.Thread):
    """测试用被控对象：流量计读数 = MAX_FLOW × 执行器当前开度 / 100。"""

    def __init__(self, business, max_flow, device="inlet"):
        super().__init__(daemon=True)
        self.biz = business
        self.max_flow = float(max_flow)
        self.device = device
        self.stop_flag = threading.Event()
        self.linked = threading.Event()
        self.last_pct = 0.0

    def run(self):
        while not self.stop_flag.is_set():
            try:
                if self.device == "inlet":
                    sv = (self.biz.smart_valves or [None])[0]
                    fm = self.biz.flowmeter
                    if sv is not None and fm is not None:
                        sm = getattr(sv, "_master", None)
                        fmm = getattr(fm, "_master", None)
                        smodels = getattr(sm, "models", None)
                        fmodels = getattr(fmm, "models", None)
                        if smodels and fmodels:
                            smodel = smodels.get(sv.unit_id)
                            fmodel = fmodels.get(fm.unit_id)
                            if smodel is not None and fmodel is not None \
                                    and hasattr(fmodel, "base_flow"):
                                # 演示加速：执行器满行程 10s → 2s（只改模型）。
                                if getattr(smodel, "travel_ms", 10000) > 2000:
                                    smodel.travel_ms = 2000.0
                                pct = max(0.0, min(100.0, float(smodel.pos)))
                                self.last_pct = pct
                                fmodel.base_flow = self.max_flow * pct / 100.0
                                self.linked.set()
                else:
                    dv = self.biz.dosing_valve
                    df = self.biz.dosing_flow
                    if dv is not None and df is not None:
                        dm = getattr(dv, "_master", None)
                        fmm = getattr(df, "_master", None)
                        dmodels = getattr(dm, "models", None)
                        fmodels = getattr(fmm, "models", None)
                        if dmodels and fmodels:
                            dmodel = dmodels.get(dv.unit_id)
                            fmodel = fmodels.get(df.unit_id)
                            if dmodel is not None and fmodel is not None \
                                    and hasattr(fmodel, "base_instant"):
                                if getattr(dmodel, "travel_ms", 10000) > 2000:
                                    dmodel.travel_ms = 2000.0
                                pct = max(0.0, min(100.0, float(
                                    getattr(dmodel, "raw", 0)) / 90.0))
                                self.last_pct = pct
                                fmodel.base_instant = \
                                    self.max_flow * pct / 100.0
                                self.linked.set()
            except Exception:                       # noqa: BLE001
                pass
            time.sleep(0.05)


def _new_cfg(base):
    cfg = cfgmod.Config()
    cfg.resolve_paths(base)
    cfg.config_path = os.path.join(base, "cfg", "pid_check.json")
    cfg.users_path = os.path.join(base, "cfg", "hsf_users.json")
    os.makedirs(os.path.join(base, "cfg"), exist_ok=True)
    cfg.port = 0
    cfg.sim_enabled = True
    cfg.storage.enabled = False
    # 缺省智能执行器条目启用（临时程序根不受现场 cfg 影响）。
    for it in cfg.smart_valve_items:
        it["enabled"] = True
    cfg.smart_valves["enabled"] = True
    return cfg


async def _spin(base, log):
    cfg = _new_cfg(base)
    users = auth_mod.UserStore(cfg.users_path)
    users.create_defaults()
    business = app_mod.App(cfg, log=log)
    business.build_devices()
    server = xlink.Server(0, users, log=log, require_auth=True)
    business.attach(server)
    await server.start()
    await business.start_polling()
    return cfg, business, server


def _req(c, code, payload=None, wait=8.0):
    return c.request(code, bson.encode(payload) if payload is not None
                     else b"", wait=wait)


def main():
    ap = argparse.ArgumentParser(description="调节阀流量闭环本机验证")
    ap.add_argument("--device", choices=("inlet", "dosing"), default="inlet",
                    help="inlet=进水调节阀（瞬时流量闭环，m³/h）"
                         "/ dosing=加药调节阀")
    ap.add_argument("--setpoint", type=float, default=None,
                    help="设定值：inlet=瞬时流量 m³/h（缺省 5.0）；"
                         "dosing=加药流量（缺省 2.0）")
    ap.add_argument("--area", type=float, default=0.72,
                    help="过滤面积 m²（仅 inlet 的滤速显示换算用；缺省 0.72）")
    # [PID 全局化 2026-12-09] 调参入口走**全局 valvePid**——此前 kp/ki/kd
    # 塞在模式级 valveControl 里发，被服务端宽松丢弃 ⇒ 手改无任何效果。
    ap.add_argument("--kp", type=float, default=proto.AUTO_VC_KP_DEF,
                    help="全局 PID 比例增益（开度百分比/工程单位；缺省 %.1f）"
                         % proto.AUTO_VC_KP_DEF)
    ap.add_argument("--ki", type=float, default=proto.AUTO_VC_KI_DEF,
                    help="全局 PID 积分增益（缺省 %.1f）" % proto.AUTO_VC_KI_DEF)
    ap.add_argument("--kd", type=float, default=proto.AUTO_VC_KD_DEF,
                    help="全局 PID 微分增益（缺省 %.1f）" % proto.AUTO_VC_KD_DEF)
    ap.add_argument("--max-flow", type=float, default=None,
                    help="被控对象：阀 100%% 时的流量（inlet m³/h 缺省 6.0；"
                         "dosing 瞬时值缺省 10.0）")
    ap.add_argument("--seconds", type=int, default=60,
                    help="最长观察时间（秒，缺省 60）")
    ap.add_argument("--keep", action="store_true", help="保留临时程序根（排错用）")
    args = ap.parse_args()

    if args.device == "inlet" and args.area <= 0:
        print("过滤面积必须 > 0")
        return 2
    if args.setpoint is None:
        args.setpoint = 5.0 if args.device == "inlet" else 2.0
    if args.setpoint <= 0:
        print("设定值必须 > 0")
        return 2
    max_val = args.max_flow if args.max_flow is not None else \
        (6.0 if args.device == "inlet" else 10.0)
    base = tempfile.mkdtemp(prefix="hsf_pid_check_")
    log = []
    result = {"ok": False, "why": "未运行"}
    port_holder = [0]
    biz_holder = [None]

    def scenario():
        try:
            port = port_holder[0]
            deadline = time.time() + 20
            while time.time() < deadline:
                try:
                    c = Client("127.0.0.1", port)
                    break
                except OSError:
                    time.sleep(0.2)
            else:
                raise RuntimeError("服务端未起来")
            c.hello()
            ok, info = c.login("root", "root")
            if not ok:
                raise RuntimeError("登录失败：%s" % (info,))
            biz = biz_holder[0]
            print("服务端端口 %d，被控调节阀：%s（sim 虚拟设备）"
                  % (port, "进水调节阀" if args.device == "inlet"
                     else "加药调节阀"))
            if args.device == "inlet":
                _req(c, proto.CMD_CONFIG_SET, {
                    "section": "collect",
                    proto.CFGK_FILTER_AREA_M2: float(args.area)})
                dev_id = "inletValve"
            else:
                dev_id = "dosingValve"
            # [PID 全局化 2026-12-09] 增益发 auto 节**全局 valvePid**
            # （一份）；模式级 valveControl 只发工艺三键。回显必须与载荷
            # 一致（防"发了但被丢弃"假绿——正是本轮修掉的旧形状）。
            r = _req(c, proto.CMD_CONFIG_SET, {
                "section": "auto",
                proto.AUTO_PID_KEY: {dev_id: {
                    proto.AUTO_VC_KP: float(args.kp),
                    proto.AUTO_VC_KI: float(args.ki),
                    proto.AUTO_VC_KD: float(args.kd)}},
                "modes": {"produce": {
                    "devices": [dev_id],
                    proto.AUTO_VC_KEY: {dev_id: {
                        "mode": "flow",
                        "flowSet": float(args.setpoint)}}}},
            })
            _pid_echo = ((((r[1] or {}).get("auto") or {})
                          .get(proto.AUTO_PID_KEY) or {}).get(dev_id) or {})
            if not _pid_echo or \
                    abs(float(_pid_echo.get(proto.AUTO_VC_KP, -1.0))
                        - float(args.kp)) > 1e-6 or \
                    abs(float(_pid_echo.get(proto.AUTO_VC_KI, -1.0))
                        - float(args.ki)) > 1e-6 or \
                    abs(float(_pid_echo.get(proto.AUTO_VC_KD, -1.0))
                        - float(args.kd)) > 1e-6:
                raise RuntimeError("全局 valvePid 回显异常：%r" % (_pid_echo,))
            print("全局 PID：kp=%.2f ki=%.2f kd=%.2f（valvePid.%s，服务端已确认）"
                  % (args.kp, args.ki, args.kd, dev_id))
            if not (r and r[1].get("ok") is True):
                raise RuntimeError("自动配置被拒：%r" % (
                    r[1].get("err") if r else None,))
            _req(c, proto.CMD_RUN_MODE, {"mode": 1})
            r = _req(c, proto.CMD_AUTO_CONTROL,
                     {"on": True, proto.KEY_AUTO_MODE: "produce"})
            if not (r and r[1].get("ok") is True):
                raise RuntimeError("启动被拒：%r" % (
                    r[1].get("err") if r else None,))

            if args.device == "inlet":
                print("\n%4s %-8s %8s %8s %10s %9s %7s"
                      % ("t/s", "phase", "目标%", "实际%", "流量m³/h",
                         "滤速m/h", "误差"))
                # [稳瞬时流量] 收敛量 = 瞬时流量；滤速列只作显示。
                unit_lbl = "流量"
            else:
                print("\n%4s %-8s %8s %8s %10s %9s %7s"
                      % ("t/s", "phase", "目标%", "实际%", "加药流量",
                         "测量值", "误差"))
                unit_lbl = "加药流量"
            print("-" * 66)
            t0 = time.time()
            stable = 0
            last = None
            converged = False
            closed_ok = False
            # [稳瞬时流量 2026-12-07] inlet 容差 0.3 按 m³/h（瞬时流量
            # 口径；旧口径按滤速 m/h —— 面积换算已退出闭环判据）。
            tol = 0.3 if args.device == "inlet" else \
                max(0.05, abs(args.setpoint) * 0.1)
            while time.time() - t0 < args.seconds:
                st = _req(c, proto.CMD_RUN_MODE, None, wait=6.0)
                phase = ((st[1] or {}).get(proto.KEY_AUTO_PHASE) or "") \
                    if st else ""
                if args.device == "inlet":
                    sv = (biz.smart_valves or [None])[0]
                    fm = biz.flowmeter
                    sm = getattr(sv, "_master", None) if sv else None
                    smodels = getattr(sm, "models", None) or {}
                    smodel = smodels.get(sv.unit_id) if sv else None
                    target = float(getattr(sv, "_cmd_target", 0.0) or 0.0) \
                        if sv else 0.0
                    actual = float(getattr(smodel, "pos", 0.0)) \
                        if smodel else 0.0
                    flow = float(getattr(fm, "flow", 0.0) or 0.0) \
                        if fm else 0.0
                    # [稳瞬时流量 2026-12-07] 闭环量 = 瞬时流量（m³/h 原值）；
                    # 滤速（÷面积）只进显示列，不再当收敛判据。
                    measured = flow
                    velocity = flow / args.area
                else:
                    dv = biz.dosing_valve
                    df = biz.dosing_flow
                    dm = getattr(dv, "_master", None) if dv else None
                    dmodels = getattr(dm, "models", None) or {}
                    dmodel = dmodels.get(dv.unit_id) if dv else None
                    target = float(getattr(dv, "_cmd_target", 0.0) or 0.0) \
                        if dv else 0.0
                    actual = float(getattr(dmodel, "raw", 0)) / 90.0 \
                        if dmodel else 0.0
                    flow = float(getattr(df, "instant", 0.0) or 0.0) \
                        if df else 0.0
                    measured = flow
                err = args.setpoint - measured
                last = (target, actual, flow, measured, err)
                _disp2 = velocity if args.device == "inlet" else measured
                print("%4.1f %-8s %8.1f %8.1f %10.3f %9.2f %+7.2f"
                      % (time.time() - t0, phase or "?", target, actual,
                         flow, _disp2, err))
                if phase == "running" and abs(err) <= tol:
                    stable += 1
                    if stable >= 3:
                        converged = True
                        print("\n✓ 闭环收敛：%s %.2f（设定 %.2f，"
                              "阀开度 %.1f%%）"
                              % (unit_lbl, measured, args.setpoint, actual))
                        break
                else:
                    stable = 0
                time.sleep(1.0)
            # 停止 ⇒ 全停（缺省 resetValvesOnStop=True）⇒ 调节阀关回 0%
            _req(c, proto.CMD_AUTO_CONTROL, {"on": False})
            deadline = time.time() + 8
            while time.time() < deadline:
                if args.device == "inlet":
                    sv = (biz.smart_valves or [None])[0]
                    tgt = float(getattr(sv, "_cmd_target", 9.0) or 0.0) \
                        if sv else 9.0
                else:
                    dv = biz.dosing_valve
                    tgt = float(getattr(dv, "_cmd_target", 9.0) or 0.0) \
                        if dv else 9.0
                if tgt == 0.0:
                    closed_ok = True
                    break
                time.sleep(0.2)
            if converged and closed_ok:
                result["ok"] = True
                result["why"] = "收敛且停止关回 0%"
            elif not converged:
                result["why"] = "未收敛（末次 %r）" % (last,)
            else:
                result["why"] = "收敛但停止后未关回 0%"
        except Exception as exc:                    # noqa: BLE001
            result["why"] = "%s: %s" % (type(exc).__name__, exc)

    async def runner():
        cfg, business, server = await _spin(base, log.append)
        biz_holder[0] = business
        port_holder[0] = server.port
        plant = Plant(business, max_val, args.device)
        plant.start()
        # 等设备首次 poll 建好虚拟主站（最多 10s）
        deadline = time.time() + 10
        while time.time() < deadline and not plant.linked.is_set():
            await asyncio.sleep(0.1)
        if not plant.linked.is_set():
            result["why"] = "虚拟主站未建立（设备未开始轮询）"
        else:
            t = threading.Thread(target=scenario, daemon=True)
            t.start()
            while t.is_alive():
                await asyncio.sleep(0.1)
        plant.stop_flag.set()
        await server.stop()

    try:
        asyncio.run(runner())
    except Exception as exc:                        # noqa: BLE001
        result["why"] = "%s: %s" % (type(exc).__name__, exc)
    if not args.keep:
        shutil.rmtree(base, ignore_errors=True)
    else:
        print("临时程序根保留：%s" % base)
    print("\n结果：%s —— %s" % ("PASS" if result["ok"] else "FAIL",
                               result["why"]))
    return 0 if result["ok"] else 1


if __name__ == "__main__":
    sys.exit(main())
