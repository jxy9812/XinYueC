# -*- coding: utf-8 -*-
"""历史「进水压力(MPa)/出水压力(MPa)」两列的取值与落库（2026-11-23 用户口径
「压力1和压力2也要进历史数据被采集」）。

[为什么单独一套] 这两列的链路是
    模拟量通道(raw mV) → 按**名字**找换算表 → valid 闸 → engineering()
    → `_history_snapshot()` 成品键 → store 线上列（末尾两列）→ 显示表达式
跨 config / app / store 三层；任何一层写错的表现都是"历史里压力永远 --"
（不崩、不报错、测试不红）⇒ 这里用假设备把中间值**钉死**：

    CH2 = 2000mV ⇒ 8.032mA ⇒ 压力1 = 0.252 MPa
    CH3 = 3000mV ⇒ 12.048mA ⇒ 压力2 = 0.503 MPa
    CH1 = 4975mV ⇒ 19.980mA ⇒ 电机温度 = 99.87 ℃（顺带锁同链路）

再验：通道无效 ⇒ 键缺失（入库 NULL，不是 0）；改了通道号 ⇒ 跟着名字走。

    python -I tests/test_history_pressure_cols.py
"""

import os
import shutil
import sqlite3
import sys
import tempfile

# [输出编码 2026-11-14] cp936 编不了「⇒」⇒ 打印断言时整套被打断（见
# AGENTS）。统一 UTF-8 + errors="replace"。
for _stream in (sys.stdout, sys.stderr):
    try:
        _stream.reconfigure(encoding="utf-8", errors="replace")
    except (AttributeError, ValueError, OSError):
        pass

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.dirname(HERE))

from hsfsrv import config as cfgmod          # noqa: E402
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


def _app(basedir):
    """假设备业务层（不开服务端、不轮询；只借它的模拟量/变频器等对象）。"""
    cfg = cfgmod.Config()
    cfg.resolve_paths(basedir)
    cfg.enable_serial = False
    return cfg, build_fake_app(cfg, log=lambda _m: None)


def _set_raw(app, ch, mv):
    app.analog.raw[ch] = int(mv)
    app.analog.valid[ch] = True


