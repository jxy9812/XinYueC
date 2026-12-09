# -*- coding: utf-8 -*-
"""ZXQ 省帧改动的端到端延迟验证（本机 sim，真协议客户端）。

    python -I verify_zxq_latency.py

结构照 test_zxq_smart_valve.py §C：同一个 asyncio.run 里起真 sim 服务端，
客户端放线程跑（真 XLink 协议），避免跨 loop 关服务出错。

验证两件事：
  1. 设备层：poll 读到远程位后 set_position 只写 1 帧（原 2 帧），
     poll 读到本地位/从未 poll 仍写 2 帧（fail-closed）；
  2. 端到端：控制往返耗时应 < 500ms（省帧前理论 2 帧 × 200ms 间隙 +
     排队 → 4~5s）。
"""

import asyncio
import os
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

from hsfsrv import auth, bson, config as cfgmod, devices, proto, xlink  # noqa
from hsfsrv import app as app_mod  # noqa
from test_vfd_ops import Client  # noqa

PORT = 6313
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


class CountingMaster(object):
    def __init__(self, remote):
        self.regs = [remote, 1999, 1999, 0]
        self.writes = []

    async def read(self, function, address, count, unit=None,
                   priority=False):
        return list(self.regs)

    async def write_single(self, function, address, value, unit=None,
                           priority=False):
        self.writes.append((function, address, value))
        if function == 6 and address == 0:
            self.regs[0] = value
        if function == 6 and address == 2:
            self.regs[2] = value
        return True


def section_device_frames():
    print("1. 设备层帧数验证")
    m = CountingMaster(1)
    dev = devices.ZxqSmartValve(lambda: m, 6)
    asyncio.run(dev.poll(1000))
    n = len(m.writes)
    asyncio.run(dev.set_position(60))
    check("已在远程⇒只写目标 1 帧", m.writes[n:] == [(6, 2, 2599)],
          "%s" % (m.writes[n:],))
    m2 = CountingMaster(0)
    dev2 = devices.ZxqSmartValve(lambda: m2, 6)
    asyncio.run(dev2.poll(1000))
    n2 = len(m2.writes)
    asyncio.run(dev2.set_position(60))
    check("本地⇒写切远程+目标 2 帧",
          m2.writes[n2:] == [(6, 0, 1), (6, 2, 2599)],
          "%s" % (m2.writes[n2:],))
    m3 = CountingMaster(1)
    dev3 = devices.ZxqSmartValve(lambda: m3, 6)
    asyncio.run(dev3.set_position(60))
    check("从未 poll⇒保守写 2 帧",
          m3.writes == [(6, 0, 1), (6, 2, 2599)], "%s" % (m3.writes,))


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
    section_device_frames()

    base = tempfile.mkdtemp(prefix="zxq_lat_")
    cfg = cfgmod.Config()
    cfg.resolve_paths(base)
    cfg.config_path = os.path.join(base, "cfg", "x.json")
    cfg.users_path = os.path.join(base, "cfg", "u.json")
    os.makedirs(os.path.join(base, "cfg"), exist_ok=True)
    cfg.port = PORT
    cfg.sim_enabled = True
    cfg.storage.enabled = False
    cfg.smart_valves["items"] = [
        {"name": "进水调节阀", "bus": "b", "unit": 6,
         "enabled": True, "poll_ms": 100, "protocol": "zxq"}]
    users = auth.UserStore(cfg.users_path)
    users.create_defaults()

    errors = []

    def client_thread(port):
        try:
            deadline = time.time() + 6
            while time.time() < deadline and not _port_open(port):
                time.sleep(0.1)
            c = Client("127.0.0.1", port)
            c.hello()
            ok, info = c.login("root", "root")
            check("登录成功", ok, "%s" % (info,))
            time.sleep(1.0)   # 等首拍 poll 把远程位读到
            print("\n2. 端到端控制往返耗时（连续 5 次）")
            times = []
            for pos in (30, 40, 50, 40, 30):
                t0 = time.monotonic()
                r = c.request(proto.CMD_SMART_VALVE_CONTROL, bson.encode(
                    {"index": 0, proto.SV_KEY_POS_REQ: pos}), wait=5.0)
                dt = (time.monotonic() - t0) * 1000
                times.append(dt)
                check("控制 pos=%d 往返 %.0fms" % (pos, dt),
                      bool(r and r[1].get(proto.KEY_OK) is True)
                      and dt < 500)
                time.sleep(0.2)
            print("  往返耗时：%s" % ["%.0fms" % t for t in times])
            c.close()
        except Exception as exc:                        # noqa: BLE001
            errors.append("%s\n%s" % (exc, traceback.format_exc()))

    async def run():
        business = app_mod.App(cfg, log=lambda m: None)
        business.build_devices()
        server = xlink.Server(cfg.port, users, log=lambda m: None,
                              require_auth=True)
        business.attach(server)
        await server.start()
        await business.start_polling()
        th = threading.Thread(target=client_thread, args=(server.port,))
        th.start()
        while th.is_alive():
            await asyncio.sleep(0.02)
        th.join()
        await business.stop_polling()
        await server.stop()
        if errors:
            raise RuntimeError(errors[0])

    try:
        asyncio.run(run())
    finally:
        import shutil
        shutil.rmtree(base, ignore_errors=True)

    print("\n汇总：PASS %d / FAIL %d" % (PASS, FAIL))
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
