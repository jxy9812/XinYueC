#!/bin/bash
echo "=== 1. CPU 负载 / 内存 ==="
uptime
free -m | head -2
echo
echo "=== 2. 三个 python 进程 CPU/内存 ==="
ps -eo pid,pcpu,pmem,rss,comm,args --sort=-pcpu | grep -E 'hsfsrv|hsfweb|hsfclient|python3' | grep -v grep | head -10
echo
echo "=== 3. 进水调节阀采集周期配置 ==="
BASE=/root/Desktop/XinYueC/hsf_server_py
python3 -c "
import json
d=json.load(open('$BASE/cfg/hsf_server_py.json',encoding='utf-8'))
for it in d.get('smart_valves',{}).get('items',[]): print('smart item:',it)
print('serial_b:', d.get('serial_b'))
"
echo
echo "=== 4. 最近日志时间间隔（看采集节拍）==="
journalctl -u hsfserverpy --no-pager -n 300 2>/dev/null | grep -E '\]' | tail -30
echo
echo "=== 5. 最近 60 秒日志条数 ==="
journalctl -u hsfserverpy --since '60 seconds ago' --no-pager 2>/dev/null | wc -l
echo
echo "=== 6. 串口 ttyS3/ttyS4 是否有流量 ==="
cat /proc/tty/driver/serial 2>/dev/null | grep -E 'ttyS[34]' || true
