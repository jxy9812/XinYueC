# -*- coding: utf-8 -*-
"""历史「加药瞬时流量 / 加药累计量」两列的取值与落库。

[用户口径 2026-12-05]「历史数据增加记录加药流量计的瞬时流量，加药累计量」

链路：
    dosing_flow 设备对象（K24：instant/grand_total/unit_code/time_unit）
    → _history_snapshot() 成品键（dosing_flow/dosing_flow_unit/
      dosing_total/dosing_total_unit）
    → store 线上列（末尾四列，24→28）
    → 显示表达式（末尾两列，21→23）
    → 桌面/网页历史表与导出

本文件用假设备把中间值钉死；离线/停用必须不写键（入库 NULL，显示 "--"）。
"""

import os
import shutil
import sys
import tempfile
from types import SimpleNamespace

for _stream in (sys.stdout, sys.stderr):
    try:
        _stream.reconfigure(encoding="utf-8", errors="replace")
    except (AttributeError, ValueError, OSError):
        pass

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.dirname(HERE))

from hsfsrv import config as cfgmod          # noqa: E402
from hsfsrv import proto                     # noqa: E402
from hsfsrv import store                     # noqa: E402
from fake_devices import build_fake_app      # noqa: E402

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


T0 = 1760000000000


def _app(basedir):
    cfg = cfgmod.Config()
    cfg.resolve_paths(basedir)
    cfg.enable_serial = False
    return build_fake_app(cfg, log=lambda _m: None)


def _dosing(online=True, enabled=True):
    return SimpleNamespace(
        enabled=enabled, online=online, instant=2.27, grand_total=945.528,
        unit_code=3, time_unit=0)


def section_a_store():
    print("A. store：线上/显示列与读数往返")
    tmp = tempfile.mkdtemp(prefix="hsf_hist_dose_")
    try:
        st = store.Store(tmp, log=lambda _m: None)
        if not st.open_for(""):
            raise RuntimeError("库打不开")
        wire = list(store.Store.HISTORY_COLUMNS)
        disp = list(store.Store.DISPLAY_COLUMNS)
        check("A1 线上列 28，末尾四列 = 加药四键",
              len(wire) == 28
              and tuple(wire[-4:]) == ("dosing_flow", "dosing_flow_unit",
                                       "dosing_total", "dosing_total_unit"),
              "%r" % (wire[-4:],))
        check("A2 显示列 23，末尾两列 = 加药瞬时流量/加药累计量",
              len(disp) == 23
              and tuple(disp[-2:]) == ("加药瞬时流量", "加药累计量"),
              "%r" % (disp[-2:],))
        check("A3 DISPLAY_EXPR 与 DISPLAY_COLUMNS 等长",
              len(store.Store.DISPLAY_EXPR) == len(disp),
              "%d/%d" % (len(store.Store.DISPLAY_EXPR), len(disp)))
        st.insert_history({
            "ts": T0, "mode": "手动", "vfd_state": "停机",
            "dosing_flow": 2.27, "dosing_flow_unit": "L/min",
            "dosing_total": 945.528, "dosing_total_unit": "L"})
        rows, _ = st.query_history_page(offset=0, limit=10)
        rec = dict(zip(wire, rows[0]))
        check("A4 线上值原样往返（REAL/单位文本）",
              abs(rec["dosing_flow"] - 2.27) < 1e-9
              and rec["dosing_flow_unit"] == "L/min"
              and abs(rec["dosing_total"] - 945.528) < 1e-9
              and rec["dosing_total_unit"] == "L",
              "%r" % (rec.get("dosing_flow"),))
        exprs = ("SELECT " + ",".join("(%s)" % e
                                       for e in store.Store.DISPLAY_EXPR)
                 + " FROM history")
        text = st._reader_conn().execute(exprs).fetchone()
        check("A5 显示文本末尾：2.27 L/min / 945.528 L",
              text[-2] == "2.27 L/min" and text[-1] == "945.528 L",
              "%r" % (text[-2:],))
        st.close()
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def section_b_snapshot():
    print("B. 历史快照：在线写四键；离线/停用不写")
    tmp = tempfile.mkdtemp(prefix="hsf_hist_dose_app_")
    try:
        app = _app(tmp)
        app.dosing_flow = _dosing()
        row = app._history_snapshot()
        check("B1 在线：瞬时/单位/累计/单位四键齐全",
              row.get("dosing_flow") == 2.27
              and row.get("dosing_flow_unit") == "L/min"
              and row.get("dosing_total") == 945.528
              and row.get("dosing_total_unit") == "L",
              "%r" % ({k: row.get(k) for k in
                       ("dosing_flow", "dosing_flow_unit",
                        "dosing_total", "dosing_total_unit")},))
        app.dosing_flow = _dosing(online=False)
        row2 = app._history_snapshot()
        check("B2 离线：四键都不写（入库 NULL，不冒充 0）",
              all(row2.get(k) is None for k in
                  ("dosing_flow", "dosing_flow_unit",
                   "dosing_total", "dosing_total_unit")),
              "%r" % ({k: row2.get(k) for k in
                       ("dosing_flow", "dosing_total")},))
        app.dosing_flow = _dosing(enabled=False)
        row3 = app._history_snapshot()
        check("B3 停用：四键都不写", row3.get("dosing_flow") is None
              and row3.get("dosing_total") is None, "")
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def main():
    section_a_store()
    section_b_snapshot()
    print("\n===== 历史加药两列: %d failed（PASS %d / FAIL %d）====="
          % (FAIL, PASS, FAIL))
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
