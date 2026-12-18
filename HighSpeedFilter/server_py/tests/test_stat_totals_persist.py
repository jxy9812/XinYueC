# -*- coding: utf-8 -*-
"""长期累计量（产水量/清洗量/加药量）cfg 持久化 + 各自清零（2026-12-15 用户口径）。

用户拍板口径：
  「优先 cfg 的 total_l（更新更及时、不依赖历史触发方式），历史行仍照写做
   审计与历史页，还有产水量和清洗量也是，并且可以分别做下清零功能」

口径：
  · 持久化：cfg 的 runtime 节三个键（float）：
      runtime/produce_total_m3（m³）、runtime/clean_total_m3（m³）、
      runtime/dose_total_l（L）。
  · 启动恢复优先级：**cfg runtime 值优先**；缺键（老配置/首次）才回落
    历史最新行（latest_stat_totals / latest_dosing_total）。历史表照常写入
    （审计 + 历史页）。
  · 落盘时机：
      - 产水/清洗量：结算沿（换相/停止/急停/中止）+ 运行中 10s 节流 +
        清零沿 + 退出；
      - 加药量：估算/锚定推进期间 10s 节流 + 停泵沿 + 清零沿 + 退出。
  · 清零（三个分别可清）：
      - 加药量：保留既有 0x0125 op=2（0 基准历史行 + tracker 复位），追加
        cfg runtime dose_total_l=0 落盘；
      - 产水量/清洗量：0x0127（新端点）op=1/op=2（管理员）；不写历史 0
        基准行；只清目标项；运行中清零对齐 committed/zero（不补旧差值）。

[怎么跑]
    python -I tests/test_stat_totals_persist.py
"""

import asyncio
import json
import os
import shutil
import sys
import tempfile
from types import SimpleNamespace

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.dirname(HERE))

for _stream in (sys.stdout, sys.stderr):
    try:
        _stream.reconfigure(encoding="utf-8", errors="replace")
    except (AttributeError, ValueError, OSError):
        pass

from hsfsrv import autocontrol            # noqa: E402
from hsfsrv import bson                  # noqa: E402
from hsfsrv import config as cfgmod      # noqa: E402
from hsfsrv import dosedisp              # noqa: E402
from hsfsrv import proto                 # noqa: E402
from fake_devices import build_fake_app  # noqa: E402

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


class _Sess(object):
    def __init__(self, role, user="tester"):
        self._role = role
        self.auth_user = user
        self.replies = []

    def role(self):
        return self._role

    async def send_response(self, request_id, msg_code, payload):
        self.replies.append(bson.decode(payload))


def _new_cfg(base):
    cfg = cfgmod.Config()
    cfg.resolve_paths(base)
    cfg.enable_serial = False
    return cfg


def _save_counts(cfg):
    """把 cfg.save 包成计数器（记录落盘次数）+ 仍真写盘。"""
    state = {"n": 0}
    orig = cfg.save

    def _save():
        state["n"] += 1
        return orig()

    cfg.save = _save
    return state


class _FakeFM(object):
    def __init__(self, total=0.0, online=True):
        self.forward_total = total
        self.online = online


# ===========================================================================
#  A. cfg runtime 三键 roundtrip（save → load）
# ===========================================================================

