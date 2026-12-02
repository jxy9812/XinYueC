# -*- coding: utf-8 -*-
"""压差取值来源 pressSource（2026-11-30 用户口径：压差可取「压差计模拟量」
或「进水压力−出水压力」）。

[测什么]
    P1  proto 常量值（键名/取值域/缺省，三端逐值同步的 PY 侧事实源）。
    P2  缺省 = analog（既有口径，不改语义）。
    P3  load()：文件里 difference 生效；非法值回落缺省（fail-closed）。
    P4  save() 后 JSON 有 "press_source" 且重载一致（落盘往返）。
    P5  SET pressSource=difference 后 GET 回显（collect 面）。
    P6  SET 非法值（"bad"/None/123）显式拒且 cfg 不动（fail-closed，
        不能让拼错的值静默改语义）。
    P7  press_value_note()：difference 正常 / 任一路读不到 → None /
        analog 走压差计通道。
    P8  AutoContext.press_mpa() 委托给 app（自动循环切相阈值跟用户选的
        来源走）；无 press_mpa 方法的假 app 走老按名查表路径。
    P9  encode_analog() 带 dpSrc/dp/dpLo/dpHi；读不到 → 无 dp 键
        （缺键=无数据，不是 0）。
    P10 _history_snapshot() 按来源取 press_mpa（历史列同一入口）。

[怎么跑]
    python -I tests/test_press_source.py    # 独立跑
    pytest tests/test_press_source.py -q    # pytest 收集

服务端在本进程内起（假设备 + 真业务层，不开端口）。
"""

import json
import os
import shutil
import sys
import tempfile

# [输出编码 2026-11-14] 中文 Windows 默认代码页 cp936 ⇒ stdout 被重定向
# 到文件时用 GBK ⇒ 打印「⇒」(U+21D2，GBK 编不了) 直接 UnicodeEncodeError
# ⇒ 整套测试在打印断言时被打断（退出码仍是 0，看着像"跑完了"）。
# 强制 UTF-8 + errors="replace"（写不出去也不崩）。
for _stream in (sys.stdout, sys.stderr):
    try:
        _stream.reconfigure(encoding="utf-8", errors="replace")
    except (AttributeError, ValueError, OSError):
        pass

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.dirname(HERE))

from hsfsrv import bson                      # noqa: E402
from hsfsrv import autocontrol               # noqa: E402
from hsfsrv import config as cfgmod          # noqa: E402
from hsfsrv import proto                     # noqa: E402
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


class _LegacyApp(object):
    """无 press_mpa 方法的假 app（老测试夹具形状，走 AutoContext 旧路径）。"""

    def __init__(self, app):
        self.analog = app.analog
        self.cfg = app.cfg


def _rig(basedir):
    """假设备业务层 + 可落盘的 cfg（照 test_protect 的 _rig 口径）。"""
    cfg = cfgmod.Config()
    cfg.resolve_paths(basedir)
    cfg.config_path = os.path.join(basedir, "cfg", "x.json")
    cfg.users_path = os.path.join(basedir, "cfg", "hsf_users.json")
    os.makedirs(os.path.join(basedir, "cfg"), exist_ok=True)
    cfg.port = 0
    cfg.enable_serial = False
    business = build_fake_app(cfg, log=lambda _m: None)
    return business, cfg


def _set_raw(app, ch, mv):
    app.analog.raw[ch] = int(mv)
    app.analog.valid[ch] = True


def _near(a, b, tol=0.002):
    return a is not None and abs(float(a) - b) < tol


