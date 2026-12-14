# -*- coding: utf-8 -*-
"""阀开度→流量自学习回归（2026-12-10）。

覆盖：纯函数（表清洗/排序去重截断/插值/滚动更新）、配置 load/save 往返、
以及 1 秒采集间隔下的闭环逐拍模拟（跃迁只跳一次、稳定样本滚动更新、
外推不跳、偏差回落允许再跳、样本数增长）。

    python -I tests/test_valve_learn.py
"""

import asyncio
import json
import os
import shutil
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.dirname(HERE))
for _s in (sys.stdout, sys.stderr):
    try:
        _s.reconfigure(encoding="utf-8", errors="replace")
    except (AttributeError, ValueError, OSError):
        pass

from hsfsrv import app as app_mod
from hsfsrv import auth
from hsfsrv import bson
from hsfsrv import config as cfgmod
from hsfsrv import proto
from hsfsrv import valves
from hsfsrv import xlink
from test_vfd_ops import Client

PASS = 0
FAIL = 0


def check(name, ok, detail=""):
    global PASS, FAIL
    if ok:
        PASS += 1
        print("  [PASS] %s %s" % (name, detail))
    else:
        FAIL += 1
        print("  [FAIL] %s %s" % (name, detail))


def section_pure():
    print("A. 纯函数（表清洗 / 插值 / 滚动更新）")
    t = proto.normalize_learn_table([[60, 6], [30, 3], [30, 3.5],
                                     [110, 9], [-5, 1], "bad", [50, -1]])
    check("A1 清洗：排序+同开度取后+坏类型丢弃+越界钳位",
          t == [(0.0, 1.0), (30.0, 3.5), (60.0, 6.0), (100.0, 9.0)],
          "%s" % (t,))
    check("A2 插值 3→30 / 6→60 / 4.5→45",
          abs(proto.predict_open([[30, 3], [60, 6]], 4.5) - 45) < 1e-6
          and abs(proto.predict_open([[30, 3], [60, 6]], 3.0) - 30) < 1e-6)
    check("A3 外推不猜（流量超范围 ⇒ -1）",
          proto.predict_open([[30, 3], [60, 6]], 20) == -1
          and proto.predict_open([[30, 3]], 4) == -1)
    u = proto.learn_update([[30, 3.0], [60, 6.0]], 30, 4.0)
    check("A4 同开度滚动更新（0.7旧+0.3新）",
          abs(u[0][1] - 3.3) < 1e-6, "%s" % (u,))
    u2 = proto.learn_update([[30, 3], [60, 6]], 50, 5)
    check("A5 新开度插入表", len(u2) == 3 and u2[1][0] == 50, "%s" % (u2,))
    big = [[i, i / 10.0] for i in range(0, 101, 2)]
    tbig = proto.normalize_learn_table(big)
    check("A6 样本上限截断 ≤ MAX_SAMPLES",
          len(tbig) <= proto.AUTO_LEARN_MAX_SAMPLES,
          "%d" % len(tbig))


