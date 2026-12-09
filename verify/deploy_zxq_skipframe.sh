#!/bin/bash
# 2026-12-09 485 控制延迟三层根修部署（板端开机后执行）。
# 改动文件：hsfsrv/{devices,modbus,virtualdev,app}.py（无 cfg 改动）。
# 部署前置：新文件已 scp 到板端 /tmp/deploy_new/ 下。
set -e
BASE=/root/Desktop/XinYueC/hsf_server_py
TS=$(date +%Y%m%d-%H%M%S)
echo "=== 1. 备份 4 个源文件 ==="
mkdir -p /tmp/hsf_bak_$TS
for f in devices modbus virtualdev app; do
  cp "$BASE/hsfsrv/$f.py" "/tmp/hsf_bak_$TS/$f.py"
done
ls -la /tmp/hsf_bak_$TS/
echo "=== 2. 停服务（先 server 后 web，client 自动重连）==="
systemctl stop hsfserverpy
systemctl stop hsfwebui 2>/dev/null || true
sleep 1
echo "=== 3. 落盘新文件 ==="
for f in devices modbus virtualdev app; do
  cp "/tmp/deploy_new/$f.py" "$BASE/hsfsrv/$f.py"
  python3 -c "import ast; ast.parse(open('$BASE/hsfsrv/$f.py',encoding='utf-8').read()); print('$f.py 语法 OK')"
done
grep -n "BUS_B_SHORT_GAP_MS" "$BASE/hsfsrv/app.py" | head -2
grep -n "_yield_to_priority" "$BASE/hsfsrv/modbus.py" | head -2
echo "=== 4. 按序起服务 ==="
systemctl start hsfserverpy
sleep 2
systemctl start hsfwebui 2>/dev/null || true
systemctl is-active hsfserverpy hsfwebui hsfclientpy
echo "=== 5. 等 20s 验证 ==="
sleep 20
journalctl -u hsfserverpy --no-pager -n 80 2>/dev/null \
  | grep -i -E "进水调节阀|智能执行器|采集失败|浊度" | tail -20
echo "=== 回滚方法（如站1 掉线）==="
echo "  systemctl stop hsfserverpy; cp /tmp/hsf_bak_$TS/*.py $BASE/hsfsrv/; systemctl start hsfserverpy"
