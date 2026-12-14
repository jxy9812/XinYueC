#!/bin/bash
# 2026-12-10 阀行程时间→进度动画 部署（板端）。
# 新文件已 scp 到 /tmp/deploy_prog/ 下（相对路径按 basename 存放）。
# 三端全部改完才一起部署，避免新旧不匹配。
set -e
SRV=/root/Desktop/XinYueC/hsf_server_py
CLI=/root/Desktop/XinYueC/hsf_client_py
WEB=/root/Desktop/XinYueC/hsf_webui
TS=$(date +%Y%m%d-%H%M%S)
echo "=== 1. 备份 ==="
for f in proto.py valves.py app.py; do cp "$SRV/hsfsrv/$f" "/tmp/srv_${f}.bak-$TS"; done
for f in proto.py model.py; do cp "$WEB/hsfweb/$f" "/tmp/web_${f}.bak-$TS"; done
cp "$WEB/hsfweb/static/js/pages/page00_home.js" "/tmp/web_page00.bak-$TS"
cp "$CLI/hsfsrv_client/widgets.py" "/tmp/cli_widgets.bak-$TS"
cp "$CLI/hsfsrv_client/pages_other.py" "/tmp/cli_pages_other.bak-$TS"
echo "备份完成 $TS"

echo "=== 2. 停服务 ==="
systemctl stop hsfserverpy
systemctl stop hsfwebui
systemctl stop hsfclientpy
sleep 1

echo "=== 3. 落盘 ==="
for f in proto.py valves.py app.py; do cp "/tmp/deploy_prog/srv_$f" "$SRV/hsfsrv/$f"; done
for f in proto.py model.py; do cp "/tmp/deploy_prog/web_$f" "$WEB/hsfweb/$f"; done
cp /tmp/deploy_prog/web_page00_home.js "$WEB/hsfweb/static/js/pages/page00_home.js"
cp /tmp/deploy_prog/cli_widgets.py "$CLI/hsfsrv_client/widgets.py"
cp /tmp/deploy_prog/cli_pages_other.py "$CLI/hsfsrv_client/pages_other.py"

echo "=== 4. 语法校验 ==="
python3 -m py_compile "$SRV/hsfsrv/proto.py" "$SRV/hsfsrv/valves.py" \
  "$SRV/hsfsrv/app.py" "$WEB/hsfweb/proto.py" "$WEB/hsfweb/model.py" \
  "$CLI/hsfsrv_client/widgets.py" "$CLI/hsfsrv_client/pages_other.py"
grep -c "KEY_VALVE_PROGRESS" "$SRV/hsfsrv/valves.py"
grep -c "progress_pct" "$CLI/hsfsrv_client/widgets.py" || true

echo "=== 5. 按序起服务 ==="
systemctl start hsfserverpy
sleep 2
systemctl start hsfwebui
systemctl start hsfclientpy
sleep 6
systemctl is-active hsfserverpy hsfwebui hsfclientpy

echo "=== 6. 复验 ==="
curl -s -m 5 'http://127.0.0.1:8080/js/pages/page00_home.js' | grep -c 'valve progress\|行程时间'
journalctl -u hsfclientpy --no-pager -n 12 2>/dev/null | grep -iE 'Traceback|Error' | tail -3 || echo '客户端无异常'
journalctl -u hsfserverpy --no-pager -n 20 2>/dev/null | grep -iE 'Traceback|Error' | tail -3 || echo '服务端无异常'
echo "=== 回滚：把 /tmp/*_$TS 对应文件 cp 回去后重启三服务 ==="