def section_a_cfg_roundtrip():
    print("A. cfg runtime 三键 roundtrip（save → load）+ 缺键=None")
    tmp = tempfile.mkdtemp(prefix="hsf_stat_cfg_")
    try:
        cfg = _new_cfg(tmp)
        check("A1 缺键 → 三个 getter 均 None（≠0：0 是合法的清零后值）",
              cfg.produce_total_m3() is None
              and cfg.clean_total_m3() is None
              and cfg.dose_total_l() is None,
              "%r/%r/%r" % (cfg.produce_total_m3(), cfg.clean_total_m3(),
                            cfg.dose_total_l()))
        cfg.save_stat_totals(12.345, 6.789)
        cfg.save_dose_total_l(4.321)
        cfg2 = _new_cfg(tmp)
        check("A2 load 成功", cfg2.load() is True, "")
        check("A3 save → load 三键值往返",
              abs(cfg2.produce_total_m3() - 12.345) < 1e-9
              and abs(cfg2.clean_total_m3() - 6.789) < 1e-9
              and abs(cfg2.dose_total_l() - 4.321) < 1e-9,
              "%r/%r/%r" % (cfg2.produce_total_m3(), cfg2.clean_total_m3(),
                            cfg2.dose_total_l()))
        with open(cfg.config_path, encoding="utf-8") as fh:
            doc = json.load(fh)
        rt = doc.get("runtime") or {}
        check("A4 落盘键名逐字（runtime 节三个总键）",
              rt.get("produce_total_m3") == 12.345
              and rt.get("clean_total_m3") == 6.789
              and rt.get("dose_total_l") == 4.321,
              "%r" % (rt,))
        # 清零后 0 是有效值：save 0 → load 回来必须是 0.0 而不是 None
        cfg2.save_stat_totals(0.0, 0.0)
        cfg2.save_dose_total_l(0.0)
        cfg3 = _new_cfg(tmp)
        cfg3.load()
        check("A5 清零后 0 是有效值（load 回 0.0 而非 None）",
              cfg3.produce_total_m3() == 0.0
              and cfg3.clean_total_m3() == 0.0
              and cfg3.dose_total_l() == 0.0,
              "%r/%r/%r" % (cfg3.produce_total_m3(), cfg3.clean_total_m3(),
                            cfg3.dose_total_l()))
        # 非法值 fail-closed（手改配置文件坏值按缺键处理）
        cfg._runtime["produce_total_m3"] = "坏"
        cfg._runtime["clean_total_m3"] = -5.0
        cfg._runtime["dose_total_l"] = True
        check("A6 非法值按缺键（None），不抛",
              cfg.produce_total_m3() is None
              and cfg.clean_total_m3() is None
              and cfg.dose_total_l() is None,
              "%r/%r/%r" % (cfg.produce_total_m3(), cfg.clean_total_m3(),
                            cfg.dose_total_l()))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


# ===========================================================================
#  B. 启动恢复优先级：cfg 优先、历史兜底；历史行照写
# ===========================================================================

