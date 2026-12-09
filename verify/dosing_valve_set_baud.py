# -*- coding: utf-8 -*-
"""加药调节阀（RS485 比例调节阀 / MODBUS RTU V1.3）改波特率 9600 -> 115200。

手册：F:\\1工作项目\\说明书\\MODBUS RTU 协议（V1.3）.pdf
  · 通讯格式：9600 8N1（默认），可改范围含 115200。
  · 读位置反馈：FC03 0x0001（值/100 = 角度）。
  · 读地址：FC02 0x0002。
  · 改波特率：FC30（自定义）  body = [addr][30][00 30 00 01][04][baud:4BE]
    手册示例 115200 广播帧：FF 30 00 30 00 01 04 00 01 C2 00 C6 A9。

严格前置条件（fail-closed）：
  1. COM17 在 9600 下站8 必须有**合法** FC03 0x0001 应答，才认定设备当前是 9600/站8；
  2. 用单播帧（地址8）改波特率，不广播（避免同总线其他设备被误改）；
  3. 改后立即用 115200 读同一寄存器验证；只有 115200 有合法应答才算成功。
任何一步不满足都不发写入命令 / 报告失败。
"""

import struct
import sys
import time

sys.stdout.reconfigure(encoding="utf-8", errors="replace")

PORT = "COM17"
UNIT = 8
BAUD_OLD = 9600
BAUD_NEW = 115200


def crc16(data):
    crc = 0xFFFF
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return crc


def frame(body):
    return body + struct.pack("<H", crc16(body))


def read_pos_req(unit):
    return frame(bytes([unit, 3, 0, 1, 0, 1]))


def set_baud_req(unit, baud):
    body = bytes([unit, 0x30, 0x00, 0x30, 0x00, 0x01, 0x04]) + \
        struct.pack(">I", baud)
    return frame(body)


def is_valid_pos_resp(resp, unit):
    """合法 FC03 0x0001 单寄存器应答：addr,03,02,d0,d1,crcl,crch。"""
    if len(resp) < 7:
        return False
    if resp[0] != unit or resp[1] != 3 or resp[2] != 2:
        return False
    return crc16(resp[:-2]) == struct.unpack("<H", resp[-2:])[0]


def angle(resp):
    return struct.unpack(">H", resp[3:5])[0] / 100.0


def txrx(ser, f, wait=0.25):
    ser.reset_input_buffer()
    ser.write(f)
    ser.flush()
    time.sleep(wait)
    return ser.read(64)


def open_serial(baud):
    import serial
    return serial.Serial(PORT, baud, bytesize=8, parity="N", stopbits=1,
                         timeout=0.4, write_timeout=1.0, exclusive=True)


def main():
    # ---- 步骤 1：9600 确认站8 合法通信 ----
    print("=== 步骤1：%s @9600 确认站%d ===" % (PORT, UNIT))
    ser = open_serial(BAUD_OLD)
    f = read_pos_req(UNIT)
    resp = txrx(ser, f)
    print("  TX %s" % f.hex(" ").upper())
    print("  RX %s" % (resp.hex(" ").upper() if resp else "(无应答)"))
    if not is_valid_pos_resp(resp, UNIT):
        print("  [中止] 站%d@9600 无合法应答，设备不在 9600/站8，不能盲改。"
              % UNIT)
        ser.close()
        return 1
    print("  [OK] 设备确认在 9600/站%d，当前角度 %.2f°" % (UNIT, angle(resp)))

    # ---- 步骤 2：单播改波特率 ----
    print("\n=== 步骤2：单播 FC30 改波特率 9600 -> %d ===" % BAUD_NEW)
    f = set_baud_req(UNIT, BAUD_NEW)
    print("  TX %s" % f.hex(" ").upper())
    resp = txrx(ser, f, wait=0.4)
    print("  RX %s" % (resp.hex(" ").upper() if resp else "(无应答)"))
    ser.close()
    # 应答帧可能是自定义格式，只要有一帧返回就继续验证；无应答也可能已执行
    time.sleep(0.5)

    # ---- 步骤 3：115200 验证 ----
    print("\n=== 步骤3：%s @%d 验证 ===" % (PORT, BAUD_NEW))
    ser2 = open_serial(BAUD_NEW)
    f2 = read_pos_req(UNIT)
    resp2 = txrx(ser2, f2)
    print("  TX %s" % f2.hex(" ").upper())
    print("  RX %s" % (resp2.hex(" ").upper() if resp2 else "(无应答)"))
    if is_valid_pos_resp(resp2, UNIT):
        print("  [OK] 设备在 %d 上合法应答，当前角度 %.2f° —— 改波特率成功！"
              % (BAUD_NEW, angle(resp2)))
        ser2.close()
        return 0

    print("  [注意] %d 下无合法应答，可能改波特率未生效或需断电重启。" % BAUD_NEW)
    # 回退探测：再看 9600 是否还在（若在，说明命令根本没执行）
    ser3 = open_serial(BAUD_OLD)
    resp3 = txrx(ser3, read_pos_req(UNIT))
    print("  回查9600: %s" % (resp3.hex(" ").upper() if resp3 else "(无应答)"))
    if is_valid_pos_resp(resp3, UNIT):
        print("  [失败] 设备仍在 9600，命令未生效；主站配置无需改。")
    else:
        print("  [存疑] 9600 和 115200 都无合法应答 —— 设备可能需重新上电，")
        print("         或改波特率后串口参数(校验/数据位)有变，请现场确认。")
    ser3.close()
    return 2


if __name__ == "__main__":
    sys.exit(main())