def section_config():
    print("B. 配置 load / save 往返 + 坏值清洗")
    base = tempfile.mkdtemp(prefix="hsf_learn_cfg_")
    try:
        cfg = cfgmod.Config()
        cfg.resolve_paths(base)
        cfg.config_path = os.path.join(base, "cfg", "x.json")
        cfg.users_path = os.path.join(base, "cfg", "u.json")
        os.makedirs(os.path.join(base, "cfg"), exist_ok=True)
        check("B1 缺省 jumpFlow 逐阀（进水 1.0 m³/h / 加药 0.3 L/min）",
              cfg.valve_learn["jumpFlow"] == proto.AUTO_LEARN_JUMP_FLOW_DEF)
        cfg.valve_learn = {
            "jumpFlow": {"inletValve": 2.5, "dosingValve": 0.8},
            "tables": {"inletValve": [[30, 3], [60, 6]],
                       "dosingValve": [[10, 1], [20, 2]]},
        }
        check("B2 save 成功", cfg.save() is True)
        with open(cfg.config_path, encoding="utf-8") as fh:
            doc = json.load(fh)
        ld = doc["auto"][proto.AUTO_LEARN_KEY]
        check("B3 落盘含逐阀 jumpFlow+两表",
              ld["jumpFlow"] == {"inletValve": 2.5, "dosingValve": 0.8}
              and len(ld["tables"]["inletValve"]) == 2
              and len(ld["tables"]["dosingValve"]) == 2)
        cfg2 = cfgmod.Config()
        cfg2.resolve_paths(base)
        cfg2.config_path = cfg.config_path
        cfg2.users_path = cfg.users_path
        check("B4 load 成功", cfg2.load() is True)
        exp = cfg.valve_learn
        got = cfg2.valve_learn
        same = (got["jumpFlow"] == exp["jumpFlow"] and all(
            [tuple(map(float, r)) for r in got["tables"][d]]
            == [tuple(r) for r in exp["tables"][d]]
            for d in exp["tables"]))
        check("B5 load 往返逐值一致（元组/列表无关）", same,
              "%s" % (got,))
        # [逐阀 2026-12-10] 旧单值配置：两台广播（向后兼容）。
        with open(cfg.config_path, "w", encoding="utf-8") as fh:
            json.dump({"auto": {proto.AUTO_LEARN_KEY: {
                "jumpFlow": 3.0}}}, fh)
        cfg_old = cfgmod.Config()
        cfg_old.resolve_paths(base)
        cfg_old.config_path = cfg.config_path
        cfg_old.users_path = cfg.users_path
        cfg_old.load()
        check("B5b 旧单值 jumpFlow=3.0 ⇒ 两台都是 3.0（向后兼容）",
              cfg_old.valve_learn["jumpFlow"]
              == {"inletValve": 3.0, "dosingValve": 3.0},
              "%s" % (cfg_old.valve_learn["jumpFlow"],))
        # 坏值：jumpFlow 越界忽略保留缺省；openPct 越界**钳位**保留
        # （normalize 设计行为）；flow<0 丢弃；坏类型表回空。
        with open(cfg.config_path, "w", encoding="utf-8") as fh:
            json.dump({"auto": {proto.AUTO_LEARN_KEY: {
                "jumpFlow": {"inletValve": 999, "dosingValve": "x"},
                "tables": {"inletValve": [[30, 3], "bad", [200, 1]],
                           "dosingValve": "no"}}}}, fh)
        cfg3 = cfgmod.Config()
        cfg3.resolve_paths(base)
        cfg3.config_path = cfg.config_path
        cfg3.users_path = cfg.users_path
        cfg3.load()
        t3 = cfg3.valve_learn["tables"]
        check("B6 坏 jumpFlow 逐阀忽略、openPct 越界钳位、坏表回空",
              cfg3.valve_learn["jumpFlow"] == proto.AUTO_LEARN_JUMP_FLOW_DEF
              and t3["inletValve"] == [(30.0, 3.0), (100.0, 1.0)]
              and t3["dosingValve"] == [],
              "%s" % (cfg3.valve_learn,))
    finally:
        shutil.rmtree(base, ignore_errors=True)