def section_b_restore_priority():
    print("B. 启动恢复：cfg 优先 / 缺键回落历史 / 历史表照写")
    tmp = tempfile.mkdtemp(prefix="hsf_stat_restore_")
    try:
        # ---- B1：cfg=100、历史=50 -> 恢复 100（cfg 优先）----
        cfg = _new_cfg(tmp)
        cfg.storage.enabled = True
        cfg.storage.path = os.path.join(tmp, "hsf_data.db")
        cfg.config_path = os.path.join(tmp, "cfg", "hsf_server_py.json")
        os.makedirs(os.path.dirname(cfg.config_path), exist_ok=True)
        cfg.save_stat_totals(100.0, 40.0)
        cfg.save_dose_total_l(7.5)

        app = build_fake_app(cfg, log=lambda _m: None)
        app.store.open_for(cfg.storage.path)
        app.store.insert_history({
            "ts": 1760000000000, "mode": "手动",
            "produce_total": 50.0, "clean_total": 20.0,
            "dosing_total": 3.0, "dosing_total_unit": "L"})

        async def _start():
            await app.start_storage()
        asyncio.run(_start())
        p, c = app.auto_controller.stat_totals()
        check("B1 cfg 优先：cfg(100/40/7.5) 覆盖历史(50/20/3)",
              abs(p - 100.0) < 1e-9 and abs(c - 40.0) < 1e-9
              and abs(app._dose_tracker.display(None) - 7.5) < 1e-9,
              "p=%r c=%r dose=%r" % (p, c,
                                     app._dose_tracker.display(None)))

        # ---- B2：cfg 缺键 -> 回落历史最新行 ----
        cfg2 = _new_cfg(tmp + "_hist")
        os.makedirs(cfg2.base_dir, exist_ok=True)
        os.makedirs(os.path.dirname(
            os.path.join(cfg2.base_dir, "cfg", "hsf_server_py.json")),
            exist_ok=True)
        cfg2.storage.enabled = True
        cfg2.storage.path = os.path.join(cfg2.base_dir, "hsf_data.db")
        app2 = build_fake_app(cfg2, log=lambda _m: None)
        app2.store.open_for(cfg2.storage.path)
        app2.store.insert_history({
            "ts": 1760000000000, "mode": "手动",
            "produce_total": 50.0, "clean_total": 20.0,
            "dosing_total": 3.0, "dosing_total_unit": "L"})

        async def _start2():
            await app2.start_storage()
        asyncio.run(_start2())
        p2, c2 = app2.auto_controller.stat_totals()
        check("B2 cfg 缺键：回落历史最新行(50/20/3)",
              abs(p2 - 50.0) < 1e-9 and abs(c2 - 20.0) < 1e-9
              and app2._dose_tracker.display(None) == 3.0,
              "p=%r c=%r dose=%r" % (p2, c2,
                                     app2._dose_tracker.display(None)))

        # ---- B3：cfg 与库都缺（全新）-> 0 起算，dose 无数据 None ----
        cfg3 = _new_cfg(tmp + "_empty")
        os.makedirs(os.path.dirname(
            os.path.join(cfg3.base_dir, "cfg", "hsf_server_py.json")),
            exist_ok=True)
        cfg3.storage.enabled = False
        app3 = build_fake_app(cfg3, log=lambda _m: None)

        async def _start3():
            await app3.start_storage()
        asyncio.run(_start3())
        p3, c3 = app3.auto_controller.stat_totals()
        check("B3 全缺：产水/清洗 0 起算；加药无数据仍 None（不编 0）",
              p3 == 0.0 and c3 == 0.0
              and app3._dose_tracker.display(None) is None,
              "p=%r c=%r dose=%r" % (p3, c3,
                                     app3._dose_tracker.display(None)))

        # ---- B4：历史行照写（审计与历史页）----
        row = app._history_snapshot()
        check("B4 历史快照照写 produce_total/clean_total/dosing_total",
              "produce_total" in row and "clean_total" in row
              and row.get("produce_total") == 100.0
              and row.get("clean_total") == 40.0,
              "%r/%r" % (row.get("produce_total"),
                         row.get("clean_total")))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
        shutil.rmtree(tmp + "_hist", ignore_errors=True)
        shutil.rmtree(tmp + "_empty", ignore_errors=True)


# ===========================================================================
#  C. 节流落盘（10s）与沿强制
# ===========================================================================

