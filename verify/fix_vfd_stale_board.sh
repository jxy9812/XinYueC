#!/bin/bash
# 板端止血：变频器实际 ~6s 一拍，但 stale=5000 ⇒ 每拍都"数据过期/正常"抖。
# 把 vfd stale 调到 15000（>2×实际周期），其它不动。
set -e
CFG=/root/Desktop/XinYueC/hsf_server_py/cfg/hsf_server_py.json
TS=$(date +%Y%m%d-%H%M%S)
cp "$CFG" "$CFG.bak-vfdstale-$TS"
echo "备份 $CFG.bak-vfdstale-$TS"
systemctl stop hsfserverpy
systemctl stop hsfwebui 2>/dev/null || true
sleep 1
python3 - <<'PY'
import json
p="/root/Desktop/XinYueC/hsf_server_py/cfg/hsf_server_py.json"
d=json.load(open(p,encoding="utf-8"))
st=d.setdefault("stale",{})
old=st.get("vfd_ms")
st["vfd_ms"]=15000
json.dump(d,open(p,"w",encoding="utf-8"),ensure_ascii=False,indent=2)
print("stale.vfd_ms %s -> 15000"%old)
PY
systemctl start hsfserverpy
sleep 2
systemctl start hsfwebui 2>/dev/null || true
systemctl is-active hsfserverpy hsfwebui
echo "=== 等 30s 看抖动是否停止 ==="
sleep 30
journalctl -u hsfserverpy --no-pager -n 40 2>/dev/null | grep -E '搅拌泵.*数据过期|搅拌泵.*正常|vfd-beat' | tail -12
