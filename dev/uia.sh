#!/bin/sh
# Cross-process UI Automation gate: one provider process, one external client
# process, no shared address space and no Inspect.exe/Narrator.
#
#   todo.exe --uia-provider     publishes the arranged scene through the Win32
#                               UIA provider and stays alive: it answers
#                               WM_GETOBJECT, applies queued focus/value/invoke
#                               requests on the app thread and republishes after
#                               every change. It prints its Windows pid.
#   uia_client.exe --provider-pid=<pid>
#                               a separate .exe (Windows SDK only, no cxmol
#                               code) that finds the provider window by pid,
#                               walks the automation tree, subscribes to the
#                               focus/Name/Value/Enabled/Structure/Text
#                               events, writes the edit value through
#                               IValueProvider, reads the TextPattern document,
#                               drives a selection/caret through
#                               ITextRangeProvider::Select() and prints
#                               `uia-xproc: provider_pid=.. client_pid=.. nodes=..
#                               focus=.. name=.. value=.. enabled=.. structure=..
#                               text=.. document=.. selection=.. caret=..`.
#
# The gate fails when the client is missing, the two pids are equal, the tree
# came back empty or any event channel stayed silent: an in-process shortcut (or
# a client that never attached) can never look green.
#
#   ./dev/uia.sh               # cross build (incremental) + run
#   CX_NO_BUILD=1 ./dev/uia.sh # run an existing .build-win
#   JOBS=8 ./dev/uia.sh        # override build parallelism
#
# Needs what dev/win.sh needs: nix-shell with the nix mingw-clang toolchain, the
# cached stdwin Windows library, and WSL interop in a real Windows session.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$root"

build_dir=.build-win
jobs=${JOBS:-$(nproc 2>/dev/null || echo 4)}
win_cwd=${CX_WIN_CWD:-/mnt/c}

say() {
    printf 'dev/uia.sh: %s\n' "$*" >&2
}

die() {
    say "$*"
    exit 1
}

# WSL interop starts the .exe with a UNC working directory when this shell sits
# in the worktree; a drive working directory keeps cmd-less interop (and any
# COM/UIA temp file the runtime opens relative to the cwd) on a real drive.
run_win() {
    ( cd "$win_cwd" && exec "$@" )
}

mkdir -p .tmp

if [ "${CX_NO_BUILD:-0}" = 1 ]; then
    say "step 1/1: CX_NO_BUILD=1, using the existing $build_dir"
else
    say "step 1/2: cross-building the Windows target (provider + external UIA client)"
    CX_NO_TEST=1 JOBS="$jobs" ./dev/win.sh >.tmp/uia-build.log 2>&1 || {
        tail -n 30 .tmp/uia-build.log >&2
        die "the Windows cross build failed (see .tmp/uia-build.log)"
    }
    # dev/win.sh's CX_NO_TEST exit skips the symlink restore at its end; the
    # client is Windows-only, so its convenience symlink would dangle.
    rm -f uia_client
fi

[ -x "./$build_dir/app/todo.exe" ] || die "missing $build_dir/app/todo.exe; run ./dev/win.sh first"
[ -x "./$build_dir/app/uia_client.exe" ] || die "missing $build_dir/app/uia_client.exe; app/uia_client/main_win32.cpp was not built (Windows target only)"

say "step 2/2: provider and external client as two processes"

provider_log=.tmp/uia-provider.log
client_log=.tmp/uia-client.log
: >"$provider_log"
: >"$client_log"

run_win "$root/$build_dir/app/todo.exe" --uia-provider >"$provider_log" 2>&1 &
provider_job=$!

# The provider prints its own Windows pid; the Linux-side job pid is the WSL
# interop stub, not the provider, so the pid is parsed from the line it prints.
provider_pid=
attempt=0

while [ "$attempt" -lt 150 ]; do
    provider_pid=$(sed -n 's/^uia-provider: pid=\([0-9][0-9]*\) .*/\1/p' "$provider_log" | head -n 1)

    if [ -n "$provider_pid" ]; then
        break
    fi

    if ! kill -0 "$provider_job" 2>/dev/null; then
        break
    fi

    attempt=$((attempt + 1))
    sleep 0.1
done

if [ -z "$provider_pid" ]; then
    sed -n 's/^/provider: /p' "$provider_log" >&2
    die "the provider printed no attach line (pid/hwnd)"
fi

provider_hwnd=$(sed -n 's/^uia-provider: pid=[0-9][0-9]* hwnd=\([^ ]*\) .*/\1/p' "$provider_log" | head -n 1)
say "provider: pid=$provider_pid hwnd=$provider_hwnd"

client_status=0
( cd "$win_cwd" && exec timeout -s KILL 60 "$root/$build_dir/app/uia_client.exe" --provider-pid="$provider_pid" ) >"$client_log" 2>&1 || client_status=$?

provider_status=0
wait "$provider_job" || provider_status=$?

