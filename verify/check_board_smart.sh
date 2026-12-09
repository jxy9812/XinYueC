#!/bin/bash
echo "=== 1. 6100 监听 ==="
ss -tln | grep 6100 || echo "无监听"
echo "=== 2. 服务单元 ==="
systemctl status hsfserverpy --no-pager 2>/dev/null | head -8
echo "=== 3. 板上 smart_valves 节 ==="
BASE=$(systemctl show hsfserverpy -p WorkingDirectory --value 2>/dev/null)
echo "WorkingDirectory=$BASE"
if [ -n "$BASE" ] && [ -f "$BASE/cfg/hsf_server_py.json" ]; then
  python3 -c "
import json
d=json.load(open('$BASE/cfg/hsf_server_py.json',encoding='utf-8'))
sv=d.get('smart_valves',{})
print('smart_valves.enabled=',sv.get('enabled'))
for it in sv.get('items',[]): print('item=',it)
print('serial_b=',d.get('serial_b'))
print('collect.serialPorts=',d.get('collect',{}).get('serialPorts'))
"
else
  echo "找不到 cfg，列出候选："
  find /root /home -name hsf_server_py.json 2>/dev/null | head -10
fi
echo "=== 4. 最近日志里的智能调节阀 ==="
journalctl -u hsfserverpy --no-pager -n 300 2>/dev/null | grep -i -E "智能|smart|zxq|调节阀|ttyS4" | tail -25
