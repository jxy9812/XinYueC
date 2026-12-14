#!/bin/bash
echo "=== 1. 服务状态 ==="
systemctl is-active hsfserverpy hsfwebui hsfclientpy
echo
echo "=== 2. hsfwebui 进程/端口 ==="
ss -tlnp 2>/dev/null | grep -E "8080|6100" | head -5
echo
echo "=== 3. webui 最近日志（错误）==="
journalctl -u hsfwebui --no-pager -n 40 2>/dev/null | tail -30
echo
echo "=== 4. 主界面 HTML 拉取（前 20 行）==="
curl -s -m 5 http://127.0.0.1:8080/ | head -20
echo
echo "=== 5. 首页静态 JS 可达性 ==="
curl -s -o /dev/null -w "page00_home.js -> %{http_code} (%{size_download}B)\n" -m 5 http://127.0.0.1:8080/static/js/pages/page00_home.js
curl -s -o /dev/null -w "main.js -> %{http_code} (%{size_download}B)\n" -m 5 http://127.0.0.1:8080/static/js/main.js
echo
echo "=== 6. 首页数据 API（无登录直拉）==="
curl -s -m 5 http://127.0.0.1:8080/api/home | head -c 400
echo
