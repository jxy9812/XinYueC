# -*- coding: utf-8 -*-
"""产水量/清洗量统计 —— 本机严格功能测试（真实全栈 sim + 真协议 + 真 SQLite）。

    python -I tests/test_stats_e2e.py

[测什么]（2026-12-01 用户「在本机做严格的详细功能测试」）
  FE0 真实 sim 服务端起来了（虚拟设备 + 真 XLink + 落盘开、采样 1s）。
  FE1 切自动 → 启动产水模式跑到运行相 ⇒ 产水量随流量计正累计增长
      （venv：sim 流量 3.6 m³/h ≈ 0.001 m³/s，8s ≈ 0.008 m³）。
  FE2 停止 ⇒ 产水量定格；清洗量此时不变（没跑清洗模式）。
  FE3 启动反洗模式（默认归属 clean）⇒ 清洗量增长、产水量不再涨。
  FE4 停 ⇒ 等一拍历史行 ⇒ 库里最新一行 produce_total/clean_total
      与服务端内存累计一致（误差 ≤0.02）。
  FE5 遥测帧带 produceTotal/cleanTotal（encode_flowmeter 产物解码）。
  FE6 重启服务端（同库）⇒ 启动恢复：两值与重启前一致（误差 ≤0.02）。
  FE7 复位不清长期累计（reset() 后 stat_totals 不变）。
"""

import asyncio
import math
import os
import shutil
import sqlite3
import sys
import tempfile
import threading
import time

sys.stdout.reconfigure(encoding="utf-8", errors="replace")
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from hsfsrv import auth as auth_mod      # noqa: E402
from hsfsrv import bson                  # noqa: E402
from hsfsrv import config as cfgmod      # noqa: E402
from hsfsrv import proto                 # noqa: E402
from hsfsrv import xlink                 # noqa: E402
from hsfsrv import app as app_mod        # noqa: E402
from test_vfd_ops import Client          # noqa: E402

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


async def _spin(basedir, log, sample_ms=1000):
    """起真实全栈 sim（落盘开、历史采样 sample_ms）。"""
    cfg = cfgmod.Config()
    cfg.resolve_paths(basedir)
    cfg.config_path = os.path.join(basedir, "cfg", "x.json")
    cfg.users_path = os.path.join(basedir, "cfg", "hsf_users.json")
    os.makedirs(os.path.join(basedir, "cfg"), exist_ok=True)
    cfg.port = 0
    cfg.sim_enabled = True
    cfg.sim_valve_move_ms = 250
    cfg.valve_move_timeout_ms = 800
    cfg.button_debounce_ms = 1
    cfg.storage.enabled = True
    cfg.storage.sample_ms = sample_ms
    cfg.storage.path = os.path.join(basedir, "hsf_data.db")
    users = auth_mod.UserStore(cfg.users_path)
    users.create_defaults()
    business = app_mod.App(cfg, log=log.append)
    business.build_devices()
    server = xlink.Server(cfg.port, users, log=log.append, require_auth=True)
    business.attach(server)
    await server.start()
    await business.start_polling()
    await business.start_storage()
    # 急停回路初始通（常闭未按下）
    master = business.digital[0]._master
    model = getattr(master, "model", None)
    if model is not None:
        model.set_estop(True)
    await asyncio.sleep(0.3)
    return cfg, business, server


def _totals(business):
    ctl = business.auto_controller
    return ctl.stat_totals()


def _db_latest_totals(db_path):
    conn = sqlite3.connect(db_path)
    try:
        row = conn.execute(
            "SELECT produce_total, clean_total FROM history "
            "ORDER BY ts DESC, rowid DESC LIMIT 1").fetchone()
    finally:
        conn.close()
    if not row:
        return None
    return (float(row[0] or 0.0), float(row[1] or 0.0))


