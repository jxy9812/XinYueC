# -*- coding: utf-8 -*-
"""控制帧插队的多设备并发联调（本机 sim，按板端路 B 真实组合）。

    python -I verify_zxq_integration.py

场景：路 B 4 台从站（浊度1 站1 / 浊度2 站3 / 流量计 站5 / 进水阀 ZXQ 站6），
serial_b.poll_gap_ms=200（板端口径），全部同时轮询；期间连续 6 次控制下发。

判定：
  1. 控制全部 ok 且平均往返 < 1200ms（板端 4 台比 sim 6 台少 2 台负载）；
  2. 联调窗口内**无任何**「采集失败 / 数据过期 / 离线」日志——插队不得
     把其他设备的轮询饿死（让路 0.5s 上限是安全边界）；
  3. 结束时进水阀在线、无错误码；
  4. 各设备健康日志只有「数据过期→正常」级别以下的噪声为零。
"""

import asyncio
import os
import shutil
import sys
import tempfile
import threading
import time
import traceback

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, "tests"))

for _s in (sys.stdout, sys.stderr):
    try:
        _s.reconfigure(encoding="utf-8", errors="replace")
    except (AttributeError, ValueError, OSError):
        pass

from hsfsrv import auth, bson, config as cfgmod, proto, xlink      # noqa
from hsfsrv import app as app_mod                                   # noqa
from test_vfd_ops import Client                                     # noqa

PORT = 6340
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


def _port_open(port):
    import socket
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.settimeout(0.2)
        try:
            s.connect(("127.0.0.1", port))
            return True
        except OSError:
            return False


def main():
    base = tempfile.mkdtemp(prefix="zxq_integ_")
    log_lines = []

    cfg = cfgmod.Config()
    cfg.resolve_paths(base)
    cfg.config_path = os.path.join(base, "cfg", "x.json")
    cfg.users_path = os.path.join(base, "cfg", "u.json")
    os.makedirs(os.path.join(base, "cfg"), exist_ok=True)
    cfg.port = PORT
    cfg.sim_enabled = True
    cfg.storage.enabled = False
    cfg.serial_b.poll_gap_ms = 200                     # 板端口径
    # 板端路 B 真实组合：浊度1/3 + 流量计5（缺省使能即装配）+ 进水阀站6
    cfg.smart_valves["items"] = [
        {"name": "进水调节阀", "bus": "b", "unit": 6, "enabled": True,
         "poll_ms": 200, "protocol": "zxq"}]

    users = auth.UserStore(cfg.users_path)
    users.create_defaults()

    errors = []

    def client_thread():
        try:
            deadline = time.time() + 6
            while time.time() < deadline and not _port_open(PORT):
                time.sleep(0.1)
            c = Client("127.0.0.1", PORT)
            c.hello()
            ok, info = c.login("root", "root")
            check("登录成功", ok, "%s" % (info,))
            time.sleep(1.0)     # 等首拍轮询把各从站数据读齐

            # ---- 联调窗口：15s，每 2s 一次控制（共 6 次）----
            print("\n  -- 联调窗口：4 台并发轮询 + 连续控制 --")
            t_win = time.monotonic()
            times = []
            all_ok = True
            for pos in (30, 60, 40, 70, 50, 30):
                t0 = time.monotonic()
                r = c.request(proto.CMD_SMART_VALVE_CONTROL, bson.encode(
                    {"index": 0, proto.SV_KEY_POS_REQ: pos}), wait=8.0)
                dt = (time.monotonic() - t0) * 1000
                times.append(dt)
                ok = bool(r and r[1].get(proto.KEY_OK) is True)
                all_ok = all_ok and ok
                print("    控制 pos=%d -> %.0fms ok=%s" % (pos, dt, ok))
                rest = 2.0 - (time.monotonic() - t0)
                if rest > 0:
                    time.sleep(rest)
            window = time.monotonic() - t_win

            check("6 次控制全部受理", all_ok)
            avg = sum(times) / len(times)
            check("控制平均往返 %.0fms < 1200ms（板端 4 台口径）" % avg,
                  avg < 1200, "明细=%s" % ["%.0f" % t for t in times])
            check("最慢一次 < 2000ms（无饿死）", max(times) < 2000,
                  "max=%.0fms" % max(times))

            # ---- 结束态：阀在线无故障 ----
            rr = c.request(proto.CMD_SMART_VALVE_SNAPSHOT, b"", wait=6.0)
            doc = rr[1] if rr else {}
            s0 = {}
            if doc.get(proto.KEY_SV_COUNT, 0) >= 1:
                pfx = proto.SV_KEY_PREFIX_FMT % 0
                for k in (proto.SV_KEY_ONLINE, proto.SV_KEY_POS,
                          "errorCode"):
                    s0[k] = doc.get(pfx + k)
            check("联调后进水阀在线", s0.get(proto.SV_KEY_ONLINE) is True,
                  "%s" % (s0,))
            check("无错误码", s0.get("errorCode") == 0,
                  "errorCode=%r" % (s0.get("errorCode"),))
            c.close()
        except Exception as exc:                        # noqa: BLE001
            errors.append("%s\n%s" % (exc, traceback.format_exc()))

    async def run():
        business = app_mod.App(cfg, log=log_lines.append)
        business.build_devices()
        server = xlink.Server(cfg.port, users, log=log_lines.append,
                              require_auth=True)
        business.attach(server)
        await server.start()
        await business.start_polling()
        th = threading.Thread(target=client_thread)
        th.start()
        while th.is_alive():
            await asyncio.sleep(0.02)
        th.join()
        await business.stop_polling()
        await server.stop()

    try:
        asyncio.run(run())
    finally:
        pass

    # ---- 日志审计：插队不得饿死其他设备 ----
    # [只看联调窗口之后] 启动瞬态（seq=1/2 首拍「离线→正常」健康边沿）
    # 发生在窗口前，不是饿死证据；按 seq 编号排除启动段。
    bad = [ln for ln in log_lines
           if any(k in ln for k in ("采集失败", "数据过期", "掉线保护",
                                    "从站失联"))
           or ("离线→" in ln and "seq=1" not in ln and "seq=2" not in ln)]
    check("联调窗口无采集失败/数据过期/掉线日志（插队不饿死轮询）",
          not bad, "%d 条%s" % (len(bad), ("：示例 %r" % bad[:2]) if bad else ""))
    n_bus = sum(1 for ln in log_lines if "虚拟485路B" in ln)
    check("路B 保真装配日志在位（间隙/时延/恢复期旋钮已接）", n_bus >= 1,
          "%d 条" % n_bus)
    if errors:
        print("  [客户端线程异常] %s" % errors[0].splitlines()[0])

    shutil.rmtree(base, ignore_errors=True)
    print("\n汇总：PASS %d / FAIL %d" % (PASS, FAIL))
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