sed -n 's/^/client: /p' "$client_log" >&2
sed -n 's/^/provider: /p' "$provider_log" >&2

line=$(sed -n 's/^\(uia-xproc: .*\)$/\1/p' "$client_log" | tail -n 1)

[ -n "$line" ] || die "the external client printed no uia-xproc summary line"

# One line: provider_pid client_pid nodes focus name value enabled structure
# text selection caret. text is the B22 text-changed channel (event count); the
# two trailing channels are B18: the client read the edit's TextPattern
# document, drove a selection through ITextRangeProvider::Select(), then
# positioned a caret the same way and compared its endpoints.
printf '%s\n' "$line"
# shellcheck disable=SC2046
set -- $(printf '%s\n' "$line" | sed -n 's/^uia-xproc: provider_pid=\([0-9][0-9]*\) client_pid=\([0-9][0-9]*\) nodes=\([0-9][0-9]*\) focus=\([0-9][0-9]*\) name=\([0-9][0-9]*\) value=\([0-9][0-9]*\) enabled=\([0-9][0-9]*\) structure=\([0-9][0-9]*\) text=\([0-9][0-9]*\).*/\1 \2 \3 \4 \5 \6 \7 \8 \9/p')

[ "$#" -eq 9 ] || die "the summary line does not have the expected shape: $line"

client_provider_pid=$1
client_pid=$2
nodes=$3
focus=$4
name=$5
value=$6
enabled=$7
structure=$8
text=$9
document=$(printf '%s\n' "$line" | sed -n 's/.* document=\([0-9][0-9]*\).*/\1/p')
selection=$(printf '%s\n' "$line" | sed -n 's/.* selection=\([0-9][0-9]*\).*/\1/p')
caret=$(printf '%s\n' "$line" | sed -n 's/.* caret=\([0-9][0-9]*\).*/\1/p')

[ -n "$document" ] && [ -n "$selection" ] && [ -n "$caret" ] || die "the summary line has no document/selection/caret channels: $line"

[ "$client_provider_pid" = "$provider_pid" ] || die "the client attached to pid $client_provider_pid, the provider is $provider_pid"
[ "$client_pid" != "$provider_pid" ] || die "client and provider are the same process ($client_pid): not a cross-process run"
[ "$nodes" -ge 2 ] || die "the client walked $nodes node(s): the automation tree was empty"
[ "$focus" -ge 1 ] || die "the client received no focus event"
[ "$name" -ge 1 ] || die "the client received no name event"
[ "$value" -ge 1 ] || die "the client received no value event"
[ "$enabled" -ge 1 ] || die "the client received no enabled event"
[ "$structure" -ge 1 ] || die "the client received no structure event"
[ "$text" -ge 1 ] || die "the client received no text-changed event (UIA_Text_TextChangedEventId)"
[ "$document" -eq 1 ] || die "the edit exposed no usable TextPattern document text"
[ "$selection" -eq 1 ] || die "the client's ITextRangeProvider::Select() did not reach the selection"
[ "$caret" -eq 1 ] || die "the client's caret range (endpoint compare) did not match the provider selection"

selection_text=$(printf '%s\n' "$line" | sed -n 's/.*selection_text="\([^"]*\)".*/\1/p')
document_text=$(printf '%s\n' "$line" | sed -n 's/.*document_text="\([^"]*\)".*/\1/p')

[ "$selection_text" = "hello" ] || die "the provider selection reads \"$selection_text\", want \"hello\""
[ "$document_text" = "hello from client" ] || die "the TextPattern document reads \"$document_text\", want the written value"
[ "$client_status" -eq 0 ] || die "the external client exited $client_status (events, tree or the value write incomplete)"
[ "$provider_status" -eq 0 ] || die "the provider exited $provider_status (no client attached, short script or no write)"

grep -q '^uia-provider: done .* client=yes ' "$provider_log" || die "the provider did not report an attached client"
applied_edit=$(sed -n 's/^uia-provider: done .* applied_edit=\([0-9][0-9]*\).*/\1/p' "$provider_log" | tail -n 1)
[ -n "$applied_edit" ] && [ "$applied_edit" -ge 1 ] || die "the provider never applied the client's value write"
applied_select=$(sed -n 's/^uia-provider: done .* applied_select=\([0-9][0-9]*\).*/\1/p' "$provider_log" | tail -n 1)
[ -n "$applied_select" ] && [ "$applied_select" -ge 1 ] || die "the provider never applied the client's TextPattern selection/caret"

say "uia-xproc: provider_pid=$provider_pid client_pid=$client_pid nodes=$nodes focus=$focus name=$name value=$value enabled=$enabled structure=$structure text=$text document=$document selection=$selection caret=$caret selection_text=\"$selection_text\""
say "cross-process UIA gate passed (value writes applied: $applied_edit, selection/caret writes applied: $applied_select)"