def _scenario(business, server, results):
    def step(msg):
        print("  · %s" % msg)

    c = Client("127.0.0.1", server.port)
    c.hello()
    ok, _role = c.login("root", "root")
    check("FE0a 客户端登录 root/root", ok, "")
    if not ok:
        return

    def q():
        r = c.request(proto.CMD_RUN_MODE, b"")
        return r[1] if r else {}

    def start(mode, timeout=20.0):
        r = c.request(proto.CMD_AUTO_CONTROL,
                      bson.encode({"on": True, proto.KEY_AUTO_MODE: mode}))
        if not (r and r[1].get("ok")):
            return r[1] if r else {}
        t0 = time.time()
        while time.time() - t0 < timeout:
            st = q()
            if (st.get(proto.KEY_AUTO_RUNNING)
                    and st.get(proto.KEY_AUTO_PHASE) == "running"):
                return st
            time.sleep(0.2)
        return q()

    def stop():
        r = c.request(proto.CMD_AUTO_CONTROL, bson.encode({"on": False}))
        return r[1] if r else {}

    def sleep_keepalive(secs):
        """等待期间周期性发查询保活（裸 socket 无心跳，静默 6s 服务端断链）。"""
        t_end = time.time() + secs
        while time.time() < t_end:
            time.sleep(1.0)
            q()

    # 切自动（清手动闸）
    r = c.request(proto.CMD_RUN_MODE, bson.encode({"mode": 1}))
    check("FE0b 切自动模式", bool(r and r[1].get("ok")), "%r" % (r[1] if r else None))

    # 配置三个模式（全新库没有设备清单；照全流程测试口径）
    doc = {"section": proto.CFG_SECTION_AUTO, "modes": {
        "produce": {"devices": ["valve1", "stirPump", "inletPump"],
                    "stirRpm": 720, "stirReverse": False},
        "backwash": {"devices": ["valve2", "valve3", "stirPump"],
                     "stirRpm": 720, "stirReverse": True},
        "rinse": {"devices": ["valve4", "inletPump"],
                  "stirRpm": 720, "stirReverse": False}}}
    r = c.request(proto.CMD_CONFIG_SET, bson.encode(doc))
    check("FE0c 三个模式配置设备",
          bool(r and r[1].get("ok")),
          "%r" % (r[1] if r else None))

    # ---- FE1 产水 ----
    p0, c0 = _totals(business)
    step("FE1 启动产水模式")
    st = start("produce")
    check("FE1a 产水跑到运行相",
          st.get(proto.KEY_AUTO_PHASE) == "running", "%r" % st)
    p1a, _ = _totals(business)
    sleep_keepalive(8.0)
    p1b, c1b = _totals(business)
    check("FE1b 产水量增长（8s 内）",
          p1b > p1a + 0.003, "%.3f → %.3f" % (p1a, p1b))
    check("FE1c 产水期间清洗量不变",
          abs(c1b - c0) < 0.0005, "%.3f" % c1b)

    # ---- FE2 停止 ⇒ 定格 ----
    stop()
    time.sleep(1.2)
    p2, c2 = _totals(business)
    sleep_keepalive(2.0)
    p2b, c2b = _totals(business)
    check("FE2a 停止后产水量定格", abs(p2b - p2) < 0.0005,
          "%.3f / %.3f" % (p2, p2b))
    check("FE2b 停止后清洗量未变（没跑清洗模式）",
          abs(c2b - c0) < 0.0005, "%.3f" % c2b)

    # ---- FE3 反洗（默认归属 clean）----
    step("FE3 启动反洗模式（默认归清洗量）")
    st = start("backwash")
    check("FE3a 反洗跑到运行相",
          st.get(proto.KEY_AUTO_PHASE) == "running", "%r" % st)
    c3a, _p = _totals(business)[1], None
    sleep_keepalive(8.0)
    p3, c3 = _totals(business)
    check("FE3b 清洗量增长（8s 内）", c3 > c3a + 0.003,
          "%.3f → %.3f" % (c3a, c3))
    check("FE3c 反洗期间产水量不变", abs(p3 - p2) < 0.0005,
          "%.3f" % p3)
    stop()
    time.sleep(1.2)
    p_final, c_final = _totals(business)
    check("FE3d 停止后两值定格", abs(_totals(business)[0] - p_final) < 0.0005,
          "p=%.3f c=%.3f" % (p_final, c_final))

    # ---- FE4 历史行落库 ----
    step("FE4 等历史采样落库（1s 一拍 + 收尾一拍）")
    sleep_keepalive(3.0)
    row = _db_latest_totals(business.cfg.storage.path)
    check("FE4a 历史最新行有产水量/清洗量两列且与内存一致",
          row is not None
          and abs(row[0] - p_final) <= 0.02
          and abs(row[1] - c_final) <= 0.02,
          "db=%r mem=(%.3f,%.3f)" % (row, p_final, c_final))

    # ---- FE5 遥测帧 ----
    doc = bson.decode(business.encode_flowmeter(business.flowmeter))
    check("FE5 流量计遥测带 produceTotal/cleanTotal",
          isinstance(doc.get("produceTotal"), (int, float))
          and isinstance(doc.get("cleanTotal"), (int, float))
          and abs(float(doc["produceTotal"]) - p_final) < 0.02,
          "doc p=%r c=%r" % (doc.get("produceTotal"), doc.get("cleanTotal")))

    # ---- FE7 复位不清长期累计 ----
    c.request(proto.CMD_AUTO_CONTROL,
              bson.encode({"op": proto.AUTO_OP_RESET}))
    time.sleep(0.4)
    pr, cr = _totals(business)
    check("FE7 复位不清长期累计", abs(pr - p_final) < 0.0005
          and abs(cr - c_final) < 0.0005,
          "p=%.3f c=%.3f" % (pr, cr))

    results["p_final"] = p_final
    results["c_final"] = c_final

    # ---- FE8 实例显式 statMode 覆盖（循环实例：产水实例改成归清洗量）----
    # [核心配置路径] 自定义名字后按实例配置统计归属；这里显式把 produce
    # 实例的 statMode 配成 "clean" ⇒ 跑产水阶段清洗量增长、产水量不动。
    step("FE8 循环实例显式 statMode=clean（覆盖产水默认归属）")
    cycle_cfg = {"section": proto.CFG_SECTION_AUTO, "cycle": {
        "enabled": True,
        "instances": [
            {"mode": "produce",
             "devices": ["valve1", "stirPump", "inletPump"],
             "timerEnabled": True, "timerMinutes": 1,
             "statMode": "clean"},
            {"mode": "rinse", "devices": ["valve4", "inletPump"],
             "timerEnabled": True, "timerMinutes": 1},
        ]}}
    r = c.request(proto.CMD_CONFIG_SET, bson.encode(cycle_cfg))
    check("FE8a 循环实例 statMode=clean 配置被接受",
          bool(r and r[1].get("ok")), "%r" % (r[1] if r else None))
    # 非法值 fail-closed
    bad = {"section": proto.CFG_SECTION_AUTO, "cycle": {
        "enabled": True,
        "instances": [
            {"mode": "produce",
             "devices": ["valve1"],
             "timerEnabled": True, "timerMinutes": 1,
             "statMode": "bad"},
            {"mode": "rinse", "devices": ["valve4"],
             "timerEnabled": True, "timerMinutes": 1},
        ]}}
    r = c.request(proto.CMD_CONFIG_SET, bson.encode(bad))
    check("FE8b statMode 非法值被拒（fail-closed）",
          bool(r and r[1].get("ok") is False
               and "produce/clean/none" in str(r[1].get("err", ""))),
          "%r" % (r[1] if r else None))
    p8a, c8a = _totals(business)
    st = start(proto.AUTO_MODE_AUTO)
    check("FE8c 组合循环跑到运行相",
          st.get(proto.KEY_AUTO_PHASE) == "running", "%r" % st)
    sleep_keepalive(6.0)
    p8b, c8b = _totals(business)
    check("FE8d 产水阶段（显式 clean）⇒ 清洗量增长、产水量不动",
          c8b > c8a + 0.002 and abs(p8b - p8a) < 0.0005,
          "p %.3f→%.3f c %.3f→%.3f" % (p8a, p8b, c8a, c8b))
    stop()
    sleep_keepalive(1.2)

    # ---- FE9 自动运行中清零（0x0127）+ 继续累计（2026-12-15 补洞）----
    # 单元层（test_stat_totals_persist D6）已锁 clear_* 的零点对齐；这里走
    # **真协议 + 真 sim + 真自动序列**：产水运行中清产水量 ⇒ 立即读回 0、
    # 清洗量不动；之后继续产水 ⇒ 从 0 起算照常涨；停止后 cfg runtime ==
    # 清零后的新值（重启恢复源）。
    # [FE8 后先复位] FE8 的 produce 实例 statMode=clean 且 stop() 留了暂停态
    # （root=auto）⇒ 不清暂停记忆/不改配置时 start("produce") 会被判续跑
    # 旧实例（归 clean）→ 产水量永远不涨。这里复位（清暂停记忆 + 清锁）
    # 并把 produce 模式归还"产水"归属（auto.modes.produce 缺省 = produce）。
    step("FE9 自动运行中 0x0127 清产水量（真协议）")
    c.request(proto.CMD_AUTO_CONTROL,
              bson.encode({"op": proto.AUTO_OP_RESET}))
    time.sleep(0.4)
    # 先把产水量跑出一点非零（FE1 已累计 >0，先确认）。
    p_pre, c_pre = _totals(business)
    check("FE9a 清零前置：产水量非零（FE1 已累计）",
          p_pre > 0.001, "p=%.4f c=%.4f" % (p_pre, c_pre))
    st = start("produce")
    check("FE9b 产水运行中", st.get(proto.KEY_AUTO_PHASE) == "running",
          "%r" % st)
    sleep_keepalive(2.0)
    r = c.request(proto.CMD_STAT_TOTALS,
                  bson.encode({"op": proto.STAT_TOTALS_OP_CLEAR_PRODUCE}))
    doc = (r[1] if r else {}) or {}
    _p_resp = doc.get(proto.STAT_KEY_PRODUCE_TOTAL)
    check("FE9c 运行中 0x0127 op=1 清产水 ok=true + 应答即 0",
          doc.get("ok") is True
          and isinstance(_p_resp, (int, float)) and abs(float(_p_resp)) < 1e-9,
          "%r" % (doc,))
    _c_resp = doc.get(proto.STAT_KEY_CLEAN_TOTAL)
    check("FE9d 只清目标项：清洗量未动",
          isinstance(_c_resp, (int, float))
          and abs(float(_c_resp) - c_pre) < 0.02,
          "doc.clean=%r c_pre=%.4f" % (_c_resp, c_pre))
    # 清零后立刻读控制器累计（运行段已对齐零点 → 不再补旧差值）。
    p_c0, _c0 = _totals(business)
    check("FE9e 清零后立刻读 = 0（不把清零前 105-100 补回来）",
          abs(p_c0) <= 0.002, "p=%.5f" % p_c0)
    # 继续产水 ⇒ 新累积从 0 起算（能看到增长）
    sleep_keepalive(5.0)
    p_c1, _c1 = _totals(business)
    check("FE9f 清零后新增量照常累计（从 0 起算 > 0）",
          p_c1 > p_c0 + 0.001, "%.5f → %.5f" % (p_c0, p_c1))
    _cfg_p = business.cfg.produce_total_m3()
    check("FE9g 清零后 cfg runtime 写的是新累计（≈内存值）",
          _cfg_p is not None and abs(float(_cfg_p) - p_c1) <= 0.05,
          "cfg=%r mem=%.4f" % (_cfg_p, p_c1))
    stop()
    sleep_keepalive(1.2)
    # 重启恢复的期望值取 FE9 结束后的真实累计（历史行也已写到这里）。
    p_end, c_end = _totals(business)
    results["p_final"] = p_end
    results["c_final"] = c_end

    c.close()


