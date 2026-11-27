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
# It also registers a real libatspi event listener before changing anything and
# asserts the provider's org.a11y.atspi.Event.Object signals arrive: StateChanged
# for focus and enabled/disabled, PropertyChange for name and value, TextChanged
# for edits and ChildrenChanged for the list gaining its first row. The same run
# drives the writable path (Component.GrabFocus, EditableText.SetTextContents)
# and proves the write reaches the app model, the Text interface and a fresh
# walk in exactly one frame.
#
# The bulk path is asserted too: a second libdbus connection calls
# org.a11y.atspi.Cache.GetItems on the application cache object before and after
# a todo row is added and deleted, checks every cached name/role/path/index/
# child count/parent against the per-property methods, and receives the
# AddAccessible/RemoveAccessible signals. A warm libatspi walk must cost zero
# provider calls (GetItems replaced the per-property traffic), and two GetItems
# calls with no publish in between must return the same reply without rebuilding
# the snapshot (cache_builds does not move).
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

# 10s is a hang detector, not a latency budget: a full run takes well under a
# second, including the bus, registry activation and the event round trips.
if ! XDG_RUNTIME_DIR=$runtime timeout 10 dbus-run-session -- "$todo" --atspi >"$log" 2>&1; then
    # Drop the dconf noise at-spi-bus-launcher prints in a bare environment.
    grep -v 'dconf-CRITICAL' "$log" >&2 || true
    fail "AT-SPI client assertions failed"
fi

if ! grep -q '^todo atspi ok ' "$log"; then
    grep -v 'dconf-CRITICAL' "$log" >&2 || true
    fail "the provider printed no 'todo atspi ok' summary"
fi

okline=$(grep '^todo atspi ok ' "$log" | tail -n 1)
say "$okline"

# The summary names every event channel the in-process libatspi listener saw, so
# a provider that serves properties but emits no signals fails this gate.
case "$okline" in
    *"events=focus,name,value,text,children,enabled"*) ;;
    *) fail "the summary does not list every asserted event channel: $okline" ;;
esac
case "$okline" in
    *"cache=items,add,remove"*) ;;
    *) fail "the summary does not list every asserted cache channel: $okline" ;;
esac
case "$okline" in
    *"write_frames=1"*) ;;
    *) fail "the accessible write was not a single frame: $okline" ;;
esac

# Cache.GetItems numbers. Extracting by `key=` keeps this independent of field
# order; a 0 in cache_items is exactly the pre-B20 empty reply.
field() {
    printf '%s\n' "$okline" | sed -n "s/.*[ =]$1=\([0-9][0-9]*\).*/\1/p"
}

cache_items=$(field cache_items)
cache_after_add=$(field cache_after_add)
cache_after_remove=$(field cache_after_remove)
cache_adds=$(field cache_adds)
cache_removes=$(field cache_removes)
cache_getitems=$(field cache_getitems)
cache_walk_calls=$(field cache_walk_calls)
cache_property_calls=$(field cache_property_calls)
rows_after_remove=$(field rows_after_remove)

[ -n "$cache_items" ] || fail "the summary has no cache_items count: $okline"

if [ "$cache_items" -lt 2 ]; then
    fail "Cache.GetItems returned $cache_items items, want one per accessible object (the pre-B20 reply was empty)"
fi

if [ "$cache_after_add" -le "$cache_items" ]; then
    fail "Cache.GetItems did not grow after the row was added ($cache_items -> $cache_after_add)"
fi

if [ "$cache_after_remove" -ne "$cache_items" ]; then
    fail "Cache.GetItems did not return to its pre-add size after the delete ($cache_items -> $cache_after_remove)"
fi

if [ "$cache_adds" -lt 1 ] || [ "$cache_removes" -lt 1 ]; then
    fail "no Cache.AddAccessible/RemoveAccessible signals were observed (adds=$cache_adds removes=$cache_removes)"
fi

if [ "$cache_getitems" -lt 3 ]; then
    fail "Cache.GetItems was called $cache_getitems times, want the before/after/unchanged probes"
fi

if [ "$cache_walk_calls" -ne 0 ]; then
    fail "a warm libatspi walk still cost $cache_walk_calls provider calls, want 0 inside the cache"
fi

if [ "$cache_property_calls" -le "$cache_walk_calls" ]; then
    fail "per-property calls ($cache_property_calls) are not above the cached walk ($cache_walk_calls)"
fi

[ "$rows_after_remove" = "0" ] || fail "the removed row is still present (rows_after_remove=$rows_after_remove)"

say "cache: items=$cache_items after_add=$cache_after_add after_remove=$cache_after_remove adds=$cache_adds removes=$cache_removes getitems=$cache_getitems walk_calls=$cache_walk_calls property_calls=$cache_property_calls"
say "ok"
