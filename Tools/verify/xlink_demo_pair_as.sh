#!/bin/bash
# XLink 实战案例双进程联调（ASan 版驱动）。
# 用法: xlink_demo_pair_as.sh
# env : REPO        仓库根（缺省 /home/xinyue/Code/XinYueC）
#       XLINK_BIN   被测 ASan 二进制
#                   （缺省 $REPO/out/asan1109/bin/XinYueC_Static）
#       OUT_DIR     日志/产物根（缺省 /tmp/three_1212/xlink_pair）
#       RUN_CWD     两个进程的工作目录（缺省 $REPO/bin；demo 的沙箱/
#                   临时文件都落在这里）
#       PORT        监听端口（缺省 45200 = XLinkDemo.h 的编译期缺省；
#                   代码不吃环境变量端口，这里只用于预检/等待）
# 流程: 起 `--test xlink-demo-server` -> 等端口的监听 + 启动日志 ->
#       跑 `--test xlink-demo-client` -> 等 server 自行回收退出 -> 收尸 ->
#       两端日志 grep `SUMMARY: AddressSanitizer`（含 LSan 泄漏报告）。
# 退出码: 0=两端退出码 0 且无 ASan 报告；1=任一项失败。
# 注意: 只 kill 本脚本自己起的 PID，不碰别人占端口的进程。

set -u

REPO="${REPO:-/home/xinyue/Code/XinYueC}"
BIN="${XLINK_BIN:-${BIN:-$REPO/out/asan1109/bin/XinYueC_Static}}"
OUT="${OUT_DIR:-/tmp/three_1212/xlink_pair}"
RUN_CWD="${RUN_CWD:-$REPO/bin}"
PORT="${PORT:-45200}"
SERVER_START_WAIT_SEC="${SERVER_START_WAIT_SEC:-30}"
CLIENT_TIMEOUT_SEC="${CLIENT_TIMEOUT_SEC:-120}"
SERVER_EXIT_WAIT_SEC="${SERVER_EXIT_WAIT_SEC:-40}"
export ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=1:halt_on_error=1}"

SERVER_LOG="$OUT/server.log"
CLIENT_LOG="$OUT/client.log"
SERVER_PID=""
DRIVER_FAIL=0

info() { echo "[xlink-pair-as] $*"; }
fail() { echo "[xlink-pair-as][FAIL] $*"; DRIVER_FAIL=1; }

cleanup() {
    # 只清理本脚本起的进程（server 未退时）与其会话组内的残留。
    if [ -n "$SERVER_PID" ] && kill -0 "$SERVER_PID" 2>/dev/null; then
        kill -9 "$SERVER_PID" 2>/dev/null
        wait "$SERVER_PID" 2>/dev/null
    fi
}
trap cleanup EXIT

[ -x "$BIN" ] || { echo "[xlink-pair-as] binary not found/executable: $BIN"; exit 2; }
[ -d "$RUN_CWD" ] || { echo "[xlink-pair-as] RUN_CWD not found: $RUN_CWD"; exit 2; }
mkdir -p "$OUT" || exit 2
: > "$SERVER_LOG"
: > "$CLIENT_LOG"

# 端口预检：被占则直接退出（不杀无关进程）。
if ss -tln 2>/dev/null | grep -q ":$PORT "; then
    echo "[xlink-pair-as] port $PORT already in use, abort"
    ss -tln 2>/dev/null | grep ":$PORT "
    exit 2
fi

# 清掉上一轮失败可能残留的 demo 沙箱/临时文件（都在 RUN_CWD 下）。
rm -rf "$RUN_CWD/xlink_demo_files" \
       "$RUN_CWD/xlink_demo_upload.bin" \
       "$RUN_CWD/xlink_demo_download.bin" 2>/dev/null

info "start server: $BIN --test xlink-demo-server (port=$PORT cwd=$RUN_CWD)"
cd "$RUN_CWD" || exit 2
"$BIN" --test xlink-demo-server > "$SERVER_LOG" 2>&1 &
SERVER_PID=$!
info "server pid=$SERVER_PID log=$SERVER_LOG"

# 就绪判定：端口在听 + 启动日志出现（demo 服务端没有独立 READY 标记）。
READY=0
i=0
while [ "$i" -lt "$((SERVER_START_WAIT_SEC * 10))" ]; do
    if ! kill -0 "$SERVER_PID" 2>/dev/null; then
        fail "server exited during startup (see $SERVER_LOG)"
        break
    fi
    if ss -tln 2>/dev/null | grep -q ":$PORT " \
       && grep -q "启动：监听" "$SERVER_LOG" 2>/dev/null; then
        READY=1
        break
    fi
    i=$((i + 1))
    sleep 0.1
done
if [ "$READY" != "1" ]; then
    fail "server not ready within ${SERVER_START_WAIT_SEC}s (port listening / startup log missing)"
fi

if [ "$READY" = "1" ]; then
    info "server ready; start client"
    timeout "$CLIENT_TIMEOUT_SEC" "$BIN" --test xlink-demo-client \
        > "$CLIENT_LOG" 2>&1
    CLIENT_RC=$?
    echo "[xlink-pair-as] client rc=$CLIENT_RC"
    if [ "$CLIENT_RC" != "0" ]; then
        fail "client exit code $CLIENT_RC (timeout=$CLIENT_TIMEOUT_SEC s)"
    fi

    # 客户端离开后服务端应自行退出（notify -> quit；内部 30s 兜底）。
    WAIT=0
    while [ "$WAIT" -lt "$((SERVER_EXIT_WAIT_SEC * 10))" ]; do
        kill -0 "$SERVER_PID" 2>/dev/null || break
        WAIT=$((WAIT + 1))
        sleep 0.1
    done
    if kill -0 "$SERVER_PID" 2>/dev/null; then
        fail "server still alive ${SERVER_EXIT_WAIT_SEC}s after client exit"
        kill -9 "$SERVER_PID" 2>/dev/null
        SERVER_RC=137
    else
        wait "$SERVER_PID"
        SERVER_RC=$?
    fi
    echo "[xlink-pair-as] server rc=$SERVER_RC"
    SERVER_PID=""
    if [ "$SERVER_RC" != "0" ]; then
        fail "server exit code $SERVER_RC"
    fi
fi

# 两端 ASan 报告检查：ASan 错误与 LSan 泄漏都以该 SUMMARY 行收口。
for side in server client; do
    log="$OUT/$side.log"
    if grep -q "SUMMARY: AddressSanitizer" "$log" 2>/dev/null; then
        fail "ASan report in $side log:"
        grep -n "SUMMARY: AddressSanitizer" "$log" | head -5
    else
        info "$side log: no ASan SUMMARY"
    fi
done

# 功能判据（与 demo 自述文案对齐）。
grep -q "联调完成 exit 0" "$SERVER_LOG" 2>/dev/null \
    && info "server functional marker: 联调完成 exit 0" \
    || fail "server functional marker missing (see $SERVER_LOG)"
grep -q "exit 0" "$CLIENT_LOG" 2>/dev/null \
    && info "client functional marker: exit 0" \
    || fail "client functional marker missing (see $CLIENT_LOG)"

echo "=== xlink-demo 双进程 ASan: $([ "$DRIVER_FAIL" = 0 ] && echo PASS || echo FAIL) ==="
echo "logs: $SERVER_LOG  $CLIENT_LOG"
exit "$DRIVER_FAIL"
