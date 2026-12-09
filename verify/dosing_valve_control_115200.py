# -*- coding: utf-8 -*-
"""加药调节阀（比例调节阀 V1.3）改波特率后的控制验证（115200）。

    python -I verify/dosing_valve_control_115200.py

协议：FC03 0x0001 读角度（值/100=度）；FC06 0x0001 写角度（度×100）。
手册示例（地址1）：设90度 = 01 06 00 01 23 28 C1 24。

保护：小幅动作（当前角度 -10°），到位后读回，finally 一定恢复原角度。
"""

import struct
import sys
import time

sys.stdout.reconfigure(encoding="utf-8", errors="replace")

PORT = "COM17"
UNIT = 8
BAUD = 115200


def crc16(data):
    crc = 0xFFFF
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return crc


def frame(body):
    return body + struct.pack("<H", crc16(body))


def read_req():
    return frame(bytes([UNIT, 3, 0, 1, 0, 1]))


def write_angle_req(deg):
    raw = int(round(deg * 100))
    return frame(bytes([UNIT, 6, 0, 1, raw >> 8, raw & 0xFF]))


def valid(resp, fc, unit=UNIT):
    if len(resp) < 5 or resp[0] != unit or resp[1] != fc:
        return False
    return crc16(resp[:-2]) == struct.unpack("<H", resp[-2:])[0]


def read_angle(ser):
    resp = txrx(ser, read_req())
    if valid(resp, 3) and resp[2] >= 2:
        return struct.unpack(">H", resp[3:5])[0] / 100.0
    return None


def txrx(ser, f, wait=0.2):
    ser.reset_input_buffer()
    ser.write(f)
    ser.flush()
    time.sleep(wait)
    return ser.read(64)


def write_angle(ser, deg, label):
    f = write_angle_req(deg)
    resp = txrx(ser, f)
    ok = valid(resp, 6) and struct.unpack(">H", resp[4:6])[0] == int(round(deg * 100))
    print("  %-10s TX %s  RX %s  %s" %
          (label, f.hex(" ").upper(),
           resp.hex(" ").upper() if resp else "(无应答)",
           "OK" if ok else "!! 回显不符"))
    return ok


def main():
    # CRC 自测：手册示例 设90度(地址1) = 01 06 00 01 23 28 C1 24
    chk = frame(bytes([1, 6, 0, 1, 0x23, 0x28])).hex(" ").upper()
    print("CRC自测(手册设90度): %s  期望: 01 06 00 01 23 28 C1 24" % chk)
    if chk != "01 06 00 01 23 28 C1 24":
        print("[中止] CRC 算法与手册不符")
        return 1

    import serial
    ser = serial.Serial(PORT, BAUD, bytesize=8, parity="N", stopbits=1,
                        timeout=0.4, write_timeout=1.0, exclusive=True)
    print("已打开 %s @%d 8N1\n" % (PORT, BAUD))

    before = read_angle(ser)
    print("当前角度: %s°" % ("%.2f" % before if before is not None else "读取失败"))
    if before is None:
        print("[中止] 115200 下读不到角度，控制验证无法进行")
        ser.close()
        return 1

    # 温和动作：当前 -10°（90° -> 80°），不低于 10°
    target = max(10.0, before - 10.0)
    reached = None
    try:
        print("\n=== 控制测试：%.2f° -> %.2f° ===" % (before, target))
        if not write_angle(ser, target, "写目标"):
            raise RuntimeError("写目标回显不符")
        t0 = time.monotonic()
        for i in range(20):
            time.sleep(0.5)
            a = read_angle(ser)
            print("  %.1fs  实际 %.2f°" % (time.monotonic() - t0, a if a is not None else -1))
            if a is not None and abs(a - target) <= 0.5:
                reached = a
                break
    finally:
        print("\n=== 恢复原角度 %.2f° ===" % before)
        write_angle(ser, before, "恢复")
        time.sleep(1.0)
        after = read_angle(ser)
        print("恢复后角度: %s°" % ("%.2f" % after if after is not None else "读取失败"))
        ser.close()

    print("\n=== 结论 ===")
    if reached is not None:
        print("  115200 下控制验证成功：写角度后阀位跟随到 %.2f°（目标 %.2f°），已恢复。"
              % (reached, target))
        return 0
    print("  控制命令已发但阀位未到位（可能行程未完/机械卡阻），请现场确认。")
    return 2


if __name__ == "__main__":
    sys.exit(main())
