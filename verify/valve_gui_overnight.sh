#!/usr/bin/env bash
#
# valve_gui_overnight.sh - unattended supervisor for ValveCycleGui.
#
# Runs the GUI valve cycling test in 1-hour segments, extends automatically while
# everything is clean, and stops with a captured scene if it hangs, crashes, or
# logs any feedback timeout / communication fault / [STALL].
#
# Usage (from Git Bash):
#   bash verify/valve_gui_overnight.sh [--segments 10] [--segment-seconds 3600]
#        [--interval 60] [--feedback 15] [--disable 10,11] [--out-dir out/overnight]
#
# Exit codes:
#   0 = all requested segments completed cleanly
#   2 = GUI hang (log heartbeat older than 120s); dump/tail written
#   3 = segment logged a real event (timeout / comm fault / STALL)
#   4 = GUI exited non-zero
#
set -u

ROOT="F:/Code/CMake/XinYueC"
BIN="$ROOT/bin"
SEGMENTS=10
SEG_SECONDS=3600
INTERVAL=60
FEEDBACK=15
DISABLE=""
OUT="$ROOT/out/overnight"

while [ $# -gt 0 ]; do
    case "$1" in
        --segments) SEGMENTS="$2"; shift 2;;
        --segment-seconds) SEG_SECONDS="$2"; shift 2;;
        --interval) INTERVAL="$2"; shift 2;;
        --feedback) FEEDBACK="$2"; shift 2;;
        --disable) DISABLE="$2"; shift 2;;
        --out-dir) OUT="$2"; shift 2;;
        *) echo "unknown arg: $1" >&2; exit 64;;
    esac
done

GREP=/usr/bin/grep
mkdir -p "$OUT"
SUPLOG="$OUT/supervisor.log"
: > "$SUPLOG"

log() {
    printf '[%s] %s\n' "$(date '+%Y-%m-%d %H:%M:%S')" "$*" | tee -a "$SUPLOG"
}

total_actions=0
seg=0

log "overnight supervisor start: segments=$SEGMENTS seg_seconds=$SEG_SECONDS interval=${INTERVAL}s feedback=${FEEDBACK}s disable=${DISABLE:-none} out=$OUT"
log "prevent system sleep is handled by ValveCycleGui (SetThreadExecutionState)"

while [ "$seg" -lt "$SEGMENTS" ]; do
    seg=$((seg + 1))
    stamp=$(date '+%Y%m%d_%H%M%S')
    seglog="$OUT/seg_${seg}_${stamp}.log"
    segout="$OUT/seg_${seg}_${stamp}_stdout.log"
    log "segment $seg/$SEGMENTS start -> $seglog"

    extra=()
    [ -n "$DISABLE" ] && extra=(--disable "$DISABLE")
    ( cd "$BIN" && ./ValveCycleGui.exe --autostart --seconds "$SEG_SECONDS" \
        --interval "$INTERVAL" --feedback "$FEEDBACK" "${extra[@]}" \
        --log-file "$seglog" \
        > "$segout" 2>&1; echo "exit=$?" >> "$seglog" ) &
    job=$!

    # Wait for the window/process to come up, then locate the Windows PID.
    sleep 3
    pid=$(tasklist 2>/dev/null | "$GREP" -i 'ValveCycleGui' | awk '{print $2}' | head -1)
    if [ -z "$pid" ]; then
        log "ERROR: ValveCycleGui did not start (segment $seg)"
        wait "$job" 2>/dev/null
        exit 4
    fi
    log "segment $seg pid=$pid"

    hung=0
    while :; do
        if "$GREP" -q '^exit=' "$seglog" 2>/dev/null; then
            break
        fi
        if ! tasklist 2>/dev/null | "$GREP" -qi 'ValveCycleGui'; then
            sleep 2
            break
        fi
        m=$(stat -c %Y "$seglog" 2>/dev/null || echo 0)
        n=$(date +%s)
        if [ "$m" != "0" ] && [ $((n - m)) -gt 120 ]; then
            hung=1
            dump="$OUT/HANG_${stamp}.dmp"
            scene="$OUT/HANG_${stamp}.txt"
            {
                echo "HANG segment=$seg pid=$pid log_age=$((n - m))s"
                echo "log=$seglog"
                tail -20 "$seglog"
            } > "$scene" 2>&1
            log "HANG detected: heartbeat age $((n - m))s; dumping to $dump"
            "D:/Windows Kits/10/Debuggers/x64/cdb.exe" -p "$pid" \
                -c ".symfix; .reload; .dump /ma $dump; q" >> "$scene" 2>&1
            taskkill //PID "$pid" //F >> "$scene" 2>&1
            wait "$job" 2>/dev/null
            log "segment $seg stopped (hang); scene: $scene"
            exit 2
        fi
        sleep 30
    done

    wait "$job" 2>/dev/null
    rc=$(sed -n 's/^exit=//p' "$seglog" 2>/dev/null | tail -1)
    [ -z "$rc" ] && rc="unknown"
    actions=$("$GREP" -c '下发' "$seglog" 2>/dev/null || true)
    [ -z "$actions" ] && actions=0
    total_actions=$((total_actions + actions))

    events=$("$GREP" -E '\[STALL\]|反馈超时（|动作超时（|通信故障|站 [0-9]+ 远程切电源失败' "$seglog" 2>/dev/null || true)
    if [ -n "$events" ]; then
        scene="$OUT/EVENT_${stamp}.txt"
        {
            echo "EVENT segment=$seg exit=$rc actions=$actions"
            echo "log=$seglog"
            echo "$events"
            tail -30 "$seglog"
        } > "$scene" 2>&1
        log "segment $seg logged event(s); scene: $scene"
        exit 3
    fi

    if [ "$rc" != "0" ]; then
        scene="$OUT/CRASH_${stamp}.txt"
        {
            echo "CRASH segment=$seg exit=$rc actions=$actions"
            echo "log=$seglog"
            tail -40 "$seglog"
            tail -20 "$segout" 2>/dev/null
        } > "$scene" 2>&1
        log "segment $seg exited rc=$rc; scene: $scene"
        exit 4
    fi

    log "segment $seg clean: exit=0 actions=$actions"
    printf '%s seg=%s actions=%s total_actions=%s\n' \
        "$(date '+%Y-%m-%d %H:%M:%S')" "$seg" "$actions" "$total_actions" \
        >> "$OUT/progress.txt"
done

log "all $SEGMENTS segments clean; total actions=$total_actions"
echo "DONE segments=$SEGMENTS total_actions=$total_actions" > "$OUT/DONE.txt"
exit 0