def main():
    basedir = tempfile.mkdtemp(prefix="hsf_hist_press_")
    try:
        cfg, app = _app(basedir)
        # ---- A. 列序契约（store 层）----
        print("\n[A] store 列序契约")
        check("A1 线上列 28：press1/press2 仍在 20/21，末尾为累计/加药列",
              len(store.Store.HISTORY_COLUMNS) == 28
              and list(store.Store.HISTORY_COLUMNS)[20:22]
              == ["press1_mpa", "press2_mpa"]
              and tuple(store.Store.HISTORY_COLUMNS[-4:])
              == ("dosing_flow", "dosing_flow_unit",
                  "dosing_total", "dosing_total_unit"),
              "%r" % (store.Store.HISTORY_COLUMNS,))
        disp = list(store.Store.DISPLAY_COLUMNS)
        check("A2 显示列 23 项且压差后紧跟压力1/压力2",
              len(disp) == 23
              and disp[14:17] == ["压差(MPa)", "进水压力(MPa)", "出水压力(MPa)"],
              "%r" % (disp[14:17],))
        check("A3 DISPLAY_EXPR 与 DISPLAY_COLUMNS 等长",
              len(store.Store.DISPLAY_EXPR) == len(disp),
              "%d vs %d" % (len(store.Store.DISPLAY_EXPR), len(disp)))

        # ---- B. 快照取值（按名字找通道 + valid 闸）----
        print("\n[B] _history_snapshot 取值")
        _set_raw(app, 2, 2000)          # 压力1 缺省 CH2
        _set_raw(app, 3, 3000)          # 压力2 缺省 CH3
        _set_raw(app, 1, 4975)          # 电机温度缺省 CH1
        row = app._history_snapshot()
        check("B1 压力1 = 0.252 MPa（CH2 2000mV）",
              abs(float(row.get("press1_mpa", -1)) - 0.252) < 0.002,
              "press1_mpa=%r" % (row.get("press1_mpa"),))
        check("B2 压力2 = 0.503 MPa（CH3 3000mV）",
              abs(float(row.get("press2_mpa", -1)) - 0.503) < 0.002,
              "press2_mpa=%r" % (row.get("press2_mpa"),))
        check("B3 电机温度 99.87℃（CH1 4975mV，同链路）",
              abs(float(row.get("motor_temp", -1)) - 99.87) < 0.1,
              "motor_temp=%r" % (row.get("motor_temp"),))

        # 通道本拍无读数 ⇒ 键缺失（入库 NULL，不是 0）
        app.analog.valid[2] = False
        row = app._history_snapshot()
        check("B4 压力1 通道无效 ⇒ 键缺失（NULL，不是 0）",
              "press1_mpa" not in row,
              "keys=%r" % (sorted(k for k in row if "press" in k),))
        check("B5 另一路不受影响（压力2 仍在）",
              "press2_mpa" in row,
              "press2_mpa=%r" % (row.get("press2_mpa"),))

        # 改通道号 ⇒ 按名字跟到新通道（远端可配，不写死下标）
        cfg.analog.press1_channel = 4
        cfg.analog.rebuild_scales()
        _set_raw(app, 4, 4000)          # 16.064mA ⇒ 0.754 MPa
        app.analog.valid[5] = False
        row = app._history_snapshot()
        check("B6 压力1 通道改到 CH4 ⇒ 取值跟着名字走（0.754）",
              abs(float(row.get("press1_mpa", -1)) - 0.754) < 0.002,
              "press1_mpa=%r" % (row.get("press1_mpa"),))

        # ---- C. 落库 + SELECT 线上列（行值末尾两格）----
        print("\n[C] 入库与线上列")
        st = store.Store(basedir, log=lambda _m: None)
        if not st.open_for(""):
            check("C0 临时库可打开", False, basedir)
            raise SystemExit(1)
        row_with = dict(row)
        row_with["ts"] = 1750000000000
        st.insert_history(row_with)
        # 两路都无读数 ⇒ 两列都是 NULL
        app.analog.valid[4] = False
        app.analog.valid[3] = False
        row_without = app._history_snapshot()
        row_without["ts"] = 1750000005000
        st.insert_history(row_without)
        rows, total = st.query_history_page(limit=10)
        check("C1 两行都入库", len(rows) == 2 and total == 2,
              "rows=%d total=%d" % (len(rows), total))
        cols = list(store.Store.HISTORY_COLUMNS)
        i1, i2 = cols.index("press1_mpa"), cols.index("press2_mpa")
        first = rows[0]                   # 时间正序 ⇒ 第一行是带值那条
        check("C2 线上行末尾两格是压力1/压力2 的真值",
              abs(float(first[i1]) - 0.754) < 0.002
              and abs(float(first[i2]) - 0.503) < 0.002,
              "press1=%r press2=%r" % (first[i1], first[i2]))
        second = rows[1]
        check("C3 无读数那条入库 NULL（不是 0）",
              second[i1] is None and second[i2] is None,
              "press1=%r press2=%r" % (second[i1], second[i2]))

        # ---- D. 显示表达式（NULL → '--'）----
        print("\n[D] 显示表达式")
        exprs = list(store.Store.DISPLAY_EXPR)
        sel = "SELECT " + ", ".join("(%s)" % e for e in exprs) \
            + " FROM history ORDER BY ts ASC"
        texts = []
        try:
            texts = [list(t) for t in
                     st._reader_conn().execute(sel).fetchall()]
        except Exception as exc:                  # noqa: BLE001
            check("D0 显示表达式可执行", False, "%s" % exc)
        if texts:
            check("D1 显示文本 23 项",
                  len(texts[0]) == 23, "%d" % len(texts[0]))
            check("D2 有值行压力列三位小数",
                  texts[0][15] == "0.754" and texts[0][16] == "0.503",
                  "%r" % (texts[0][14:17],))
            check("D3 无值行压力列显示 --",
                  texts[1][15] == "--" and texts[1][16] == "--",
                  "%r" % (texts[1][14:17],))
        st.close()

        # ---- E. 产水量/清洗量累计两列（2026-12-01 用户口径
        #      「流量的正累计值按模式归属记为产水量/清洗量」）----
        print("\n[E] 产水量/清洗量累计")
        cols = list(store.Store.HISTORY_COLUMNS)
        check("E1 线上列 28 且末尾含 produce_total/clean_total",
              len(cols) == 28
              and tuple(cols[-6:-4]) == ("produce_total", "clean_total"),
              "%r" % (cols[-2:],))
        check("E2 显示列 23：「正累计」后紧跟 产水量/清洗量",
              len(disp) == 23 and disp[11] == "正累计"
              and disp[12:14] == ["产水量(m³)", "清洗量(m³)"],
              "%r" % (disp[10:15],))
        check("E3 DISPLAY_EXPR 与 DISPLAY_COLUMNS 等长（插入位逐位对齐）",
              len(store.Store.DISPLAY_EXPR) == len(disp),
              "%d vs %d" % (len(store.Store.DISPLAY_EXPR), len(disp)))
        # 历史快照：假 app 有控制器 ⇒ 两键恒在（无累计时 0.0，不是缺键）
        row_stat = app._history_snapshot()
        check("E4 快照带 produce_total/clean_total（无累计为 0.0）",
              row_stat.get("produce_total") == 0.0
              and row_stat.get("clean_total") == 0.0,
              "%r/%r" % (row_stat.get("produce_total"),
                         row_stat.get("clean_total")))
        # 入库 / 取数：latest_stat_totals 取 ts 最新一行（启动恢复的事实源）
        st2 = store.Store(os.path.join(basedir, "stat"), log=lambda _m: None)
        if not st2.open_for(""):
            check("E5 累计库可打开", False, basedir)
        else:
            st2.insert_history({"ts": 1750000010000, "produce_total": 3.5,
                                "clean_total": 1.25})
            st2.insert_history({"ts": 1750000020000, "produce_total": 9.75,
                                "clean_total": 4.5})
            check("E5 latest_stat_totals 取 ts 最新一行 ⇒ (9.75, 4.5)",
                  st2.latest_stat_totals() == (9.75, 4.5),
                  "%r" % (st2.latest_stat_totals(),))
            sel2 = ("SELECT "
                    + ", ".join("(%s)" % e for e in store.Store.DISPLAY_EXPR)
                    + " FROM history ORDER BY ts ASC")
            texts2 = [list(t) for t in
                      st2._reader_conn().execute(sel2).fetchall()]
            check("E6 有值行两列三位小数（3.500 / 1.250）",
                  len(texts2) == 2 and texts2[0][12] == "3.500"
                  and texts2[0][13] == "1.250",
                  "%r" % ((texts2[0][12:14]) if texts2 else None,))
            # 最新行缺累计（NULL）⇒ 显示 "--"；latest_stat_totals 按 0
            #（与 store 契约 "produce or 0.0" 逐字一致，不跳过 NULL 行）
            st2.insert_history({"ts": 1750000030000})
            texts2 = [list(t) for t in
                      st2._reader_conn().execute(sel2).fetchall()]
            check("E7 缺累计行两列显示 --",
                  len(texts2) == 3 and texts2[2][12] == "--"
                  and texts2[2][13] == "--",
                  "%r" % ((texts2[2][12:14]) if len(texts2) > 2 else None,))
            check("E7b 最新行 NULL ⇒ latest_stat_totals (0.0, 0.0)",
                  st2.latest_stat_totals() == (0.0, 0.0),
                  "%r" % (st2.latest_stat_totals(),))
            st2.close()
        # 老库（无这两列）打开 ⇒ 迁移补列（现场已有 hsf_data.db 的必由之路）
        legacy = os.path.join(basedir, "legacy")
        os.makedirs(legacy, exist_ok=True)
        raw = sqlite3.connect(os.path.join(legacy, "hsf_data.db"))
        raw.execute("CREATE TABLE history (ts INTEGER PRIMARY KEY, mode TEXT)")
        raw.commit()
        before = [r[1] for r in raw.execute("PRAGMA table_info(history)")]
        raw.close()
        st3 = store.Store(legacy, log=lambda _m: None)
        opened = st3.open_for("")
        after = [r[1] for r in
                 st3._conn.execute("PRAGMA table_info(history)").fetchall()]
        check("E8 老库打开前无该列、打开后被迁移补出",
              bool(opened) and "produce_total" not in before
              and "produce_total" in after and "clean_total" in after,
              "before=%r after=%r" % (before, after[-4:]))
        st3._migrate_history_stat_totals(st3._conn)    # 幂等：不抛
        check("E9 迁移可重复执行（幂等，不报 duplicate column）",
              True, "")
        st3.close()

        print("\n===== 历史压力两列: %d failed（PASS %d / FAIL %d）====="
              % (FAIL, PASS, FAIL))
        return 0 if FAIL == 0 else 1
    finally:
        shutil.rmtree(basedir, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
