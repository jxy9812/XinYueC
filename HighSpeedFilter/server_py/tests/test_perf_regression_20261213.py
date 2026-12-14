#!/usr/bin/env python
# -*- coding: utf-8 -*-
"""性能回归锁（2026-12-13）：C 健康编码复用 / ready 节流 / 掉线同拍缓存。

纯单元，不启服务。直接构造假 App 对象验证三个优化的语义与存在性。
跑法：python tests/test_perf_regression_20261213.py
"""
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from hsfsrv import app as app_mod  # noqa: E402

PASS = 0
FAIL = 0


def check(name, cond, detail=""):
    global PASS, FAIL
    if cond:
        PASS += 1
        print("  PASS  %s %s" % (name, detail))
    else:
        FAIL += 1
        print("  FAIL  %s %s" % (name, detail))


class FakeEntry(object):
    def __init__(self, i):
        self.name = "d%d" % i
        self.kind = 1
        self.side = 0
        self.health = 0
        self.text = ""
        self.addr = ""
        self.error = 0
        self.online = True
        self.run_state = 0
        self.disabled = False


class FakeApp(object):
    """只带 encode_health / _dg 缓存所需最小面。"""
    encode_health = app_mod.App.encode_health
    _dg_offline_cached = app_mod.App._dg_offline_cached

    def __init__(self):
        self._health_seq = 1
        self._collect_calls = 0
        self._dg_calls = 0
        self._dg_now_cache = None

    def _now_ms(self):
        return int(time.time() * 1000)

    def collect_health(self, now):
        self._collect_calls += 1
        return [FakeEntry(i) for i in range(12)]

    def _dg_offline_now(self, now):
        self._dg_calls += 1
        return {"vfd": False, "valve1": False}


def main():
    a = FakeApp()

    # ---- C: encode_health 复用传入 entries，不再 collect ----
    entries = [FakeEntry(i) for i in range(12)]
    a.encode_health(entries)
    check("encode_health(entries) 不重复 collect_health",
          a._collect_calls == 0, "实际 %d" % a._collect_calls)
    a.encode_health()
    check("encode_health() 无参仍现采（向后兼容）",
          a._collect_calls == 1, "实际 %d" % a._collect_calls)

    # ---- B: 本拍缓存命中才复用，未命中/跨拍一律现算 ----
    t = a._now_ms()
    a._dg_now_cache = (t, {"vfd": False})  # 模拟 __call__ 开头预热
    check("同拍命中缓存不实算",
          a._dg_offline_cached(t) == {"vfd": False} and a._dg_calls == 0,
          "调用 %d 次" % a._dg_calls)
    a._dg_offline_cached(t + 100)         # 跨拍 ⇒ 现算（不写缓存）
    check("跨拍现算（缓存未命中）", a._dg_calls == 1,
          "调用 %d 次" % a._dg_calls)
    a._dg_offline_cached(t + 100)         # 仍未命中 ⇒ 再现算
    check("未命中不写缓存（不跨调用污染）", a._dg_calls == 2,
          "调用 %d 次" % a._dg_calls)

    # ---- A 已由 B 覆盖：ready 每拍现算，但 start_preconditions 最重的
    #      掉线全遍历命中同拍缓存 ⇒ 只算一次。曾在 ready 上加 500ms
    #      PushGate 节流，导致"设备恢复后启动灯要立即亮"语义延迟 +
    #      test_device_guard F4 红（test_units 里 lambda 桩也踩签名变化）
    #      ⇒ 已撤销节流，保留每拍现算 + B 缓存。此处不再断言 gate。
    # 读真实源码断言 ready 块撤销了时间节流（对 FakeApp 做 hasattr 是假绿）
    src = open(os.path.join(os.path.dirname(os.path.abspath(__file__)),
                            "..", "hsfsrv", "app.py"), encoding="utf-8").read()
    check("A 撤销时间节流（源码 ready 块无 gate）",
          "_button_ready_gate" not in src and "_button_ready_last" not in src)

    print("\n性能回归锁：PASS %d / FAIL %d" % (PASS, FAIL))
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