async def _run_once(base, log):
    cfg, business, server = await _spin(base, log)
    results = {}
    err = []

    def scenario():
        try:
            _scenario(business, server, results)
        except Exception as exc:                    # noqa: BLE001
            import traceback
            err.append("%s\n%s" % (exc, traceback.format_exc()))

    thread = threading.Thread(target=scenario, name="stats-client")
    thread.start()
    try:
        while thread.is_alive():
            await asyncio.sleep(0.05)
    finally:
        thread.join()
        await business.stop_storage()
        await server.stop()
    if err:
        raise RuntimeError(err[0])
    return results


async def _run_restart(base, log, before):
    """重启服务端（同库）⇒ 启动恢复两值。"""
    cfg, business, server = await _spin(base, log)
    try:
        time.sleep(0.5)          # 让 start_storage 的恢复跑完（await 已完成）
        p, c = _totals(business)
        check("FE6 重启后从最新历史行恢复产水量/清洗量",
              abs(p - before["p_final"]) <= 0.02
              and abs(c - before["c_final"]) <= 0.02,
              "恢复=(%.3f,%.3f) 期望=(%.3f,%.3f)"
              % (p, c, before["p_final"], before["c_final"]))
    finally:
        await business.stop_storage()
        await server.stop()


def main():
    base = tempfile.mkdtemp(prefix="hsf_stats_e2e_")
    log = []
    try:
        print("== FE 产水量/清洗量统计（真实 sim 全栈） ==")
        before = asyncio.run(_run_once(base, log))
        asyncio.run(_run_restart(base, log, before))
    finally:
        shutil.rmtree(base, ignore_errors=True)
    print("\n汇总：PASS %d / FAIL %d" % (PASS, FAIL))
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