def section_c_throttle():
    print("C. 节流落盘：10s 内只写一次 / 结算沿·停泵沿·清零沿强制立即写")
    tmp = tempfile.mkdtemp(prefix="hsf_stat_thr_")
    try:
        cfg = _new_cfg(tmp)
        os.makedirs(os.path.dirname(
            os.path.join(tmp, "cfg", "hsf_server_py.json")), exist_ok=True)
        cfg.save_stat_totals(0.0, 0.0)
        counts = _save_counts(cfg)

        # 控制器 + 假 app + 假流量计
        fm = _FakeFM(100.0)
        _app = SimpleNamespace(cfg=cfg, flowmeter=fm)
        ctx = autocontrol.AutoContext(_app, log=lambda _m: None)
        ctx.now_ms = lambda: 50000
        ctl = autocontrol.AutoController(ctx, log=lambda _m: None)
        ctl._cycle_cfg = {}

        ctl._stat_enter("produce")     # 进入统计段（零 = 100）
        fm.forward_total = 105.0       # live 增量 5
        base_n = counts["n"]
        # 第一拍（_stat_last_persist_ms=0 首拍可写）
        ctl._persist_totals_throttled(50000, force=False)
        n1 = counts["n"] - base_n
        # 2 秒后（<10s）→ 节流拒
        ctl._persist_totals_throttled(52000, force=False)
        n2 = counts["n"] - base_n
        # 10.001 秒（边界）→ 放行
        ctl._persist_totals_throttled(60001, force=False)
        n3 = counts["n"] - base_n
        check("C1 10s 内节流：首拍写 1 次，2s 后拒（仍 1 次），10s 后放行（2 次）",
              n1 == 1 and n2 == 1 and n3 == 2,
              "n1=%d n2=%d n3=%d" % (n1, n2, n3))
        check("C2 节流写的是含实时增量的值（105-100=5，不是段初 0）",
              abs(cfg._runtime.get("produce_total_m3", -1) - 5.0) < 1e-9,
              "%r" % (cfg._runtime.get("produce_total_m3"),))

        # 结算沿（换相/停止）→ 强制立即写
        fm.forward_total = 112.0
        base_n = counts["n"]
        ctl._stat_enter("backwash")    # 先 _stat_leave（结算产水=12 → 强制写）
        n_leave = counts["n"] - base_n
        check("C3 结算沿强制写（换相 _stat_leave 立即落盘 1 次）",
              n_leave >= 1
              and abs(cfg._runtime.get("produce_total_m3", -1) - 12.0) < 1e-9,
              "n=%d p=%r" % (n_leave,
                             cfg._runtime.get("produce_total_m3")))
        # 清理沿（clear）→ 强制立即写
        base_n = counts["n"]
        ctl._stat_leave()              # 先结算本段（+8 → clean=8）
        fm.forward_total = 120.0
        ctl._stat_enter("rinse")
        ctl.clear_clean_total()
        n_clear = counts["n"] - base_n
        check("C4 清零沿强制写（clear_clean_total 立即落盘且 clean=0）",
              n_clear >= 1
              and cfg._runtime.get("clean_total_m3") == 0.0,
              "n=%d clean=%r" % (n_clear,
                                 cfg._runtime.get("clean_total_m3")))
        ctl._stat_leave()
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


# ===========================================================================
#  D. 清零（0x0127 op=1/2）+ 权限闸 + 运行中对齐 + 重启恢复
# ===========================================================================