def section_e2e():
    """端到端：1s 采集间隔下的真实 App + 闭环逐拍模拟（跃迁/学习）。"""
    print("C. 端到端（1s 间隔 / 闭环逐拍 / 学习表更新）")
    base = tempfile.mkdtemp(prefix="hsf_learn_e2e_")
    port = 6360

    async def scenario(ctl, ctx, checks):
        rid = "inletValve"
        ctl.mode = "produce"
        cfgv = {proto.AUTO_VC_MODE: proto.AUTO_VC_MODE_FLOW,
                proto.AUTO_VC_FLOW_SET: 8.0}
        orig_cfg_for = ctl._valve_control_for
        ctl._valve_control_for = lambda cm, mode, r: (
            cfgv if r == rid else orig_cfg_for(cm, mode, r))
        orig_flow = ctx.flow_instant
        measured = [3.0]
        ctx.flow_instant = lambda: measured[0]
        orig_selected = ctl._reg_selected
        ctl._reg_selected = lambda: {rid, "dosingValve"}
        orig_pid = ctl._reg_pid_target
        ctl._reg_pid_target = lambda r, c, m, t: 10.0  # PID 恒给小值
        sent = []

        async def fake_set(r, pct):
            sent.append((r, pct))
            ctl._reg_last[r] = pct
            return True, ""

        ctx.set_regulator = fake_set
        ctx.throttle = lambda key, ms, now: True   # 日志/落盘节流放行
        t0 = 100000

        async def tick(t):
            ctl._reg_next_ms = 0
            ctl._step_regulators(t)
            for _ in range(3):
                await asyncio.sleep(0)   # ensure_future 下发任务落地

        await tick(t0)
        check("C1 偏差>阈值 ⇒ 跃迁到预测开度 80%（非PID 10）",
              any(r == rid and abs(p - 80.0) < 0.1 for r, p in sent), "sent=%s" % sent)
        await tick(t0 + 1000)
        check("C2 同设定不重复跳（PID+限速 80→60）",
              any(r == rid and abs(p - 60.0) < 0.1 for r, p in sent),
              "sent=%s" % sent)
        measured[0] = 7.8
        await tick(t0 + 2000)
        # 偏差回落清标记 ⇒ 走 PID（目标 10），但**每拍 20% 限速**是既有
        # 安全行为（60→40→20→10 渐进），不算跃迁被破坏。
        check("C3 偏差回落清标记（走PID+限速 60→40）",
              any(r == rid and abs(p - 40.0) < 0.1 for r, p in sent),
              "sent=%s" % sent)
        await tick(t0 + 2100)
        await tick(t0 + 2200)
        check("C3b 限速渐进收敛到 PID 目标 10",
              any(r == rid and abs(p - 10.0) < 0.1 for r, p in sent),
              "sent=%s" % sent)
        cfgv[proto.AUTO_VC_FLOW_SET] = 50.0
        measured[0] = 3.0
        n_before = len(sent)
        await tick(t0 + 3000)
        await tick(t0 + 3100)
        # [外推保护] flowSet=50 远超表覆盖（max 8）⇒ predict=-1 不跳。
        # 此时 PID 已收敛（死区不发），断言：没有 >12 的**新下发**
        #（若错误外推会直接跳 100% 开度）。
        bad = [p for r, p in sent[n_before:] if r == rid and p > 12]
        check("C4 表不覆盖 flowSet ⇒ 不跳（无 >12 的新下发）",
              not bad, "新增下发=%s" % (sent[n_before:],))
        cfgv[proto.AUTO_VC_FLOW_SET] = 8.0
        measured[0] = 8.0
        ctl._learn_jumped.clear()
        table0 = list(ctx.valve_learn()["tables"]["inletValve"])
        for i in range(4):
            await tick(t0 + 5000 + i * 1000)
        table1 = ctx.valve_learn()["tables"]["inletValve"]
        check("C5 稳定 3 拍后样本表滚动更新（不学死）",
              table1 != table0,
              "before_tail=%s after_tail=%s" % (table0[-1:], table1[-1:]))
        ctl._valve_control_for = orig_cfg_for
        ctx.flow_instant = orig_flow
        ctl._reg_selected = orig_selected
        ctl._reg_pid_target = orig_pid

    async def run():
        cfg = cfgmod.Config()
        cfg.resolve_paths(base)
        cfg.config_path = os.path.join(base, "cfg", "x.json")
        cfg.users_path = os.path.join(base, "cfg", "u.json")
        os.makedirs(os.path.join(base, "cfg"), exist_ok=True)
        cfg.port = port
        cfg.sim_enabled = True
        cfg.storage.enabled = False
        cfg.valve_learn = {
            "jumpFlow": {"inletValve": 1.0, "dosingValve": 0.5},
            "tables": {
                "inletValve": [[30.0, 3.0], [45.0, 4.5], [60.0, 6.0],
                               [80.0, 8.0]],
                "dosingValve": [[20.0, 1.0], [40.0, 2.0]],
            },
        }
        users = auth.UserStore(cfg.users_path)
        users.create_defaults()
        business = app_mod.App(cfg, log=lambda m: None)
        business.build_devices()
        server = xlink.Server(cfg.port, users, log=lambda m: None,
                              require_auth=True)
        business.attach(server)
        await server.start()
        await business.start_polling()
        checks = []
        await scenario(business.auto_controller,
                       business.auto_controller.ctx, checks)
        for name, ok, detail in checks:
            check(name, ok, detail)
        doc = business._config_auto_doc()
        check("C6 GET auto 含 valveLearn（逐阀 jumpFlow+两表）",
              proto.AUTO_LEARN_KEY in doc
              and doc[proto.AUTO_LEARN_KEY]["jumpFlow"]
              == {"inletValve": 1.0, "dosingValve": 0.5}
              and len(doc[proto.AUTO_LEARN_KEY]["tables"]
                      ["inletValve"]) >= 3)
        await business.stop_polling()
        await server.stop()

    asyncio.run(run())


