#!/bin/sh
# M0 acceptance gate: build, unit suite (3x, deterministic), hello, counter.
#
#   ./dev/accept.sh
#
# Exits 0 only when every M0 acceptance criterion in dev/M0.md §5 holds. Uses a
# plain shell and the apt toolchain; no nix, no network, no environment setup.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$root"
mkdir -p .tmp

jobs=${JOBS:-$(nproc)}

say() {
    printf 'accept: %s\n' "$*" >&2
}

fail() {
    say "FAIL: $*"
    exit 1
}

say "build (dev/build.sh resolves libstd.a; the suite runs separately below)"
CX_NO_TEST=1 JOBS="$jobs" ./dev/build.sh >/dev/null 2>&1 || fail "build failed"

say "unit suite, 3 runs, byte-identical output"
for run in 1 2 3; do
    ./.build/tst/test > ".tmp/accept-test-$run.log" 2>&1 || fail "test run $run failed"
    if grep -q 'ERR' ".tmp/accept-test-$run.log"; then
        fail "test run $run reported ERR"
    fi
done
cmp -s .tmp/accept-test-1.log .tmp/accept-test-2.log || fail "test output is not deterministic (1 vs 2)"
cmp -s .tmp/accept-test-1.log .tmp/accept-test-3.log || fail "test output is not deterministic (1 vs 3)"
say "suite: $(tail -1 .tmp/accept-test-1.log | tr -d '\033' | sed 's/\[[0-9;]*m//g')"

say "hello"
hello=$(./hello) || fail "hello exited non-zero"
[ "$hello" = "hello from cxmol" ] || fail "unexpected hello output: $hello"

say "counter headless self-check"
line=$(./counter --headless) || fail "counter exited non-zero"
case "$line" in
    "counter headless ok "*)
        ;;
    *)
        fail "unexpected counter summary: $line"
        ;;
esac

get() {
    printf '%s\n' "$line" | sed -n "s/.* $1=\([0-9-]*\).*/\1/p" | tail -1
}

value=$(get value)
click_frames=$(get click_frames)
click_actions=$(get click_actions)
click_allocs=$(get click_pool_alloc_delta)
idle_frames=$(get idle_frames)
idle_actions=$(get idle_actions)
idle_allocs=$(get idle_pool_alloc_delta)

[ "$value" -ge 1 ] || fail "click did not change the number (value=$value)"
[ "$click_frames" -ge 1 ] && [ "$click_frames" -le 2 ] || fail "click frames must be 1..2, got $click_frames"
[ "$idle_frames" = 0 ] || fail "idle frames must be 0, got $idle_frames"
[ "$idle_actions" = 0 ] || fail "idle actions must be 0, got $idle_actions"
[ "$click_allocs" = 0 ] || fail "pool allocations in the click frame must be 0, got $click_allocs"
[ "$idle_allocs" = 0 ] || fail "pool allocations while idle must be 0, got $idle_allocs"

say "ok: value=$value click_frames=$click_frames click_actions=$click_actions click_allocs=$click_allocs idle_frames=$idle_frames idle_allocs=$idle_allocs"
if [ -x tools/molc/selftest.sh ]; then
    say "molc selftest (determinism, unknown property, malformed tree)"
    bash tools/molc/selftest.sh >/dev/null 2>&1 || fail "molc selftest failed"
fi

if [ "${CX_CROSS:-0}" = 1 ]; then
    say "Windows cross build and native .exe run"
    ./dev/win.sh >/dev/null 2>&1 || fail "cross-build gate failed"
fi

say "M0 ACCEPTED"
