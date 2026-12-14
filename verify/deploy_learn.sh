#!/bin/sh
# 板端部署：阀行程进度 + 开度→流量自学习（2026-12-10）
#
# 用法（在板端执行，tar 包已 scp 到 /tmp）：
#   sh /tmp/deploy_learn.sh /tmp/hsf_learn_deploy.tgz
#
# 步骤：备份 → 解包到 /opt/hsf（保住 hsf_data.db 与 cfg/）→ 按序重启三单元。
set -e

PKG="${1:-/tmp/hsf_learn_deploy.tgz}"
BASE=/opt/hsf
STAMP=$(date +%Y%m%d-%H%M%S)

echo "== 1/4 备份 =="
mkdir -p /tmp/hsf_bak_$STAMP
for d in server_py client_py webui_py; do
  [ -d "$BASE/$d" ] && cp -a "$BASE/$d" /tmp/hsf_bak_$STAMP/ 2>/dev/null || true
done
echo "   备份到 /tmp/hsf_bak_$STAMP"

echo "== 2/4 停服务（逆序：客户端→网页→服务端）=="
systemctl stop hsfclientpy 2>/dev/null || true
systemctl stop hsfwebui 2>/dev/null || true
systemctl stop hsfserverpy 2>/dev/null || true
sleep 2
ss -tln | grep -E ':6100|:808' || echo "   端口已释放"

echo "== 3/4 解包（-k 保留 cfg/ 与 hsf_data.db）=="
cd "$BASE"
tar -xzf "$PKG" --skip-old-files 2>/dev/null || tar -xzf "$PKG"
# 清掉旧字节码（改了 proto.py 后残留 .pyc 会遮住新常量）
find "$BASE" -name '__pycache__' -type d -prune -exec rm -rf {} + 2>/dev/null || true
echo "   解包完成"

echo "== 4/4 起服务（正序：服务端→网页→客户端）=="
systemctl start hsfserverpy
sleep 4
systemctl start hsfwebui
sleep 2
systemctl start hsfclientpy
sleep 3
systemctl is-active hsfserverpy hsfwebui hsfclientpy

echo "== 复检 =="
ss -tln | grep -E ':6100|:808' || echo "!! 端口未监听"
journalctl -u hsfserverpy -n 20 --no-pager | grep -E "valveLearn|自学习|Traceback|ERROR" || true
echo "完成。库与配置未动：$(ls -la $BASE/hsf_data.db 2>/dev/null | awk '{print $5" bytes"}')"