def section_d_clear_and_restart():
    print("D. 0x0127 清零（产水/清洗分别清）+ 权限闸 + 运行中对齐 + 重启恢复")
    tmp = tempfile.mkdtemp(prefix="hsf_stat_clear_")
    try:
        cfg = _new_cfg(tmp)
        os.makedirs(os.path.dirname(
            os.path.join(tmp, "cfg", "hsf_server_py.json")), exist_ok=True)
        cfg.storage.enabled = True
        cfg.storage.path = os.path.join(tmp, "hsf_data.db")
        app = build_fake_app(cfg, log=lambda _m: None)
        app.store.open_for(cfg.storage.path)
        ctl = app.auto_controller
        fm = _FakeFM(100.0)
        app.flowmeter = fm
        ctl.set_stat_totals(12.5, 3.25)

        async def _go():
            # ---- D1 读（登录即可）----
            ro = _Sess(proto.ROLE_USER)
            await app._h_stat_totals(ro, 1, proto.CMD_STAT_TOTALS, b"")
            read_doc = ro.replies[-1]
            check("D1 op=0 读三值（登录即可 ok）",
                  read_doc.get("ok") is True
                  and abs(read_doc.get(proto.STAT_KEY_PRODUCE_TOTAL) - 12.5)
                  < 1e-9
                  and abs(read_doc.get(proto.STAT_KEY_CLEAN_TOTAL) - 3.25)
                  < 1e-9
                  and proto.STAT_KEY_DOSE_AMOUNT in read_doc,
                  "%r" % (read_doc,))
            # ---- D2 只读账户清零被拒 ----
            await app._h_stat_totals(
                ro, 2, proto.CMD_STAT_TOTALS,
                bson.encode({"op": proto.STAT_TOTALS_OP_CLEAR_PRODUCE}))
            rej = ro.replies[-1]
            p0, c0 = ctl.stat_totals()
            check("D2 只读账户清产水被拒（ok=False + 权限文案），值不动",
                  rej.get("ok") is False and "权限" in str(rej.get("err"))
                  and p0 == 12.5 and c0 == 3.25,
                  "%r p=%r c=%r" % (rej, p0, c0))
            # ---- D3 管理员清产水量：只产水归 0，清洗量不变 ----
            adm = _Sess(proto.ROLE_ADMIN)
            await app._h_stat_totals(
                adm, 3, proto.CMD_STAT_TOTALS,
                bson.encode({"op": proto.STAT_TOTALS_OP_CLEAR_PRODUCE}))
            d3 = adm.replies[-1]
            p1, c1 = ctl.stat_totals()
            check("D3 清产水量：产水=0、清洗量仍 3.25、应答带当前三值",
                  d3.get("ok") is True and p1 == 0.0
                  and abs(c1 - 3.25) < 1e-9
                  and d3.get(proto.STAT_KEY_PRODUCE_TOTAL) == 0.0,
                  "%r p=%r c=%r" % (d3, p1, c1))
            check("D4 cfg runtime 立即写 0（produce_total_m3=0；clean 不变）",
                  cfg._runtime.get("produce_total_m3") == 0.0
                  and abs(cfg._runtime.get("clean_total_m3", -1) - 3.25)
                  < 1e-9,
                  "%r" % (cfg._runtime,))
            # ---- D5 管理员清清洗量：只清洗归 0，产水仍 0（清零后的值不变）----
            await app._h_stat_totals(
                adm, 4, proto.CMD_STAT_TOTALS,
                bson.encode({"op": proto.STAT_TOTALS_OP_CLEAR_CLEAN}))
            p2, c2 = ctl.stat_totals()
            check("D5 清清洗量：清洗=0、产水仍 0；cfg clean=0",
                  p2 == 0.0 and c2 == 0.0
                  and cfg._runtime.get("clean_total_m3") == 0.0,
                  "p=%r c=%r" % (p2, c2))
            # ---- D6 运行中清零：统计段内清零后不补旧差值 ----
            ctl.set_stat_totals(10.0, 0.0)
            ctl._stat_enter("produce")     # 零点 = 100
            fm.forward_total = 105.0       # live 增量 5（当前=15）
            await app._h_stat_totals(
                adm, 5, proto.CMD_STAT_TOTALS,
                bson.encode({"op": proto.STAT_TOTALS_OP_CLEAR_PRODUCE}))
            p3, _c = ctl.stat_totals()
            check("D6a 运行中清零后立即读 = 0（不把清零前 105-100 补回来）",
                  abs(p3) < 1e-9, "%r" % (p3,))
            fm.forward_total = 106.0       # 清零后新走的 1 算新累计
            p4, _c = ctl.stat_totals()
            check("D6b 清零后新增量照常累计（从 0 起算 = 1.0）",
                  abs(p4 - 1.0) < 1e-9, "%r" % (p4,))
            ctl._stat_leave()
            # ---- D7 非法 op ----
            await app._h_stat_totals(adm, 6, proto.CMD_STAT_TOTALS,
                                     bson.encode({"op": 9}))
            check("D7 非法 op=9 拒（ok=False）",
                  adm.replies[-1].get("ok") is False, "%r" % (adm.replies[-1],))
            return adm

        asyncio.run(_go())

        # ---- D8 重启（同 cfg 文件 + 同库）→ 从 cfg 恢复（此时为 1.0/0.0）----
        cfg.save_stat_totals(0.0, 0.0)
        cfg.save_dose_total_l(0.0)
        cfg2 = _new_cfg(tmp)
        cfg2.config_path = cfg.config_path
        cfg2.load()
        cfg2.storage.enabled = True
        cfg2.storage.path = cfg.storage.path
        app2 = build_fake_app(cfg2, log=lambda _m: None)
        app2.store.open_for(cfg2.storage.path)

        async def _restart():
            await app2.start_storage()
        asyncio.run(_restart())
        pr, cr = app2.auto_controller.stat_totals()
        check("D8 重启后从 cfg 恢复（清零后的 0 不被历史旧值 12.5 顶回来）",
              pr == 0.0 and cr == 0.0,
              "p=%r c=%r" % (pr, cr))
        # 加药量清零后的 cfg=0 也优先于历史旧值
        app2.store.insert_history({
            "ts": 1760000000000, "mode": "手动",
            "dosing_total": 99.0, "dosing_total_unit": "L"})
        cfg3 = _new_cfg(tmp)
        cfg3.config_path = cfg.config_path
        cfg3.load()
        cfg3.storage.enabled = True
        cfg3.storage.path = cfg.storage.path
        app3 = build_fake_app(cfg3, log=lambda _m: None)
        app3.store.open_for(cfg3.storage.path)

        async def _restart3():
            await app3.start_storage()
        asyncio.run(_restart3())
        check("D9 加药量 cfg=0 优先于历史 99.0（重启后仍 0）",
              app3._dose_tracker.display(None) == 0.0,
              "%r" % (app3._dose_tracker.display(None),))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


