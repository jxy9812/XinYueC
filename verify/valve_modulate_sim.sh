#!/usr/bin/env bash
#
# valve_modulate_sim.sh - local (no hardware) regression for ValveModulateProbe.
#
# Covers:
#   1. ideal model: 0 -> 25 -> 50 -> 75 -> 100 -> 0, estimated == actual
#   2. direction changes: 0 -> 75 -> 25 -> 50 -> 0
#   3. controller dead-time not compensated -> 50% target misses (expect fail)
#   4. dead-time compensated -> 50% target accurate
#   5. stuck valve at 40%: target 100% must time out, cut 0/1 (expect pass
#      with --expect-timeout)
#   6. stuck valve without --expect-timeout must be reported as failure
#
# Usage: bash verify/valve_modulate_sim.sh
#
set -u

ROOT="F:/Code/CMake/XinYueC"
BIN="$ROOT/bin/ValveModulateProbe.exe"
OUT="$ROOT/out/valve_modulate"
GREP=/usr/bin/grep

mkdir -p "$OUT"
pass=0
fail=0

run_case() {
    name="$1"; expected="$2"; shift 2
    log="$OUT/${name}.log"
    echo "--- $name (expect rc=$expected) ---"
    "$BIN" "$@" > "$log" 2>&1
    rc=$?
    if [ "$rc" = "$expected" ]; then
        echo "PASS $name (rc=$rc)"
        pass=$((pass + 1))
    else
        echo "FAIL $name (rc=$rc, expect $expected) log=$log"
        tail -20 "$log"
        fail=$((fail + 1))
    fi
}

# 1. ideal sequence, full stroke 1s for a quick run
run_case ideal 0 --sim --full-ms 1000 --start-ms 100 \
    --seq 0,25,50,75,100,0 --hold-ms 50
if ! "$GREP" -Eq 'err=\+0\.[0-9]%' "$OUT/ideal.log"; then
    echo "FAIL ideal: no ~zero-error move found"
    fail=$((fail + 1))
else
    echo "PASS ideal: ~zero-error moves present"
    pass=$((pass + 1))
fi
"$GREP" -q 'cmdDO=0/1' "$OUT/ideal.log" && {
    echo "PASS ideal: cmdDO cut 0/1 present"; pass=$((pass + 1));
} || { echo "FAIL ideal: cmdDO 0/1 missing"; fail=$((fail + 1)); }

# 2. direction changes
run_case reverse 0 --sim --full-ms 1000 --start-ms 100 \
    --seq 0,75,25,50,0 --hold-ms 50

# 3. dead time 300ms in model, controller assumes 0 -> error > 5% at 50%
run_case dead_mismatch 2 --sim --full-ms 2000 --start-ms 0 \
    --sim-start-ms 300 --seq 50 --hold-ms 50 --max-err 5
if "$GREP" -Eq 'err=-[5-9]\.[0-9]%' "$OUT/dead_mismatch.log"; then
    echo "PASS dead_mismatch: >5% error present"
    pass=$((pass + 1))
else
    echo "FAIL dead_mismatch: >5% error not found"
    fail=$((fail + 1))
fi

# 4. same model, controller compensates 300ms -> accurate
run_case dead_compensated 0 --sim --full-ms 2000 --start-ms 300 \
    --sim-start-ms 300 --seq 50 --hold-ms 50 --max-err 5

# 5. stuck at 40%, target 100% times out and cuts 0/1 (expected)
run_case stuck_expected 0 --sim --full-ms 2000 --start-ms 300 \
    --sim-stuck 40 --seq 50,100 --expect-timeout --hold-ms 50
"$GREP" -q '动作超时' "$OUT/stuck_expected.log" && {
    echo "PASS stuck_expected: timeout reported"; pass=$((pass + 1));
} || { echo "FAIL stuck_expected: timeout missing"; fail=$((fail + 1)); }
"$GREP" -q 'cmdDO=0/1' "$OUT/stuck_expected.log" && {
    echo "PASS stuck_expected: cut 0/1 reported"; pass=$((pass + 1));
} || { echo "FAIL stuck_expected: cut 0/1 missing"; fail=$((fail + 1)); }

# 6. stuck without --expect-timeout must fail
run_case stuck_unexpected 2 --sim --full-ms 2000 --start-ms 300 \
    --sim-stuck 40 --seq 100 --hold-ms 50

echo
echo "=== summary: pass=$pass fail=$fail ==="
[ "$fail" -eq 0 ] || exit 2
exit 0
