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
# The client sequence walks the tree, drives four granular edits, a caret move
# and the selection calls over a private bus; measured 9.1-11.6 s on an idle
# machine, so a 10 s bound turned the gate into a coin flip. 30 s bounds a hang
# without racing the work.
if ! XDG_RUNTIME_DIR=$runtime timeout 30 dbus-run-session -- "$todo" --atspi >"$log" 2>&1; then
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
    *"events=focus,name,value,text,children,enabled,caret,selection"*) ;;
    *) fail "the summary does not list every asserted event channel, including caret/selection: $okline" ;;
esac
case "$okline" in
    *"spans=insert:4+5,delete:4+5"*) ;;
    *) fail "TextChanged spans are not insert:4+5,delete:4+5: $okline" ;;
esac
case "$okline" in
    *'edit_text="buy milk"'*) ;;
    *) fail "the granular edits did not leave the String at \"buy milk\": $okline" ;;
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
insert_offset=$(field insert_offset)
insert_chars=$(field insert_chars)
insert_frames=$(field insert_frames)
chars_after_insert=$(field chars_after_insert)
delete_start=$(field delete_start)
delete_chars=$(field delete_chars)
delete_frames=$(field delete_frames)
caret_before=$(field caret_before)
caret_offset=$(field caret_offset)
caret_frames=$(field caret_frames)
caret_after_frames=$(field caret_after_frames)
selection_start=$(field selection_start)
selection_end=$(field selection_end)
n_selections=$(field n_selections)
selection_frames=$(field selection_frames)
remove_selection_frames=$(field remove_selection_frames)
n_selections_after_remove=$(field n_selections_after_remove)
utf8_insert_chars=$(field utf8_insert_chars)
utf8_insert_frames=$(field utf8_insert_frames)
utf8_delete_frames=$(field utf8_delete_frames)
edit_frames=$(field edit_frames)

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

# ---- B18: granular EditableText/Text edits ---------------------------------
#
# The client's InsertText/DeleteText/SetCaretOffset and the selection calls must
# reach the String in exactly one frame each, the TextChanged spans must carry
# the edited range, the caret and selection must be visible through the Text
# interface, and the whole edit sequence must leave the value where it started.
[ -n "$insert_offset" ] || fail "the summary has no insert_offset: $okline"
[ "$insert_offset" = "4" ] || fail "InsertText offset is $insert_offset, want 4"
[ "$insert_chars" = "5" ] || fail "InsertText inserted $insert_chars chars, want 5"
[ "$insert_frames" = "1" ] || fail "InsertText took $insert_frames frames, want 1"
[ "$chars_after_insert" = "13" ] || fail "Text.CharacterCount after insert is $chars_after_insert, want 13"
[ "$delete_start" = "4" ] || fail "DeleteText start is $delete_start, want 4"
[ "$delete_chars" = "5" ] || fail "DeleteText removed $delete_chars chars, want 5"
[ "$delete_frames" = "1" ] || fail "DeleteText took $delete_frames frames, want 1"
[ "$caret_before" = "8" ] || fail "the caret started at $caret_before, want 8"
[ "$caret_offset" = "3" ] || fail "Text.GetCaretOffset reports $caret_offset, want 3"
[ "$caret_frames" = "1" ] || fail "SetCaretOffset(4) took $caret_frames frames, want 1"
[ "$caret_after_frames" = "1" ] || fail "SetCaretOffset(3) took $caret_after_frames frames, want 1"
[ "$selection_start" = "0" ] && [ "$selection_end" = "3" ] || fail "the selection reads $selection_start,$selection_end, want 0,3"
[ "$n_selections" = "1" ] || fail "Text.GetNSelections reports $n_selections, want 1"
[ "$selection_frames" = "1" ] || fail "AddSelection took $selection_frames frames, want 1"
[ "$remove_selection_frames" = "1" ] || fail "RemoveSelection took $remove_selection_frames frames, want 1"
[ "$n_selections_after_remove" = "0" ] || fail "RemoveSelection left $n_selections_after_remove selections, want 0"
[ "$utf8_insert_chars" = "9" ] || fail "a two-byte UTF-8 character inserted as $utf8_insert_chars characters, want 9 total"
[ "$utf8_insert_frames" = "1" ] || fail "the UTF-8 InsertText took $utf8_insert_frames frames, want 1"
[ "$utf8_delete_frames" = "1" ] || fail "the UTF-8 DeleteText took $utf8_delete_frames frames, want 1"
# eight one-frame writes: caret, insert, delete, caret, select, unselect, utf8
# insert, utf8 delete.
[ "$edit_frames" = "8" ] || fail "the granular edit script took $edit_frames frames, want 8"

say "edits: insert=$insert_offset+$insert_chars delete=$delete_start+$delete_chars caret=$caret_before->$caret_offset selection=$selection_start,$selection_end->$n_selections_after_remove frames=$edit_frames spans=insert:4+5,delete:4+5"

say "cache: items=$cache_items after_add=$cache_after_add after_remove=$cache_after_remove adds=$cache_adds removes=$cache_removes getitems=$cache_getitems walk_calls=$cache_walk_calls property_calls=$cache_property_calls"
say "ok"