# ===========================================================================
#  E. 加药量 cfg 持久化：节流 / 停泵沿 / 清零沿 / 退出
# ===========================================================================

def section_e_dose_persist():
    print("E. 加药量 cfg 持久化：10s 节流 / 停泵沿强制 / 清零沿写 0")
    tmp = tempfile.mkdtemp(prefix="hsf_dose_persist_")
    try:
        cfg = _new_cfg(tmp)
        os.makedirs(os.path.dirname(
            os.path.join(tmp, "cfg", "hsf_server_py.json")), exist_ok=True)
        cfg.save_dose_total_l(0.0)
        counts = _save_counts(cfg)
        app = build_fake_app(cfg, log=lambda _m: None)
        # 流量计停用 → 估算分支；计量泵跑着（03.33 L/min 量级）
        app.dosing_flow = SimpleNamespace(enabled=False, online=False,
                                          grand_total=0.0)
        app.dosing_pump = SimpleNamespace(running=True, freq_raw=36)
        app._dose_tracker.restore_history(40.0, "L")

        async def _drive():
            # 61 拍 × 100ms（6s）：估算推进到 40.00333；首拍写、之后 <10s 节流
            for i in range(61):
                await app._dose_display_step(1000 + i * 100)
            n_after = counts["n"]
            v_first = cfg.dose_total_l()
            # 再过 10s 边界（t=11100）→ 放行写一次
            await app._dose_display_step(11100)
            n_after10 = counts["n"]
            v_after10 = cfg.dose_total_l()
            # 停泵沿（running True→False）→ 强制写（不等 10s）
            app.dosing_pump.running = False
            await app._dose_display_step(11200)
            return n_after, n_after10, v_first, v_after10

        # 注：_dose_display_step 里 persist 用 tick 传入的 now_ms
        n1, n2, v_first, v_after10 = asyncio.run(_drive())
        check("E1 6s 内 61 拍只落盘 1 次（10s 节流；首拍可写）",
              n1 == 1, "n=%d" % n1)
        check("E2 节流首拍写的是估算交接值（40.0，非 0/None）",
              v_first is not None and abs(v_first - 40.0) < 1e-3,
              "%r" % (v_first,))
        check("E3 过 10s 边界再写一次（n=2）且值含估算增量（>40.001）",
              n2 == 2 and v_after10 is not None and v_after10 > 40.001,
              "n=%d v=%r" % (n2, v_after10))
        # 停泵沿那次：n 应再 +1（强制写），值同最后一次显示值
        check("E4 停泵沿强制落盘（不等 10s；写最后一次显示值）",
              counts["n"] >= 3,
              "n=%d dose=%r" % (counts["n"], cfg.dose_total_l()))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def main():
    section_a_cfg_roundtrip()
    section_b_restore_priority()
    section_c_throttle()
    section_d_clear_and_restart()
    section_e_dose_persist()
    print("\n===== 长期累计 cfg 持久化/清零: %d failed（PASS %d / FAIL %d）====="
          % (FAIL, PASS, FAIL))
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