def section_set():
    """D. 0x0117 SET 通路：只发 jumpFlow 不冲表 / 坏值 fail-closed。"""
    print("D. SET 通路（远端设阈值）")
    base = tempfile.mkdtemp(prefix="hsf_learn_set_")
    try:
        asyncio.run(_case_set(base))
    finally:
        shutil.rmtree(base, ignore_errors=True)


async def _case_set(base):
    import threading
    cfg = cfgmod.Config()
    cfg.resolve_paths(base)
    os.makedirs(os.path.join(base, "cfg"), exist_ok=True)
    cfg.port = 6361
    cfg.sim_enabled = True
    cfg.storage.enabled = False
    cfg.valve_learn = {"jumpFlow": {"inletValve": 1.0, "dosingValve": 0.3},
                       "tables": {"inletValve": [[30.0, 3.0], [60.0, 6.0]],
                                  "dosingValve": [[20.0, 1.0]]}}
    users = auth.UserStore(cfg.users_path)
    users.create_defaults()
    business = app_mod.App(cfg, log=lambda m: None)
    business.build_devices()
    server = xlink.Server(cfg.port, users, log=lambda m: None,
                          require_auth=True)
    business.attach(server)
    await server.start()
    errors = []

    # [阻塞客户端必须另起线程] request() 同步等回包；放在事件循环线程里跑
    # 会把服务端协程饿死（连登录都回不来，D1 红过一次）。
    def scenario():
      try:
        c = Client("127.0.0.1", server.port)
        c.hello()
        ok, _role = c.login("root", "root")
        check("D1 root 登录", ok)
        # [核心] 客户端只发 jumpFlow ⇒ 服务端**保留原表**（表是服务端产物，
        # 客户端回写会把刚学到的样本冲掉）。
        # [逐阀 2026-12-10] 只改进水阀，加药阀必须保持原值不动。
        r = c.request(proto.CMD_CONFIG_SET, bson.encode({
            "section": proto.CFG_SECTION_AUTO,
            proto.AUTO_LEARN_KEY: {"jumpFlow": {"inletValve": 2.5}}}))
        got = (r[1].get(proto.CFG_SECTION_AUTO) or {}).get(
            proto.AUTO_LEARN_KEY) if r else None
        check("D2 只发 jumpFlow.inletValve ⇒ 受理，进水 2.5 / 加药保持 0.3",
              r and r[1].get("ok") is True and got
              and abs(got["jumpFlow"]["inletValve"] - 2.5) < 1e-9
              and abs(got["jumpFlow"]["dosingValve"] - 0.3) < 1e-9,
              "%s" % ((got or {}).get("jumpFlow"),))
        check("D3 缺 tables ⇒ 原表不被冲掉（两表样本数不变）",
              got and len(got["tables"]["inletValve"]) == 2
              and len(got["tables"]["dosingValve"]) == 1
              and [tuple(r) for r in
                   cfg.valve_learn["tables"]["inletValve"]]
              == [(30.0, 3.0), (60.0, 6.0)],
              "%s" % (cfg.valve_learn["tables"],))
        check("D4 逐阀阈值落盘（重读进水 2.5 / 加药 0.3）",
              _reread_jump(base) == {"inletValve": 2.5,
                                     "dosingValve": 0.3},
              "%s" % (_reread_jump(base),))
        # [逐阀 2026-12-10] 两台独立设：加药改 1.2，进水不受影响。
        r = c.request(proto.CMD_CONFIG_SET, bson.encode({
            "section": proto.CFG_SECTION_AUTO,
            proto.AUTO_LEARN_KEY: {"jumpFlow": {"dosingValve": 1.2}}}))
        got = (r[1].get(proto.CFG_SECTION_AUTO) or {}).get(
            proto.AUTO_LEARN_KEY) if r else None
        check("D4b 两台独立：只改加药 1.2 ⇒ 进水仍 2.5",
              r and r[1].get("ok") is True and got
              and abs(got["jumpFlow"]["inletValve"] - 2.5) < 1e-9
              and abs(got["jumpFlow"]["dosingValve"] - 1.2) < 1e-9,
              "%s" % ((got or {}).get("jumpFlow"),))
        # 越界 / 非数字 ⇒ fail-closed（不静默回落缺省）。
        r = c.request(proto.CMD_CONFIG_SET, bson.encode({
            "section": proto.CFG_SECTION_AUTO,
            proto.AUTO_LEARN_KEY: {"jumpFlow": {"inletValve": 999}}}))
        check("D5 越界 999 ⇒ 拒绝（ok=false）且阈值不变",
              r and r[1].get("ok") is False
              and abs(cfg.valve_learn["jumpFlow"]["inletValve"] - 2.5) < 1e-9,
              "%s" % (r[1] if r else None,))
        r = c.request(proto.CMD_CONFIG_SET, bson.encode({
            "section": proto.CFG_SECTION_AUTO,
            proto.AUTO_LEARN_KEY: {"jumpFlow": {"inletValve": "abc"}}}))
        check("D6 非数字 ⇒ 拒绝（ok=false）",
              r and r[1].get("ok") is False, "%s" % (r[1] if r else None,))
        # 未知阀名 ⇒ fail-closed（防拼错键悄悄不生效）。
        r = c.request(proto.CMD_CONFIG_SET, bson.encode({
            "section": proto.CFG_SECTION_AUTO,
            proto.AUTO_LEARN_KEY: {"jumpFlow": {"bogusValve": 1.0}}}))
        check("D6b 未知调节阀键 ⇒ 拒绝（fail-closed）",
              r and r[1].get("ok") is False, "%s" % (r[1] if r else None,))
        # [向后兼容] 老客户端的标量形状照收 ⇒ 两台广播。
        r = c.request(proto.CMD_CONFIG_SET, bson.encode({
            "section": proto.CFG_SECTION_AUTO,
            proto.AUTO_LEARN_KEY: {"jumpFlow": 4.0}}))
        got = (r[1].get(proto.CFG_SECTION_AUTO) or {}).get(
            proto.AUTO_LEARN_KEY) if r else None
        check("D6c 旧单值 jumpFlow=4.0 ⇒ 受理且两台都 4.0（兼容）",
              r and r[1].get("ok") is True and got
              and abs(got["jumpFlow"]["inletValve"] - 4.0) < 1e-9
              and abs(got["jumpFlow"]["dosingValve"] - 4.0) < 1e-9,
              "%s" % ((got or {}).get("jumpFlow"),))
        # 显式给 tables ⇒ 整表替换并清洗（客户端不该发，但协议面要能收）。
        r = c.request(proto.CMD_CONFIG_SET, bson.encode({
            "section": proto.CFG_SECTION_AUTO,
            proto.AUTO_LEARN_KEY: {"tables": {
                "inletValve": [[50, 5], [20, 2], [20, 2.2]]}}}))
        got = (r[1].get(proto.CFG_SECTION_AUTO) or {}).get(
            proto.AUTO_LEARN_KEY) if r else None
        check("D7 显式 tables ⇒ 整表替换 + 清洗（排序/同开度取后）",
              r and r[1].get("ok") is True and got
              and got["tables"]["inletValve"] == [[20.0, 2.2], [50.0, 5.0]]
              and len(got["tables"]["dosingValve"]) == 1,
              "%s" % ((got or {}).get("tables"),))
        c.close()
      except Exception as exc:                      # noqa: BLE001
        import traceback
        errors.append("%s\n%s" % (exc, traceback.format_exc()))

    thread = threading.Thread(target=scenario, name="learn-client")
    thread.start()
    try:
        while thread.is_alive():
            await asyncio.sleep(0.02)
    finally:
        thread.join()
        await server.stop()
    if errors:
        raise RuntimeError(errors[0])


def _reread_jump(base):
    c2 = cfgmod.Config()
    c2.resolve_paths(base)
    c2.load()
    return c2.valve_learn["jumpFlow"]

def main():
    print("=" * 70)
    print("  阀开度→流量自学习回归（含 1s 间隔端到端）")
    print("=" * 70)
    section_pure()
    section_config()
    section_e2e()
    section_set()
    print("\n汇总：PASS %d / FAIL %d" % (PASS, FAIL))
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