def main():
    basedir = tempfile.mkdtemp(prefix="hsf_press_src_")
    try:
        # ---- P1 proto 常量 ----
        print("\n[P1] proto 常量")
        check("P1 键名/取值域/缺省逐值",
              proto.CFGK_PRESS_SOURCE == "pressSource"
              and proto.PRESS_SOURCE_ANALOG == "analog"
              and proto.PRESS_SOURCE_DIFFERENCE == "difference"
              and proto.PRESS_SOURCE_DEF == "analog"
              and proto.PRESS_SOURCE_IDS
              == ("analog", "difference"),
              "ids=%r def=%r" % (proto.PRESS_SOURCE_IDS,
                                 proto.PRESS_SOURCE_DEF))

        # ---- P2 缺省 analog ----
        print("\n[P2] 缺省")
        cfg0 = cfgmod.Config()
        check("P2a 新 Config 缺省 analog", cfg0.analog.press_source
              == proto.PRESS_SOURCE_ANALOG,
              "src=%r" % (cfg0.analog.press_source,))
        check("P2b AnalogConfig 野值回落缺省",
              cfgmod.AnalogConfig(press_source="bogus").press_source
              == proto.PRESS_SOURCE_ANALOG
              and cfgmod.AnalogConfig(
                  press_source="difference").press_source == "difference")
        business, cfg = _rig(basedir)
        doc = business._config_collect_doc()
        check("P2c GET collect 文档带 pressSource=analog",
              doc.get(proto.CFGK_PRESS_SOURCE) == "analog",
              "v=%r" % (doc.get(proto.CFGK_PRESS_SOURCE),))

        # ---- P4 save 落盘往返（先做，给 P3 造文件）----
        print("\n[P4] save 落盘往返")
        cfg.analog.press_source = "difference"
        cfg.save()
        with open(cfg.config_path, "r", encoding="utf-8") as fh:
            saved = json.load(fh)
        check("P4a JSON analog 节有 press_source=difference",
              saved.get("analog", {}).get("press_source") == "difference",
              "analog.press_source=%r"
              % (saved.get("analog", {}).get("press_source"),))
        cfg2 = cfgmod.Config()
        cfg2.resolve_paths(basedir)
        cfg2.config_path = cfg.config_path
        cfg2.users_path = cfg.users_path
        cfg2.load()
        check("P4b 重载后仍 difference",
              cfg2.analog.press_source == "difference",
              "src=%r" % (cfg2.analog.press_source,))

        # ---- P3 load：生效 / 非法值回落 ----
        print("\n[P3] load")
        with open(cfg.config_path, "r", encoding="utf-8") as fh:
            doc_json = json.load(fh)
        doc_json["analog"]["press_source"] = "bogus"
        with open(cfg.config_path, "w", encoding="utf-8") as fh:
            json.dump(doc_json, fh, ensure_ascii=False)
        cfg3 = cfgmod.Config()
        cfg3.resolve_paths(basedir)
        cfg3.config_path = cfg.config_path
        cfg3.users_path = cfg.users_path
        cfg3.load()
        check("P3 非法值回落缺省 analog",
              cfg3.analog.press_source == proto.PRESS_SOURCE_ANALOG,
              "src=%r" % (cfg3.analog.press_source,))

        # ---- P5/P6 SET/GET ----
        print("\n[P5/P6] SET 与显式拒")
        business._cfg_set_collect_key(proto.CFGK_PRESS_SOURCE, "difference")
        doc = business._config_collect_doc()
        check("P5 SET difference 后 GET 回显",
              doc.get(proto.CFGK_PRESS_SOURCE) == "difference",
              "v=%r" % (doc.get(proto.CFGK_PRESS_SOURCE),))
        before = business.cfg.analog.press_source
        for bad in ("bad", None, 123):
            try:
                business._cfg_set_collect_key(
                    proto.CFGK_PRESS_SOURCE, bad)
                check("P6 非法值被拒（%r）" % (bad,), False, "未抛异常")
            except ValueError:
                check("P6 非法值被拒（%r）" % (bad,), True)
        check("P6b 被拒后 cfg 不变",
              business.cfg.analog.press_source == before,
              "src=%r" % (business.cfg.analog.press_source,))

        # ---- P7 press_value_note 取数 ----
        print("\n[P7] press_value_note")
        _set_raw(business, 0, 4482)     # 压差计 CH0：18.0mA → 0.875 MPa
        _set_raw(business, 2, 2000)     # 压力1 CH2：8.032mA → 0.252 MPa
        _set_raw(business, 3, 3000)     # 压力2 CH3：12.048mA → 0.503 MPa
        business.cfg.analog.press_source = "difference"
        value, note = business.press_value_note()
        check("P7a difference = 压力1−压力2（-0.251）",
              _near(value, 0.252 - 0.503) and note == "",
              "v=%r note=%r" % (value, note))
        business.analog.valid[3] = False
        value, note = business.press_value_note()
        check("P7b 任一路读不到 → (None, '')",
              value is None and note == "",
              "v=%r note=%r" % (value, note))
        business.analog.valid[3] = True
        business.cfg.analog.press_source = "analog"
        value, note = business.press_value_note()
        check("P7c analog 走压差计通道（0.875）",
              _near(value, 0.875) and note == "",
              "v=%r note=%r" % (value, note))

        # ---- P8 AutoContext 委托 ----
        print("\n[P8] AutoContext.press_mpa 委托")
        business.cfg.analog.press_source = "difference"
        ctx = autocontrol.AutoContext(business, log=lambda _m: None)
        check("P8a 委托 app（difference 口径）",
              _near(ctx.press_mpa(), 0.252 - 0.503),
              "v=%r" % (ctx.press_mpa(),))
        ctx_legacy = autocontrol.AutoContext(
            _LegacyApp(business), log=lambda _m: None)
        check("P8b 无 press_mpa 的假 app 走老按名查表（0.875）",
              _near(ctx_legacy.press_mpa(), 0.875),
              "v=%r" % (ctx_legacy.press_mpa(),))
        business.cfg.analog.press_source = "analog"

        # ---- P9 encode_analog 快照键 ----
        print("\n[P9] encode_analog")
        business.cfg.analog.press_source = "difference"
        doc = bson.decode(business.encode_analog(business.analog))
        check("P9a dpSrc/dpLo/dpHi 在，dp=-251（×1000 定点）",
              doc.get(proto.KEY_DP_SOURCE) == "difference"
              and doc.get(proto.KEY_DP_LO) == 0
              and doc.get(proto.KEY_DP_HI) == 1000
              and doc.get(proto.KEY_DP) == int(round(
                  (0.252 - 0.503) * 1000.0)),
              "dp=%r dpSrc=%r" % (doc.get(proto.KEY_DP),
                                  doc.get(proto.KEY_DP_SOURCE)))
        check("P9b 正常读数无 dpNote（空说明不发）",
              proto.KEY_DP_NOTE not in doc,
              "keys=%r" % (sorted(k for k in doc if k.startswith("dp")),))
        business.analog.valid[3] = False
        doc = bson.decode(business.encode_analog(business.analog))
        check("P9c 读不到 → 无 dp 键（缺键=无数据，元数据仍在）",
              proto.KEY_DP not in doc
              and doc.get(proto.KEY_DP_SOURCE) == "difference"
              and proto.KEY_DP_LO in doc and proto.KEY_DP_HI in doc,
              "keys=%r" % (sorted(k for k in doc if k.startswith("dp")),))
        business.analog.valid[3] = True
        business.cfg.analog.press_source = "analog"

        # ---- P10 _history_snapshot 按来源 ----
        print("\n[P10] _history_snapshot")
        business.cfg.analog.press_source = "difference"
        row = business._history_snapshot()
        check("P10a difference 源进历史（-0.251，备注空串）",
              _near(row.get("press_mpa"), 0.252 - 0.503)
              and row.get("press_note") == "",
              "press_mpa=%r" % (row.get("press_mpa"),))
        business.analog.valid[3] = False
        row = business._history_snapshot()
        check("P10b 读不到 → 历史无 press_mpa（NULL，不是 0）",
              "press_mpa" not in row,
              "keys=%r" % (sorted(k for k in row if "press" in k),))
        business.analog.valid[3] = True
        business.cfg.analog.press_source = "analog"
        row = business._history_snapshot()
        check("P10c analog 源进历史（压差计 0.875）",
              _near(row.get("press_mpa"), 0.875),
              "press_mpa=%r" % (row.get("press_mpa"),))
    finally:
        shutil.rmtree(basedir, ignore_errors=True)

    print("=" * 62)
    print("  汇总：PASS %d / FAIL %d" % (PASS, FAIL))
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
