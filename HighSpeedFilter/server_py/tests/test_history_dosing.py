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

本文件用假设备把中间值钉死；[三态 2026-12-14] 在线写实测四键；启用但
离线不写键（入库 NULL，显示 "--"——通信故障不冒充实测/估算）；停用/
未装配写估算两键（2026-12-14 用户定案「停流量计的时候，加药量是估算
的流速×时间，所以还是要写入历史行的」；单位列普通文本，格内纯数值、
单位在表头——用户「只要填数字即可」「单位写到标题」）。
[2026-12-15 用户「历史数据加药瞬时流量按升/时记录」] 瞬时列统一 L/h
写入（分钟档 ×60、小时档原值；估算列同样 ×60），表头改 L/h；累计列
仍 L、积分链仍按 L/min×分钟不变。不做老库迁移/兼容（旧行原样留）。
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
        check("A2 显示列 23，末尾两列 = 加药瞬时流量(L/h)/加药累计量(L)",
              len(disp) == 23
              and tuple(disp[-2:]) == ("加药瞬时流量(L/h)", "加药累计量(L)"),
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
        # [2026-12-14 用户「只要填数字即可」「单位写到标题」] 显示文本
        # 纯数值（单位在 DISPLAY_COLUMNS 表头）。
        check("A5 显示文本末尾：2.27 / 945.528（纯数值，单位在表头）",
              text[-2] == "2.27" and text[-1] == "945.528",
              "%r" % (text[-2:],))
        st.close()
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def section_b_snapshot():
    print("B. 历史快照：在线写四键；离线不写；停用写估算两键")
    tmp = tempfile.mkdtemp(prefix="hsf_hist_dose_app_")
    try:
        app = _app(tmp)
        app.dosing_flow = _dosing()
        row = app._history_snapshot()
        # [2026-12-15 历史瞬时列统一 L/h] time_unit=0（分钟）→ instant
        # 2.27 L/min ×60 = 136.2 L/h；累计列仍 L（积分口径不变）。
        check("B1 在线：瞬时/单位/累计/单位四键齐全（瞬时 L/h = 2.27×60）",
              abs(row.get("dosing_flow") - 136.2) < 1e-9
              and row.get("dosing_flow_unit") == "L/h"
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
        # [停用估算 2026-12-14 用户定案「停流量计的时候，加药量是估算的
        # 流速×时间，所以还是要写入历史行的」] 停用改为写估算两键：瞬时
        # = 计量泵换算流量（假 app 无计量泵对象 = 泵停 = 0.0 真实语义）；
        # 累计 = tracker 估算结果。[2026-12-15 根修] 估算积分已挪到 tick
        # 拍（_dose_display_step，与 history_trigger 无关）；历史快照只
        # 读结果——本假 app 没跑 tick → estimate_total 为 None → 回退
        # display(None)（未锚定 = 历史镜像，本例 = B1 喂的 945.528），
        # 断言值不变。[2026-12-14 单位口径] 单位列写普通单位文本
        # （用户「只要填数字即可」「单位写到标题」——格内纯数值，单位在
        # DISPLAY_COLUMNS 表头）。
        check("B3 停用：写估算两键（瞬时 0.0 / 累计接镜像 945.528，L/h）",
              row3.get("dosing_flow") == 0.0
              and row3.get("dosing_flow_unit") == "L/h"
              and abs(row3.get("dosing_total") - 945.528) < 1e-9
              and row3.get("dosing_total_unit") == "L",
              "%r" % ({k: row3.get(k) for k in
                       ("dosing_flow", "dosing_flow_unit",
                        "dosing_total", "dosing_total_unit")},))
        # [2026-12-15 K24 time_unit 两档补齐] time_unit=1（小时档）实测
        # 已是 L/h ⇒ 历史瞬时列原值写入（不再 ×60）。此前只有 time_unit=0
        # 的 B1 用例（×60），小时档分支没有用例。
        app.dosing_flow = _dosing(online=True, enabled=True)
        app.dosing_flow.time_unit = 1
        app.dosing_flow.instant = 6.0
        row4 = app._history_snapshot()
        check("B4 time_unit=1：历史瞬时列原值 6.0 L/h（不×60）",
              abs(row4.get("dosing_flow") - 6.0) < 1e-9
              and row4.get("dosing_flow_unit") == "L/h",
              "%r" % (row4.get("dosing_flow"),))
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
