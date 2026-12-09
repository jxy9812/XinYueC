# -*- coding: utf-8 -*-
"""加药调节阀（RS485 比例调节阀）地址/波特率恢复工具。

【危险操作，只做现场恢复用】
改错地址或波特率 = 设备从总线上"消失"（服务端按旧配置找不到它），
只能拿本工具或厂家面板救回来。**不进客户端界面**（2026-12-04 定案）。

协议口径（docs：MODBUS RTU 协议 V1.3，out/pdf_dosing/dosing_valve.pdf）：
  · 写设备地址 = 自定义 FC20：
      [当前地址/FF 广播][0x20][保留 4B: 00 20 00 01][02][新地址 2B 大端][CRC]
    应答 = [新地址][0x20][新地址 2B][02][CRC]（回显新地址）。
    地址范围 0~254（0=默认，255=广播）。
  · 改波特率 = 自定义 FC30（32 位大端码）：
      [当前地址/FF 广播][0x30][保留 4B: 00 30 00 01][04][波特率 4B 大端][CRC]
    支持档位：1200/2400/4800/9600/19200/38400/57600/115200。
    应答 = [当前地址][0x30][确认 6B][CRC]。
  · 探活 = FC03 读 0x0003 ×1（当前位置，0~9000）。

用法（在 HighSpeedFilter/ 下）：
    python server_py/tools/dosing_valve_addr.py COM17 8              # 探活
    python server_py/tools/dosing_valve_addr.py COM17 8 --set-addr 9
    python server_py/tools/dosing_valve_addr.py COM17 8 --set-baud 19200
    # 设备地址/波特率已改乱、不知道当前值时，用广播 FF 逐台救：
    python server_py/tools/dosing_valve_addr.py COM17 FF --set-addr 8
"""
import argparse
import struct
import sys
import time

sys.stdout.reconfigure(encoding="utf-8", errors="replace")
sys.path.insert(0, r"F:\Code\CMake\XinYueC\HighSpeedFilter\server_py")

from hsfsrv import modbus  # noqa: E402

#: FC30 波特率档位（协议 V1.3 §功能举例 6；其它值设备不认）。
BAUD_CODES = (1200, 2400, 4800, 9600, 19200, 38400, 57600, 115200)


async def raw_write(master, unit, fc, reserved_hi, payload):
    """发一帧自定义 FC20/FC30（保留参数 + 定长载荷），返回应答原始字节。"""
    body = bytes([unit, fc]) + struct.pack(">HH", reserved_hi, 1) + payload
    async with master._lock:
        # [_transact 只认 5/6/16 的写应答] 自定义码走原始收发：读到静默
        # 即回（应答格式短且以静默分隔，与读应答同款解析不适用——直接
        # 展示原始字节让人眼核对，不假成功）。
        import asyncio
        master.ensure_open()
        request = modbus.append_crc(body)
        master._flush_input()
        master._serial.write(request)
        master._serial.flush()
        deadline = asyncio.get_event_loop().time() + master.timeout
        raw = await master._read_until_idle(deadline)
        master._last_tx_end = asyncio.get_event_loop().time()
        return raw


async def ping(master, unit):
    """FC03 读当前位置 0x0003×1，探活 + 显示开度。"""
    try:
        vals = await master.read(3, 0x0003, 1, unit=unit)
        raw = (vals[0] << 8) | vals[1]
        print("探活 OK：站 %d 应答，当前位置 raw=%d（%.2f°，%.1f%%）"
              % (unit, raw, raw / 100.0, raw / 90.0))
        return True
    except Exception as exc:                        # noqa: BLE001
        print("探活失败（站 %d）：%s" % (unit, exc))
        return False


async def set_addr(master, unit, new_addr):
    raw = await raw_write(master, unit, 0x20, 0x0020,
                          struct.pack(">BH", 2, new_addr))
    print("FC20 写地址 %d → 应答 %s" % (new_addr, raw.hex() or "无"))
    if raw[:1] == bytes([new_addr]) and raw[1:2] == b"\x20":
        print("设备已改到站 %d；**服务端 cfg dosing.valve.unit 要同步改**，"
              "否则下轮采集找不到它" % new_addr)
    else:
        print("!! 应答形态不像 FC20 回显——改前新地址核实一下")


async def set_baud(master, unit, baud):
    if baud not in BAUD_CODES:
        print("!! 波特率只支持 %s（协议 V1.3 档位）" % (BAUD_CODES,))
        return
    raw = await raw_write(master, unit, 0x30, 0x0030,
                          struct.pack(">BI", 4, baud))
    print("FC30 改波特率 %d → 应答 %s" % (baud, raw.hex() or "无"))
    print("改完设备立即换速——**本工具与采集端都要用新波特率重连**；"
          "服务端 cfg serial_b.baudrate 同步改（同总线其它 9600 设备"
          "不受影响的唯一前提是它们不在同一条线上）")


async def main_async(args):
    unit = int(args.unit, 0)
    master = modbus.RtuMaster(args.port, args.baud, unit, timeout=0.5,
                              retries=1, min_tx_gap_ms=200)
    try:
        if not await ping(master, unit):
            print("（先解决通信：接线/A-B 互换/站号/波特率，"
                  "实在找不到当前站号就用广播 FF 加 --set-addr）")
            return
        if args.set_addr is not None:
            if not (0 <= args.set_addr <= 254):
                print("!! 地址范围 0~254（255=广播保留）")
                return
            time.sleep(0.3)
            await set_addr(master, unit, args.set_addr)
        if args.set_baud is not None:
            time.sleep(0.3)
            await set_baud(master, unit, args.set_baud)
    finally:
        master.close()


def main():
    ap = argparse.ArgumentParser(
        description="加药调节阀 地址/波特率 恢复工具（危险操作，慎用）")
    ap.add_argument("port", help="串口（如 COM17）")
    ap.add_argument("unit", help="当前站号（十进制或 0x..；广播=FF/255）")
    ap.add_argument("--baud", type=int, default=9600,
                    help="当前波特率（缺省 9600）")
    ap.add_argument("--set-addr", type=int, default=None,
                    metavar="N", help="改设备地址（0~254）")
    ap.add_argument("--set-baud", type=int, default=None,
                    metavar="N", help="改波特率（1200~115200 档位）")
    args = ap.parse_args()
    if args.set_addr is None and args.set_baud is None:
        print("（未给 --set-addr/--set-baud，只做探活）")
    import asyncio
    asyncio.run(main_async(args))


if __name__ == "__main__":
    main()
