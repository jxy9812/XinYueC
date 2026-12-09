# -*- coding: utf-8 -*-
"""变频器 VFD 健康"数据过期↔正常"抖动的时基回归（2026-12-09 实锅）。

现场：搅拌泵健康每 1~3 秒在正常/数据过期之间抖；板端 vfd_poll_ms=400、
stale.vfd_ms=5000。根因：`VfdM512.poll()` 把 `last_ok_ms` 写成传入的
**拍首时刻**，而本拍 7 个读组串行读在慢从站上耗时 3~5s ⇒ health() 的
`now - last_ok_ms` 在 5000ms 阈值附近反复跨越 ⇒ STALE/OK 翻转。
修法：poll 完成时写**实际完成时刻**（time.monotonic），让 age 反映真实
数据年龄；阈值改读 cfg.vfd_stale_ms（不再硬编码 5000）。

[怎么跑] python tests/test_vfd_stale_timebase.py（挂 run_all 单元组）
"""

import asyncio
import os
import sys
import time

for _stream in (sys.stdout, sys.stderr):
    try:
        _stream.reconfigure(encoding="utf-8", errors="replace")
    except (AttributeError, ValueError, OSError):
        pass

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.dirname(HERE))

from hsfsrv import app as app_mod            # noqa: E402
from hsfsrv import config as cfgmod          # noqa: E402
from hsfsrv import devices                   # noqa: E402
from hsfsrv import proto                     # noqa: E402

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


class SlowMaster(object):
    """每帧耗时 FRAME_MS（模拟慢从站），返回合法寄存器值。"""

    def __init__(self, frame_ms):
        self.frame_ms = frame_ms

    async def read(self, fc, addr, count, unit=None, priority=False):
        await asyncio.sleep(self.frame_ms / 1000.0)
        # 0x3000 状态字给 1（正转）；其余给 0，避免误触发故障码
        if addr == devices.VfdM512.ADDR_STATUS:
            return [1]
        if addr == devices.VfdM512.ADDR_FAULT:
            return [0]
        return [0] * count

    async def close(self):
        pass


def _health_name(h):
    return {proto.HEALTH_OK: "OK", proto.HEALTH_STALE: "STALE",
            proto.HEALTH_OFFLINE: "OFFLINE",
            proto.HEALTH_FAULT: "FAULT"}.get(h, str(h))


async def _slow_poll_case():
    """慢从站：拍首时刻作 now_ms，poll 完成后 last_ok_ms 应是完成时刻。"""
    mm = SlowMaster(frame_ms=700)             # 7 组 ≈ 4.9s
    dev = devices.VfdM512(lambda: mm, 2)

    beat_start = int(time.monotonic() * 1000)  # 模拟 _poll_loop 的拍首
    await dev.poll(beat_start)
    done = int(time.monotonic() * 1000)

    # last_ok_ms 应接近"完成时刻"，而非拍首（两者差 ≈ 4.9s）
    age_from_start = done - beat_start
    last = dev.last_ok_ms
    check("A1 慢拍 last_ok_ms 写完成时刻（不是拍首）",
          last >= beat_start + age_from_start - 400
          and last <= done + 50,
          "beat_start=%d last=%d done=%d" % (beat_start, last, done))

    # 此时用完成后的 now 判健康，age 应远小于 5000 ⇒ 不该 STALE
    now = int(time.monotonic() * 1000)
    h, _err, online, _text = dev.health(now, 5000)
    check("A2 慢拍完成后健康不 STALE",
          _health_name(h) != "STALE",
          "health=%s age=%dms" % (_health_name(h), now - last))

    # 关键回归：连续两拍慢 poll，每拍完成后 age 都小 ⇒ health 全程不 STALE
    stale_seen = 0
    for _ in range(2):
        beat = int(time.monotonic() * 1000)
        await dev.poll(beat)
        now = int(time.monotonic() * 1000)
        h, _e, online, _t = dev.health(now, 5000)
        if _health_name(h) == "STALE":
            stale_seen += 1
    check("A3 连续慢拍健康不翻 STALE", stale_seen == 0,
          "stale_seen=%d" % stale_seen)


def _vfd_stale_cfg_case():
    """阈值读 cfg.vfd_stale_ms（现场配置生效），缺键回退基线。"""
    a = app_mod.App.__new__(app_mod.App)
    c = cfgmod.Config()
    c.vfd_stale_ms = 8000
    a.cfg = c
    check("B1 _vfd_stale_ms 读配置 8000", a._vfd_stale_ms() == 8000,
          "got=%d" % a._vfd_stale_ms())

    # 缺属性/桩对象回退硬编码基线
    class _FakeCfg(object):
        pass
    a2 = app_mod.App.__new__(app_mod.App)
    a2.cfg = _FakeCfg()
    check("B2 缺键回退 VFD_STALE_MS", a2._vfd_stale_ms()
          == app_mod.App.VFD_STALE_MS,
          "got=%d" % a2._vfd_stale_ms())


async def _main():
    await _slow_poll_case()
    _vfd_stale_cfg_case()

if __name__ == "__main__":
    asyncio.run(_main())
    print("SUBRESULT PASS %d FAIL %d" % (PASS, FAIL))
    sys.exit(1 if FAIL else 0)
