# -*- coding: utf-8 -*-
"""ZXQ-J-K1/M3 执行器全开/全关行程测试（现场真机，带保护与恢复）。

    python -I verify/zxq_fullstroke_test.py --port COM17 --unit 6 --baud 9600 --cycles 3

协议：0x0000 远程/本地(RW)、0x0001 实际阀位(RO)、0x0002 设定阀位(RW)、
      0x0003 错误码(RO)；FC03/06；9600 8N1；CRC 低字节在前。
阀位换算：raw = 1999 + 开度% × 10  ⇒ 0%=1999, 100%=2999。

保护：
  1. 先只读记录进入前的状态；
  2. 每轮：切远程 -> 写全开(2999) -> 等到位 -> 写全关(1999) -> 等到位；
  3. 每次轮询同时读错误码，出现非 0 立即中止并恢复；
  4. 单程超时（缺省 30s）即中止该程并记录，不无限等待；
  5. 无论正常/异常/超时，finally 一定写回原设定值 + 切回本地。
"""

import argparse
import struct
import sys
import time

sys.stdout.reconfigure(encoding="utf-8", errors="replace")

POS_ZERO = 1999
POS_FULL = 2999


def crc16(data):
    crc = 0xFFFF
    for byte in data:
        crc ^= byte
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return crc


def read_req(unit, addr, count=1):
    body = bytes([unit, 3, addr >> 8, addr & 0xFF,
                  count >> 8, count & 0xFF])
    return body + struct.pack("<H", crc16(body))


def write_req(unit, addr, value):
    body = bytes([unit, 6, addr >> 8, addr & 0xFF,
                  value >> 8, value & 0xFF])
    return body + struct.pack("<H", crc16(body))


def txrx(ser, frame, wait=0.12):
    ser.reset_input_buffer()
    ser.write(frame)
    ser.flush()
    time.sleep(wait)
    return ser.read(64)


def u16(resp):
    if len(resp) >= 7 and resp[1] == 3 and resp[2] >= 2:
        return struct.unpack(">H", resp[3:5])[0]
    return None


def write_checked(ser, unit, addr, value, label):
    resp = txrx(ser, write_req(unit, addr, value))
    ok = (len(resp) >= 8 and resp[1] == 6 and
          resp[2:4] == bytes([addr >> 8, addr & 0xFF]) and
          struct.unpack(">H", resp[4:6])[0] == value)
    print("    %-12s TX %s   RX %s  %s" %
          (label, write_req(unit, addr, value).hex(" "),
           resp.hex(" ") if resp else "(无应答)", "OK" if ok else "!! 回显不符"))
    return ok


def read_state(ser, unit):
    a = u16(txrx(ser, read_req(unit, 0x0001)))
    s = u16(txrx(ser, read_req(unit, 0x0002)))
    e = u16(txrx(ser, read_req(unit, 0x0000)))
    err = u16(txrx(ser, read_req(unit, 0x0003)))
    return (None if a is None else (a - POS_ZERO) / 10.0,
            None if s is None else (s - POS_ZERO) / 10.0,
            e, err)


def wait_for(ser, unit, target_raw, timeout, tolerance_raw=10):
    """轮询直到实际阀位接近目标，返回 (到达?, 末值raw, 错误码, 耗时秒, 轨迹)。"""
    t0 = time.monotonic()
    trace = []
    while True:
        elapsed = time.monotonic() - t0
        a = u16(txrx(ser, read_req(unit, 0x0001)))
        err = u16(txrx(ser, read_req(unit, 0x0003)))
        trace.append((elapsed, None if a is None else (a - POS_ZERO) / 10.0, err))
        if a is not None:
            print("      %.1fs  实际 %.1f%%  错误码 %s" %
                  (elapsed, (a - POS_ZERO) / 10.0,
                   "无" if err in (None, 0) else err))
        else:
            print("      %.1fs  读阀位失败" % elapsed)
        if err not in (None, 0):
            return False, a, err, elapsed, trace
        if a is not None and abs(a - target_raw) <= tolerance_raw:
            return True, a, err, elapsed, trace
        if elapsed >= timeout:
            return False, a, err, elapsed, trace
        time.sleep(0.8)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", default="COM17")
    ap.add_argument("--unit", type=int, default=6)
    ap.add_argument("--baud", type=int, default=9600)
    ap.add_argument("--cycles", type=int, default=3, help="全开+全关算一轮")
    ap.add_argument("--timeout", type=float, default=30.0, help="单程超时秒")
    args = ap.parse_args()

    import serial
    ser = serial.Serial(args.port, args.baud, bytesize=8, parity="N",
                        stopbits=1, timeout=0.4, write_timeout=1.0,
                        exclusive=True)
    print("已打开 %s @ %d 8N1（独占）" % (ser.port, ser.baudrate))

    initial = read_state(ser, args.unit)
    print("进入前状态：实际=%s%% 设定=%s%% 远程/本地=%s 错误码=%s\n" %
          tuple("无" if v is None else v for v in initial))

    if initial[0] is None:
        print("[中止] 读不到实际阀位，通信未建立。")
        ser.close()
        return 1

    failures = []
    try:
        write_checked(ser, args.unit, 0x0000, 1, "切远程")
        for cyc in range(1, args.cycles + 1):
            print("\n=== 第 %d/%d 轮：全开 100%% ===" % (cyc, args.cycles))
            if not write_checked(ser, args.unit, 0x0002, POS_FULL, "写全开"):
                failures.append("第%d轮写全开回显不符" % cyc)
                break
            ok, last, err, secs, _ = wait_for(ser, args.unit, POS_FULL, args.timeout)
            if not ok:
                failures.append("第%d轮全开未到位(err=%s,last=%s,%.1fs)" %
                                (cyc, err, last, secs))
                break
            print("  >>> 第%d轮全开到位耗时 %.1fs" % (cyc, secs))

            print("=== 第 %d/%d 轮：全关 0%% ===" % (cyc, args.cycles))
            if not write_checked(ser, args.unit, 0x0002, POS_ZERO, "写全关"):
                failures.append("第%d轮写全关回显不符" % cyc)
                break
            ok, last, err, secs, _ = wait_for(ser, args.unit, POS_ZERO, args.timeout)
            if not ok:
                failures.append("第%d轮全关未到位(err=%s,last=%s,%.1fs)" %
                                (cyc, err, last, secs))
                break
            print("  >>> 第%d轮全关到位耗时 %.1fs" % (cyc, secs))
    finally:
        print("\n=== 恢复现场状态 ===")
        if initial[1] is not None:
            raw = POS_ZERO + int(round(initial[1] * 10))
            write_checked(ser, args.unit, 0x0002, raw, "恢复设定")
        write_checked(ser, args.unit, 0x0000, 0, "切回本地")
        time.sleep(1.0)
        final = read_state(ser, args.unit)
        print("恢复后：实际=%s%% 设定=%s%% 远程/本地=%s 错误码=%s" %
              tuple("无" if v is None else v for v in final))
        ser.close()

    print("\n=== 结论 ===")
    if failures:
        for f in failures:
            print("  [异常] " + f)
        return 1
    print("  %d 轮全开/全关全部到位，无错误码，现场状态已恢复。" % args.cycles)
    return 0


if __name__ == "__main__":
    sys.exit(main())
