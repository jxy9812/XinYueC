# -*- coding: utf-8 -*-
"""电动球阀行程时间学习 + 进度推算回归（2026-12-10）。

[契约] 阀每次完整开/关行程到位时记耗时；动作中按「已走时间/学到的行程
时间」推算开度（progress 键 0..100），供位图动画按真实进度显示。老服务端
（无 progress 键）/未学到行程时间 ⇒ -1 ⇒ 客户端按老口径匀速动画。

    python -I tests/test_valve_travel_progress.py
"""

import sys

HERE = __file__
import os
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(HERE))))
for _s in (sys.stdout, sys.stderr):
    try:
        _s.reconfigure(encoding="utf-8", errors="replace")
    except (AttributeError, ValueError, OSError):
        pass

from hsfsrv import proto, valves  # noqa: E402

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


def make_item():
    it = valves.ValveItem(0)
    it.module = 0
    it.do = 0
    it.open_di = 0
    it.close_di = 1
    it.name = "测试阀"
    return it


def main():
    print("=" * 60)
    print("  电动球阀行程时间学习 + 进度推算回归")
    print("=" * 60)

    # A 开行程：下发→到位记耗时；未学到时进度=-1
    it = make_item()
    check("A0 未学到行程时间 ⇒ progress=-1（不编造进度）",
          it.progress_pct(1000) == -1.0)
    it.cmd_at_ms = 1000
    it.cmd_target_open = True
    it.open_cmd = True
    it.open_fb = True
    it.close_fb = False
    it.refresh_state(11000, 20000)
    check("A1 开到位 ⇒ 学到开行程 10000ms",
          it.travel_ms_open == 10000,
          "travel=%s" % it.travel_ms_open)
    check("A2 到位后 progress=100", it.progress_pct(11000) == 100.0)

    # B 动作中按进度推算（开向 0→100）
    it.open_fb = False
    it.close_fb = False
    it.cmd_at_ms = 20000
    it.cmd_target_open = True
    it.refresh_state(25000, 20000)
    check("B1 开到一半 progress=50",
          it.state == proto.HsfValveState.Moving
          and abs(it.progress_pct(25000) - 50.0) < 0.1,
          "state=%s progress=%s" % (it.state, it.progress_pct(25000)))

    # C 关行程学习 + 关向进度 100→0
    it.open_fb = False
    it.close_fb = True
    it.cmd_at_ms = 30000
    it.cmd_target_open = False
    it.refresh_state(38000, 20000)
    check("C1 关到位 ⇒ 学到关行程 8000ms",
          it.travel_ms_close == 8000,
          "travel=%s" % it.travel_ms_close)
    it.close_fb = False
    it.cmd_at_ms = 40000
    it.cmd_target_open = False
    check("C2 关到一半 progress=50",
          abs(it.progress_pct(44000) - 50.0) < 0.1,
          "progress=%s" % it.progress_pct(44000))

    # D 快照键面：progress 键只有带 now_ms 时才写；超时帧不写非法值
    bank = valves.ValveBank([], log=lambda m: None)
    bank.items = [it]
    doc = bank.to_doc(44000)
    key = "v0_" + proto.KEY_VALVE_PROGRESS
    check("D1 to_doc 带 progress 键且=50",
          key in doc and abs(doc[key] - 50.0) < 0.1,
          "%s=%r" % (key, doc.get(key)))
    doc2 = bank.to_doc()
    check("D2 to_doc(None) 不写 progress（老调用方兼容）",
          key not in doc2)

    print("\n汇总：PASS %d / FAIL %d" % (PASS, FAIL))
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
