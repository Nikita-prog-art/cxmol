#!/bin/sh
# AT-SPI2 live gate: a private session bus, the real accessibility bus and
# registry, `todo` as the provider and libatspi as the client.
#
#   ./dev/atspi.sh
#
# `todo --atspi` builds the real todo scene, publishes it on the accessibility
# bus (mol/a11y/atspi) and then walks it back with libatspi: it asserts the
# application/frame/entry/button roles and names, the button's screen extents,
# Component.Contains, the focused state, the Text interface content, and finally
# invokes the Add button through org.a11y.atspi.Action and checks that the todo
# model gained the row (and that the new row's label is in the walked tree).
#
# Everything runs in one `dbus-run-session`, so no user bus is touched and no
# process outlives the gate. XDG_RUNTIME_DIR must be writable: at-spi-bus-launcher
# puts the accessibility bus socket under $XDG_RUNTIME_DIR/at-spi/.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$root"

say() {
    printf 'atspi: %s\n' "$*" >&2
}

fail() {
    say "FAIL: $*"
    exit 1
}

command -v dbus-run-session >/dev/null 2>&1 || fail "dbus-run-session is missing (dbus package needed for the AT-SPI gate)"
command -v pkg-config >/dev/null 2>&1 || fail "pkg-config is missing"
pkg-config --exists dbus-1 || fail "dbus-1 development files are missing"
pkg-config --exists atspi-2 || fail "atspi-2 development files are missing (libatspi client)"

todo=./.build/app/todo
[ -x "$todo" ] || fail "missing $todo; run ./dev/build.sh first"

mkdir -p .tmp
runtime=$root/.tmp/atspi-runtime
mkdir -p "$runtime"
chmod 700 "$runtime"

log=.tmp/atspi.log

# 30s is a hang detector, not a latency budget: a full run takes well under a
# second, including the bus and registry activation.
if ! XDG_RUNTIME_DIR=$runtime timeout 30 dbus-run-session -- "$todo" --atspi >"$log" 2>&1; then
    # Drop the dconf noise at-spi-bus-launcher prints in a bare environment.
    grep -v 'dconf-CRITICAL' "$log" >&2 || true
    fail "AT-SPI client assertions failed"
fi

if ! grep -q '^todo atspi ok ' "$log"; then
    grep -v 'dconf-CRITICAL' "$log" >&2 || true
    fail "the provider printed no 'todo atspi ok' summary"
fi

say "$(grep '^todo atspi ok ' "$log" | tail -n 1)"
say "ok"
