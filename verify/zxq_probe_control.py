# -*- coding: utf-8 -*-
"""ZXQ-J-K1/M3 精小型内置模块（U5 菜单）485 探测 + 控制。

    python -I verify/zxq_probe_control.py --port COM17 --unit 6 --baud 9600
    python -I verify/zxq_probe_control.py --port COM17 --unit 6 --baud 9600 --control

协议来源：F:\\1工作项目\\说明书\\ZXQ-modbus通讯说明-202006 加接线图.docx
  0x0000 远程/本地  RW  (!=0 远程, 0 本地；上电默认本地)
  0x0001 实际阀位   RO  (读值 - 1999 = 实际阀位，单位 0.1%)
  0x0002 设定阀位   RW  (写值 = 实际阀位 + 1999)
  0x0003 错误代码   RO
  FC03 读 / FC06 写；9600 8N1；CRC 低字节在前。
"""

import argparse
import struct
import sys
import time

sys.stdout.reconfigure(encoding="utf-8", errors="replace")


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


def txrx(ser, frame, label, wait=0.35):
    ser.reset_input_buffer()
    ser.write(frame)
    ser.flush()
    time.sleep(wait)
    resp = ser.read(64)
    print("  %-14s TX %s" % (label, frame.hex(" ")))
    if resp:
        print("  %-14s RX %s" % ("", resp.hex(" ")))
    else:
        print("  %-14s RX (无应答)" % "")
    return resp


def u16_from_fc03(resp):
    """FC03 单寄存器应答 -> 值；失败返回 None。"""
    if len(resp) >= 7 and resp[1] == 3 and resp[2] >= 2:
        return struct.unpack(">H", resp[3:5])[0]
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", default="COM17")
    ap.add_argument("--unit", type=int, default=6)
    ap.add_argument("--baud", type=int, default=9600)
    ap.add_argument("--control", action="store_true",
                    help="执行控制测试（切远程 + 设阀位），完毕写回原设定值")
    ap.add_argument("--target", type=float, default=None,
                    help="控制目标开度 %%（0~100）；缺省自动选一个与当前不同的值")
    args = ap.parse_args()

    import serial
    ser = serial.Serial(args.port, args.baud, bytesize=8, parity="N",
                        stopbits=1, timeout=0.4, write_timeout=1.0,
                        exclusive=True)
    print("已打开 %s @ %d 8N1（独占）\n" % (ser.port, ser.baudrate))

    # ---- 只读探测 ----
    print("=== 只读探测 ===")
    r_remote = txrx(ser, read_req(args.unit, 0x0000), "读远程/本地")
    r_actual = txrx(ser, read_req(args.unit, 0x0001), "读实际阀位")
    r_setting = txrx(ser, read_req(args.unit, 0x0002), "读设定阀位")
    r_err = txrx(ser, read_req(args.unit, 0x0003), "读错误码")

    actual_raw = u16_from_fc03(r_actual)
    setting_raw = u16_from_fc03(r_setting)
    err_raw = u16_from_fc03(r_err)
    if actual_raw is None:
        print("\n[结论] 站号 %d @ %d 无应答或应答非法：通信未建立，跳过控制。"
              % (args.unit, args.baud))
        ser.close()
        return 1

    actual_pct = (actual_raw - 1999) / 10.0
    setting_pct = ((setting_raw - 1999) / 10.0) if setting_raw is not None else None
    print("\n  实际阀位 = %d -> %.1f%%" % (actual_raw, actual_pct))
    if setting_pct is not None:
        print("  设定阀位 = %d -> %.1f%%" % (setting_raw, setting_pct))
    print("  错误代码 = %s" % ("无" if err_raw in (None, 0) else err_raw))

    if not args.control:
        ser.close()
        return 0

    # ---- 控制测试 ----
    print("\n=== 控制测试 ===")
    # 1) 切远程（0x0000 != 0）
    txrx(ser, write_req(args.unit, 0x0000, 1), "切远程")

    # 2) 选一个与当前不同的目标，设阀位
    if args.target is not None:
        target = args.target
    else:
        # 温和验证：相对当前值小幅移动 8%，避免对现场工艺造成冲击
        target = (actual_pct - 8.0) if actual_pct > 20.0 else (actual_pct + 8.0)
        target = max(0.0, min(100.0, target))
    target_raw = 1999 + int(round(target * 10))
    print("  目标开度 %.1f%% -> 写值 %d (0x%04X)" %
          (target, target_raw, target_raw))
    w = txrx(ser, write_req(args.unit, 0x0002, target_raw), "设阀位")

    # 3) 多次采样看阀位是否朝目标移动（真机行程约 9s，别只等 3s）
    after_pct = None
    for i in range(6):
        time.sleep(2.0)
        r_after = txrx(ser, read_req(args.unit, 0x0001), "读回阀位%d" % (i + 1))
        after_raw = u16_from_fc03(r_after)
        after_pct = ((after_raw - 1999) / 10.0) if after_raw is not None else None
        print("    -> 实际阀位 %s（目标 %.1f%%）" %
              ("%.1f%%" % after_pct if after_pct is not None else "读取失败",
               target))
        if after_pct is not None and abs(after_pct - target) <= 0.5:
            break

    # 4) 恢复现场原状：原设定值 + 切回本地（上电默认本地，别留下远程态）
    if setting_raw is not None:
        print("  恢复原设定值 %.1f%% ..." % setting_pct)
        txrx(ser, write_req(args.unit, 0x0002, setting_raw), "恢复设定")
    print("  切回本地状态 ...")
    txrx(ser, write_req(args.unit, 0x0000, 0), "切本地")

    ser.close()
    return 0 if w else 1


if __name__ == "__main__":
    sys.exit(main())
