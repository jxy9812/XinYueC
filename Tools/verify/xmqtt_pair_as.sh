#!/bin/bash
# MQTT 真实 TCP 客户端/服务器双进程联调（ASan 版驱动）。
# 用法: xmqtt_pair_as.sh
# env : REPO      仓库根（缺省 /home/xinyue/Code/XinYueC）
#       XMQTT_BIN 被测 ASan 二进制
#                 （缺省 $REPO/out/asan1109/bin/XinYueC_Static）
#       OUT_DIR   日志根（缺省 /tmp/three_1212/mqtt_pair）
#       RUN_CWD   两个进程的工作目录（缺省 $REPO/bin）
#       PORT      监听端口（缺省 18885 = XMqttTcpIntegrationTest.c 的
#                 XMqttInteropPort；代码不吃环境变量端口，这里只用于预检）
# 约定（读自 Test/XProtocolTest/XMqttTcpIntegrationTest.c）:
#   - server 监听 18885，打印 `XMQTT_INTEROP_READY` 后泵事件；
#     首个客户端断开后退出（60s 内部兜底）；
#   - client 连 127.0.0.1:18885，完成 CONNECT/SUBSCRIBE/QoS0~2/
#     RETAIN/ECHO/PING/UNSUBSCRIBE/DISCONNECT 后退出。
# 流程: 起 server -> 等 READY 标记 + 端口监听 -> 起 client 限时 ->
#       收尸 -> 两端日志 grep LSan/ASan 报告。
# 退出码: 0=两端退出码 0 且无 ASan 报告；1=任一项失败。
# 注意: 只 kill 本脚本自己起的 PID。

set -u

REPO="${REPO:-/home/xinyue/Code/XinYueC}"
BIN="${XMQTT_BIN:-${BIN:-$REPO/out/asan1109/bin/XinYueC_Static}}"
OUT="${OUT_DIR:-/tmp/three_1212/mqtt_pair}"
RUN_CWD="${RUN_CWD:-$REPO/bin}"
PORT="${PORT:-18885}"
SERVER_START_WAIT_SEC="${SERVER_START_WAIT_SEC:-30}"
CLIENT_TIMEOUT_SEC="${CLIENT_TIMEOUT_SEC:-90}"
SERVER_EXIT_WAIT_SEC="${SERVER_EXIT_WAIT_SEC:-40}"
export ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=1:halt_on_error=1}"

SERVER_LOG="$OUT/server.log"
CLIENT_LOG="$OUT/client.log"
SERVER_PID=""
DRIVER_FAIL=0

info() { echo "[xmqtt-pair-as] $*"; }
fail() { echo "[xmqtt-pair-as][FAIL] $*"; DRIVER_FAIL=1; }

cleanup() {
    if [ -n "$SERVER_PID" ] && kill -0 "$SERVER_PID" 2>/dev/null; then
        kill -9 "$SERVER_PID" 2>/dev/null
        wait "$SERVER_PID" 2>/dev/null
    fi
}
trap cleanup EXIT

[ -x "$BIN" ] || { echo "[xmqtt-pair-as] binary not found/executable: $BIN"; exit 2; }
[ -d "$RUN_CWD" ] || { echo "[xmqtt-pair-as] RUN_CWD not found: $RUN_CWD"; exit 2; }
mkdir -p "$OUT" || exit 2
: > "$SERVER_LOG"
: > "$CLIENT_LOG"

# 端口预检：被占则直接退出（不杀无关进程）。
if ss -tln 2>/dev/null | grep -q ":$PORT "; then
    echo "[xmqtt-pair-as] port $PORT already in use, abort"
    ss -tln 2>/dev/null | grep ":$PORT "
    exit 2
fi

info "start server: $BIN --test xmqtt-tcp-server (port=$PORT cwd=$RUN_CWD)"
cd "$RUN_CWD" || exit 2
"$BIN" --test xmqtt-tcp-server > "$SERVER_LOG" 2>&1 &
SERVER_PID=$!
info "server pid=$SERVER_PID log=$SERVER_LOG"

# 就绪判定 = READY 标记 + 端口在听（标记在 listen 之后打印）。
READY=0
i=0
while [ "$i" -lt "$((SERVER_START_WAIT_SEC * 10))" ]; do
    if ! kill -0 "$SERVER_PID" 2>/dev/null; then
        fail "server exited during startup (see $SERVER_LOG)"
        break
    fi
    if grep -q "XMQTT_INTEROP_READY" "$SERVER_LOG" 2>/dev/null \
       && ss -tln 2>/dev/null | grep -q ":$PORT "; then
        READY=1
        break
    fi
    i=$((i + 1))
    sleep 0.1
done
if [ "$READY" != "1" ]; then
    fail "server not ready within ${SERVER_START_WAIT_SEC}s (READY marker / port listening missing)"
fi

if [ "$READY" = "1" ]; then
    info "server ready; start client"
    timeout "$CLIENT_TIMEOUT_SEC" "$BIN" --test xmqtt-tcp-client \
        > "$CLIENT_LOG" 2>&1
    CLIENT_RC=$?
    echo "[xmqtt-pair-as] client rc=$CLIENT_RC"
    if [ "$CLIENT_RC" != "0" ]; then
        fail "client exit code $CLIENT_RC (timeout=$CLIENT_TIMEOUT_SEC s)"
    fi

    # 客户端断开后服务端应自行退出（首个断开即 quit；内部 60s 兜底）。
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
    echo "[xmqtt-pair-as] server rc=$SERVER_RC"
    SERVER_PID=""
    if [ "$SERVER_RC" != "0" ]; then
        fail "server exit code $SERVER_RC"
    fi
fi

# 两端 LSan/ASan 检查：LeakSanitizer 的收口行同为
# `SUMMARY: AddressSanitizer: ... leaked in ... allocation(s)`。
for side in server client; do
    log="$OUT/$side.log"
    if grep -q "SUMMARY: AddressSanitizer" "$log" 2>/dev/null; then
        fail "ASan/LSan report in $side log:"
        grep -n "SUMMARY: AddressSanitizer" "$log" | head -5
    else
        info "$side log: no ASan/LSan SUMMARY"
    fi
done

# 功能判据（与测试自述文案对齐）。
# 注意：日志里的方括号是文本，不是正则字符类 ⇒ 用 grep -F。
grep -Fq "[MQTT联调][服务器] 结束" "$SERVER_LOG" 2>/dev/null \
    && info "server functional marker: 结束" \
    || fail "server functional marker missing (see $SERVER_LOG)"
grep -Fq "[MQTT联调][客户端]" "$CLIENT_LOG" 2>/dev/null \
    && info "client functional marker: 联调结果行" \
    || fail "client functional marker missing (see $CLIENT_LOG)"

echo "=== xmqtt 双进程 ASan: $([ "$DRIVER_FAIL" = 0 ] && echo PASS || echo FAIL) ==="
echo "logs: $SERVER_LOG  $CLIENT_LOG"
exit "$DRIVER_FAIL"
