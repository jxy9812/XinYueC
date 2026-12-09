#!/bin/bash
set -e
BASE=/root/Desktop/XinYueC/hsf_server_py
CFG=$BASE/cfg/hsf_server_py.json
echo "=== 1. 备份 cfg ==="
cp "$CFG" "$CFG.bak-protocol-$(date +%Y%m%d-%H%M%S)"
ls -la "$CFG".bak-protocol-* | tail -3

echo "=== 2. 停服务（hsfserverpy + hsfwebui，先停再改避免 save 覆盖）==="
systemctl stop hsfserverpy || true
systemctl stop hsfwebui 2>/dev/null || true
sleep 1
systemctl is-active hsfserverpy || true

echo "=== 3. 改 cfg：进水调节阀 item 加 protocol=zxq ==="
python3 - << 'PYEOF'
import json
p = "/root/Desktop/XinYueC/hsf_server_py/cfg/hsf_server_py.json"
d = json.load(open(p, encoding="utf-8"))
items = d.get("smart_valves", {}).get("items", [])
changed = 0
for it in items:
    if it.get("name") == "进水调节阀" or it.get("unit") == 6:
        if it.get("protocol") != "zxq":
            it["protocol"] = "zxq"
            changed += 1
        print("item:", it)
if not changed:
    print("（已是 zxq 或未找到目标，未改动）")
json.dump(d, open(p, "w", encoding="utf-8"), ensure_ascii=False, indent=2)
PYEOF

echo "=== 4. 回读确认 ==="
python3 -c "
import json
d=json.load(open('$CFG',encoding='utf-8'))
for it in d['smart_valves']['items']: print(it)
"

echo "=== 5. 按序起服务（先 server 后 web）==="
systemctl start hsfserverpy
sleep 2
systemctl start hsfwebui 2>/dev/null || true
systemctl is-active hsfserverpy
echo "=== 6. 等 15s 看日志 ==="
sleep 15
journalctl -u hsfserverpy --no-pager -n 60 | grep -i -E "智能|smart|zxq|调节阀|ttyS4|采集失败" | tail -25
