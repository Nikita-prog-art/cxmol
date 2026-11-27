#!/bin/sh
# One command that runs the whole gate matrix in order, keeps one log per step
# and writes a summary of the numbers the gates printed.
#
#   ./dev/matrix.sh                    # full matrix: build+suite, accept, win, atspi, codegen
#   ./dev/matrix.sh --quick            # build+suite, accept, codegen (skips win and atspi)
#   ./dev/matrix.sh --no-win --no-atspi
#   ./dev/matrix.sh --jobs 8
#   ./dev/matrix.sh --prune            # delete earlier .tmp/matrix-<timestamp> runs
#
# Earlier runs are kept by default: every run is evidence, and the log of a
# run that failed under load is worth more than disk. --prune is opt-in.
#
# Every step is logged to .tmp/matrix-<timestamp>/<step>.log; the summary of the
# extracted numbers goes to stdout and to .tmp/matrix-<timestamp>/report.md.
# Exit status: 0 only when every step that ran passed; 1 on a failed step; 2 on
# a bad command line.
#
# The matrix never re-runs a gate by hand: it calls dev/build.sh, dev/accept.sh,
# dev/win.sh, dev/atspi.sh and tools/molc/selftest.sh exactly as they are and
# parses their stdout/stderr. The single exception is dev/accept.sh, which
# discarded the `todo --compare` line it already ran; it now echoes that line
# (`say "compare: ..."`) so its mean_abs_diff/diff_fraction reach the report.
# The comparison and its tolerance are unchanged.
#
# The 1440p bench inside accept.sh is load-sensitive (ARCH §15: p95 drifts to
# 4.6-5.0 ms under parallel builds against a 4.5 ms gate). The matrix records
# the 1-minute load average before the steps that measure and warns when it is
# above nproc/2. It never retries a loaded run: a WARN is the honest signal.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$root"

say() {
    printf 'matrix: %s\n' "$*" >&2
}

die() {
    printf 'matrix: error: %s\n' "$*" >&2
    exit 2
}

usage() {
    cat <<'EOF'
usage: dev/matrix.sh [--quick] [--no-win] [--no-atspi] [--jobs N] [--prune]

  --quick        build+suite, accept, codegen (implies --no-win --no-atspi)
  --no-win       skip dev/win.sh (the Windows cross gate)
  --no-atspi     skip the standalone dev/atspi.sh step (accept.sh still runs
                 the same AT-SPI client as part of its own gate)
  --jobs N       JOBS for the build steps (default: nproc)
  --prune        delete earlier .tmp/matrix-* runs (default: keep them)
  --keep-logs    accepted for compatibility, now the default (no-op)

Logs: .tmp/matrix-<timestamp>/<step>.log
Report: .tmp/matrix-<timestamp>/report.md
EOF
}

quick=0
no_win=0
no_atspi=0
prune=0
jobs=${JOBS:-}
flags=

while [ $# -gt 0 ]; do
    case "$1" in
        --quick)
            quick=1
            no_win=1
            no_atspi=1
            flags="$flags --quick"
            ;;
        --no-win)
            no_win=1
            flags="$flags --no-win"
            ;;
        --no-atspi)
            no_atspi=1
            flags="$flags --no-atspi"
            ;;
        --jobs)
            [ $# -ge 2 ] || die "--jobs needs a value"
            jobs=$2
            flags="$flags --jobs $2"
            shift
            ;;
        --jobs=*)
            jobs=${1#--jobs=}
            flags="$flags --jobs ${1#--jobs=}"
            ;;
        --prune)
            prune=1
            flags="$flags --prune"
            ;;
        --keep-logs)
            # accepted for old scripts: earlier runs are kept by default now
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            usage >&2
            die "unknown argument: $1"
            ;;
    esac
    shift
done

cpus=$(nproc 2>/dev/null || getconf _NPROCESSORS_ONLN 2>/dev/null || printf '4')
[ -n "$jobs" ] || jobs=$cpus
case "$jobs" in
    ''|*[!0-9]*) die "--jobs must be a positive integer, got '$jobs'" ;;
esac
[ "$jobs" -ge 1 ] || die "--jobs must be a positive integer, got '$jobs'"
[ -n "$flags" ] || flags='(none)'
flags=${flags# }

now_ms() {
    stamp=$(date +%s%3N 2>/dev/null) || stamp=
    case "$stamp" in
        ''|*[!0-9]*) printf '%s000' "$(date +%s)" ;;
        *) printf '%s' "$stamp" ;;
    esac
}

elapsed() { # $1 = start in ms; prints 1.2s / 3m04s / 850ms
    ms=$(( $(now_ms) - $1 ))
    [ "$ms" -ge 0 ] || ms=0
    if [ "$ms" -ge 60000 ]; then
        printf '%dm%02ds' $((ms / 60000)) $(((ms % 60000) / 1000))
    elif [ "$ms" -ge 1000 ]; then
        printf '%d.%ds' $((ms / 1000)) $(((ms % 1000) / 100))
    else
        printf '%dms' "$ms"
    fi
}

load1() {
    cut -d' ' -f1 /proc/loadavg 2>/dev/null || printf '?'
}

strip_ansi() {
    sed "s/$(printf '\033')\[[0-9;]*m//g" 2>/dev/null || cat
}

# kv <line> <key>: the value of key=value anywhere in the line, last one wins.
kv() {
    printf '%s\n' "$1" | tr ' ' '\n' | sed -n "s/^$2=//p" | tail -n 1
}

us_text() { # microseconds -> "1497 us (1.50 ms)"
    case "${1:-}" in
        ''|*[!0-9]*) printf 'n/a' ;;
        *) awk -v v="$1" 'BEGIN { printf "%d us (%.2f ms)", v, v / 1000 }' ;;
    esac
}

suite_ok() { # $1 = log; the last "OK: N" the test framework printed
    strip_ansi <"$1" | sed -n 's/.*OK: \([0-9][0-9]*\).*/\1/p' | tail -n 1
}

suite_err() { # $1 = log; the last "ERR: N" (absent when the suite is clean)
    value=$(strip_ansi <"$1" | sed -n 's/.*ERR: \([0-9][0-9]*\).*/\1/p' | tail -n 1)
    printf '%s' "${value:-0}"
}

# --- run bookkeeping -------------------------------------------------------

mkdir -p .tmp

run_dir=.tmp/matrix-$(date +%Y%m%d-%H%M%S)
if [ -e "$run_dir" ]; then
    run_dir="$run_dir-$$"
fi
mkdir -p "$run_dir"
report=$run_dir/report.md

if [ "$prune" = 1 ]; then
    for old in "$root"/.tmp/matrix-[0-9]*; do
        case "$old" in
            "$root"/.tmp/matrix-[0-9]*) ;;
            *) continue ;;
        esac
        [ -d "$old" ] || continue
        if [ "$old" = "$root/$run_dir" ]; then
            continue
        fi
        rm -rf -- "$old"
        say "pruned earlier run $old"
    done
fi

run_started=$(now_ms)
load_start=$(load1)
load_warn=0
load_notes=
failed_step=
stopped=0
steps=

warn_load() { # $1 = step name, $2 = 1-minute load; nproc/2 is the comfort line
    awk -v l="$2" -v n="$cpus" 'BEGIN { exit !(l + 0 > n / 2) }' || return 0
    load_warn=1
    load_notes="$load_notes
- **WARN** $1: load average $2 on $cpus cpus (> nproc/2) — bench numbers may drift; no retry was attempted"
    say "WARN: load average $2 on $cpus cpus before $1 (> nproc/2): bench numbers may drift (ARCH §15); no retry"
}

add_step() { # name|command|status|duration|load_before|load_after|note
    steps="$steps
$1|$2|$3|$4|$5|$6|$7"
}

step_command() {
    case "$1" in
        build) printf 'JOBS=%s ./dev/build.sh' "$jobs" ;;
        accept) printf './dev/accept.sh' ;;
        win) printf 'JOBS=%s ./dev/win.sh' "$jobs" ;;
        atspi) printf './dev/atspi.sh' ;;
        molc) printf 'bash tools/molc/selftest.sh' ;;
        *) printf '?' ;;
    esac
}

step_build() {
    JOBS=$jobs ./dev/build.sh
}

step_accept() {
    ./dev/accept.sh
}

step_win() {
    JOBS=$jobs ./dev/win.sh
}

step_atspi() {
    ./dev/atspi.sh
}

step_molc() {
    bash tools/molc/selftest.sh
}

run_step() { # name
    name=$1
    cmd=$(step_command "$name")
    log=$run_dir/$name.log
    load_before=$(load1)
    case "$name" in
        accept|win) warn_load "$name" "$load_before" ;;
    esac
    say "step $name: $cmd"
    start=$(now_ms)
    status=ok
    "step_$name" >"$log" 2>&1 || status=FAIL
    duration=$(elapsed "$start")
    load_after=$(load1)
    add_step "$name" "$cmd" "$status" "$duration" "$load_before" "$load_after" '-'
    if [ "$status" = FAIL ]; then
        failed_step=$name
        say "$name FAILED after $duration (log: $log)"
        strip_ansi <"$log" | tail -n 20 >&2
        return 1
    fi
    say "$name ok ($duration, load $load_before -> $load_after)"
    return 0
}

# --- the matrix ------------------------------------------------------------

if [ "$quick" = 1 ]; then
    win_note='skipped by --quick'
    atspi_note='skipped by --quick'
else
    win_note='skipped by --no-win'
    atspi_note='skipped by --no-atspi'
fi

for name in build accept win atspi molc; do
    case "$name" in
        win)
            if [ "$no_win" = 1 ]; then
                add_step win "$(step_command win)" skipped 0 n/a n/a "$win_note"
                continue
            fi
            ;;
        atspi)
            if [ "$no_atspi" = 1 ]; then
                add_step atspi "$(step_command atspi)" skipped 0 n/a n/a "$atspi_note"
                continue
            fi
            ;;
    esac
    if [ "$stopped" = 1 ]; then
        add_step "$name" "$(step_command "$name")" skipped 0 n/a n/a 'not run: an earlier step failed'
        continue
    fi
    if ! run_step "$name"; then
        stopped=1
    fi
done

# --- numbers ---------------------------------------------------------------

build_log=$run_dir/build.log
accept_log=$run_dir/accept.log
win_log=$run_dir/win.log
atspi_log=$run_dir/atspi.log
molc_log=$run_dir/molc.log

native_tests= native_err= win_tests= win_err=
if [ -f "$build_log" ]; then
    native_tests=$(suite_ok "$build_log")
    native_err=$(suite_err "$build_log")
fi
if [ -f "$win_log" ]; then
    win_tests=$(suite_ok "$win_log")
    win_err=$(suite_err "$win_log")
fi

bench1440_default= bench1440_pango= bench4k= compare_line= compare_source= scaled_compare=
budget4k=
gl_idle=
if [ -f "$accept_log" ]; then
    # B14: the app prints the 4K limits it used; report them instead of a
    # hard-coded "16600/25000" in the heading.
    budget4k=$(grep 'accept: budget: ' "$accept_log" | sed 's/^accept: budget: //')
    bench1440_default=$(grep 'accept: ok: renderer=' "$accept_log" | grep 'canvas=2560x1440' | sed -n '1p')
    bench1440_pango=$(grep 'accept: ok: renderer=' "$accept_log" | grep 'canvas=2560x1440' | sed -n '2p')
    bench4k=$(grep 'accept: ok: renderer=' "$accept_log" | grep -v 'canvas=')
    compare_line=$(grep 'accept: compare: todo compare ok' "$accept_log" | tail -n 1)
    compare_source='accept.sh'
    scaled_compare=$(grep 'accept: compare scale=' "$accept_log")
    gl_idle=$(grep 'accept: ok: todo gl-idle ok' "$accept_log" | tail -n 1)
fi

win_bench4k= win_compare= win_idle= win_uia=
if [ -f "$win_log" ]; then
    win_bench4k=$(grep 'todo bench ok' "$win_log" | grep 'canvas=3840x2160')
    win_compare=$(grep 'todo compare ok' "$win_log" | tail -n 1)
    win_idle=$(grep 'todo win32-idle ok' "$win_log")
    win_uia=$(grep 'win32uia: events ' "$win_log" | tail -n 1)
fi

atspi_line=
if [ -f "$atspi_log" ]; then
    atspi_line=$(grep 'todo atspi ok' "$atspi_log" | tail -n 1)
fi
if [ -z "$atspi_line" ] && [ -f "$accept_log" ]; then
    atspi_line=$(grep 'accept: ok: todo atspi ok' "$accept_log" | tail -n 1 | sed 's/^accept: ok: //')
fi

molc_checks=
if [ -f "$molc_log" ]; then
    molc_checks=$(grep 'molc selftest: ' "$molc_log" | grep -v 'molc selftest: OK' | wc -l | tr -d ' ')
fi

# --- report ----------------------------------------------------------------

head_sha=$(git rev-parse HEAD 2>/dev/null || printf '?')
branch=$(git rev-parse --abbrev-ref HEAD 2>/dev/null || printf '?')
finished=$(date '+%Y-%m-%d %H:%M:%S')
total_time=$(elapsed "$run_started")

if [ -n "$failed_step" ]; then
    verdict=FAIL
    exit_code=1
    verdict_detail="step '$failed_step' failed (see $failed_step.log)"
else
    verdict=PASS
    exit_code=0
    verdict_detail="every step that ran passed"
fi

{
    printf '# cxmol matrix report\n\n'
    printf -- '- worktree: `%s`\n' "$root"
    printf -- '- branch: `%s`, HEAD `%s`\n' "$branch" "$head_sha"
    printf -- '- finished: %s (total %s)\n' "$finished" "$total_time"
    printf -- '- cpus: %s, jobs: %s\n' "$cpus" "$jobs"
    printf -- '- flags: %s\n' "$flags"
    printf -- '- load at start (1 min): %s\n' "$load_start"
    printf -- '- logs: `%s`\n' "$run_dir"
    printf '\n## Steps\n\n'
    printf '| step | command | status | duration | load 1m before -> after | note |\n'
    printf '| --- | --- | --- | --- | --- | --- |\n'
    printf '%s\n' "$steps" | while IFS='|' read -r n c s d lb la note; do
        [ -n "$n" ] || continue
        [ -n "$note" ] || note='-'
        printf '| %s | `%s` | %s | %s | %s -> %s | %s |\n' "$n" "$c" "$s" "$d" "${lb:--}" "${la:--}" "$note"
    done
    printf '\n## Numbers\n\n'

    printf '### Suite\n\n'
    printf -- '- native: **%s tests**, ERR %s\n' "${native_tests:-?}" "${native_err:-?}"
    if [ -n "$win_tests" ]; then
        printf -- '- windows: **%s tests**, ERR %s\n' "$win_tests" "${win_err:-?}"
    else
        printf -- '- windows: not run\n'
    fi
    printf '\n'

    printf '### Bench 1440p (CPU, 10k rows, budget p95 <= 4500 us)\n\n'
    if [ -n "$bench1440_default" ]; then
        printf -- '- default text: p50 **%s**, p95 **%s**, max %s, frames %s, rows_painted %s\n' \
            "$(us_text "$(kv "$bench1440_default" p50_us)")" \
            "$(us_text "$(kv "$bench1440_default" p95_us)")" \
            "$(us_text "$(kv "$bench1440_default" max_us)")" \
            "$(kv "$bench1440_default" frames)" "$(kv "$bench1440_default" rows_painted)"
    else
        printf -- '- default text: n/a (accept.sh did not reach the bench)\n'
    fi
    if [ -n "$bench1440_pango" ]; then
        printf -- '- pango shaping: p50 **%s**, p95 **%s**, max %s, frames %s, rows_painted %s\n' \
            "$(us_text "$(kv "$bench1440_pango" p50_us)")" \
            "$(us_text "$(kv "$bench1440_pango" p95_us)")" \
            "$(us_text "$(kv "$bench1440_pango" max_us)")" \
            "$(kv "$bench1440_pango" frames)" "$(kv "$bench1440_pango" rows_painted)"
    fi
    printf '\n'

    printf '### Bench 4K (3840x2160, p95 limits from the app)\n\n'
    if [ -n "$budget4k" ]; then
        printf '%s\n' "$budget4k" | while IFS= read -r line; do
            printf -- '- budget: %s\n' "$line"
        done
        printf '\n'
    else
        printf -- '- budget: n/a (the app printed no budget line)\n\n'
    fi
    if [ -n "$bench4k" ]; then
        printf '%s\n' "$bench4k" | while IFS= read -r line; do
            printf -- '- %s: p95 **%s**\n' \
                "$(kv "$line" renderer)" "$(us_text "$(kv "$line" p95)")"
        done
    else
        printf -- '- n/a (accept.sh did not reach --bench4k)\n'
    fi
    if [ -n "$win_bench4k" ]; then
        printf '%s\n' "$win_bench4k" | while IFS= read -r line; do
            printf -- '- %s (windows): p50 %s, p95 **%s**, max %s\n' \
                "$(kv "$line" renderer)" \
                "$(us_text "$(kv "$line" p50_us)")" \
                "$(us_text "$(kv "$line" p95_us)")" \
                "$(us_text "$(kv "$line" max_us)")"
        done
    fi
    printf '\n'

    printf '### CPU vs GL compare (800x600, mean_abs_diff <= 4, diff_fraction <= 0.03)\n\n'
    if [ -n "$compare_line" ]; then
        printf -- '- %s: mean_abs_diff **%s**, diff_fraction **%s**, max_abs_diff n/a (the gate prints only mean and fraction)\n' \
            "$compare_source" "$(kv "$compare_line" mean_abs_diff)" "$(kv "$compare_line" diff_fraction)"
    elif [ -n "$win_compare" ]; then
        printf -- '- windows (cpu vs win32+gl): mean_abs_diff **%s**, diff_fraction **%s**, max_abs_diff n/a\n' \
            "$(kv "$win_compare" mean_abs_diff)" "$(kv "$win_compare" diff_fraction)"
    else
        printf -- '- n/a (no compare step ran)\n'
    fi
    if [ -n "$win_compare" ] && [ -n "$compare_line" ]; then
        printf -- '- windows (cpu vs win32+gl): mean_abs_diff **%s**, diff_fraction **%s**\n' \
            "$(kv "$win_compare" mean_abs_diff)" "$(kv "$win_compare" diff_fraction)"
    fi
    if [ -n "$scaled_compare" ]; then
        # B5: the same scene at a display density. Both halves rasterize at the
        # physical size, so a magnified glyph atlas moves these numbers.
        printf '%s\n' "$scaled_compare" | while IFS= read -r line; do
            printf -- '- scale %s (cpu vs gl): mean_abs_diff **%s**, diff_fraction **%s**\n' \
                "$(printf '%s\n' "$line" | sed -n 's/.*compare scale=\([0-9.]*\):.*/\1/p')" \
                "$(kv "$line" mean_abs_diff)" \
                "$(kv "$line" diff_fraction)"
        done
    fi
    printf '\n'

    printf '### Win32 idle counters (frames / actions / allocations must be 0)\n\n'
    if [ -n "$win_idle" ]; then
        printf '%s\n' "$win_idle" | while IFS= read -r line; do
            variant=$(printf '%s' "$line" | sed -n 's/.*sh: \(todo\.exe[^:]*\): todo win32-idle ok.*/\1/p')
            printf -- '- `%s` frames=%s idle_frames=%s idle_actions=%s click_frames=%s idle_pool_alloc_delta=%s renderer=%s\n' \
                "${variant:-todo.exe}" "$(kv "$line" frames)" "$(kv "$line" idle_frames)" \
                "$(kv "$line" idle_actions)" "$(kv "$line" click_frames)" \
                "$(kv "$line" idle_pool_alloc_delta)" "$(kv "$line" renderer)"
        done
        if [ -n "$win_uia" ]; then
            printf -- '- UIA events: %s\n' "$(printf '%s' "$win_uia" | sed 's/.*win32uia: //')"
        fi
    else
        printf -- '- not run (no win step)\n'
    fi
    printf '\n'

    printf '### AT-SPI2 live gate\n\n'
    if [ -n "$atspi_line" ]; then
        printf -- '- `%s`\n' "$atspi_line"
    else
        printf -- '- n/a (accept.sh did not reach its AT-SPI line)\n'
    fi
    if [ -n "$gl_idle" ]; then
        printf -- '- GL idle: `%s`\n' "$(printf '%s' "$gl_idle" | sed 's/^accept: ok: //')"
    fi
    printf '\n'

    printf '### Codegen (tools/molc/selftest.sh)\n\n'
    if [ -f "$molc_log" ]; then
        printf -- '- %s checks, %s\n' "${molc_checks:-0}" \
            "$(grep -q 'molc selftest: OK' "$molc_log" && printf 'OK' || printf 'NOT OK')"
    else
        printf -- '- not run\n'
    fi
    printf '\n'

    printf '## Load\n\n'
    printf -- '- cpus: %s, warn threshold (1 min load > nproc/2): %s\n' "$cpus" \
        "$(awk -v n="$cpus" 'BEGIN { printf "%.1f", n / 2 }')"
    printf -- '- start: %s\n' "$load_start"
    printf -- '- before/after every step: see the Steps table\n'
    if [ -n "$load_notes" ]; then
        printf '%s\n' "$load_notes"
    else
        printf -- '- no step started above the threshold\n'
    fi
    printf '\n'

    printf '## Verdict\n\n'
    printf '**%s** — %s.\n' "$verdict" "$verdict_detail"
} >"$report"

# --- stdout summary --------------------------------------------------------

{
    printf 'matrix: logs %s\n' "$run_dir"
    printf 'matrix: steps\n'
    printf '%s\n' "$steps" | while IFS='|' read -r n c s d lb la note; do
        [ -n "$n" ] || continue
        printf '  %-7s %-8s %-8s %s\n' "$n" "$s" "$d" "${note:--}"
    done
    printf 'matrix: numbers\n'
    printf '  suite        native %s tests / ERR %s' "${native_tests:-?}" "${native_err:-?}"
    if [ -n "$win_tests" ]; then
        printf ', windows %s tests / ERR %s' "$win_tests" "${win_err:-?}"
    fi
    printf '\n'
    if [ -n "$bench1440_default" ]; then
        printf '  bench 1440p  p50 %s, p95 %s (budget 4500 us)\n' \
            "$(us_text "$(kv "$bench1440_default" p50_us)")" \
            "$(us_text "$(kv "$bench1440_default" p95_us)")"
    fi
    if [ -n "$bench1440_pango" ]; then
        printf '  bench pango  p50 %s, p95 %s\n' \
            "$(us_text "$(kv "$bench1440_pango" p50_us)")" \
            "$(us_text "$(kv "$bench1440_pango" p95_us)")"
    fi
    if [ -n "$bench4k" ]; then
        printf '%s\n' "$bench4k" | while IFS= read -r line; do
            printf '  bench 4k     %s p95 %s\n' "$(kv "$line" renderer)" "$(us_text "$(kv "$line" p95)")"
        done
    fi
    if [ -n "$budget4k" ]; then
        printf '%s\n' "$budget4k" | while IFS= read -r line; do
            printf '  budget       %s\n' "$line"
        done
    fi
    if [ -n "$win_bench4k" ]; then
        printf '%s\n' "$win_bench4k" | while IFS= read -r line; do
            printf '  bench 4k     %s p95 %s (windows)\n' "$(kv "$line" renderer)" "$(us_text "$(kv "$line" p95_us)")"
        done
    fi
    if [ -n "$compare_line" ]; then
        printf '  compare      mean_abs_diff %s, diff_fraction %s (max_abs_diff not printed by the gate)\n' \
            "$(kv "$compare_line" mean_abs_diff)" "$(kv "$compare_line" diff_fraction)"
    elif [ -n "$win_compare" ]; then
        printf '  compare      mean_abs_diff %s, diff_fraction %s (windows)\n' \
            "$(kv "$win_compare" mean_abs_diff)" "$(kv "$win_compare" diff_fraction)"
    fi
    if [ -n "$win_idle" ]; then
        printf '%s\n' "$win_idle" | while IFS= read -r line; do
            variant=$(printf '%s' "$line" | sed -n 's/.*sh: \(todo\.exe[^:]*\): todo win32-idle ok.*/\1/p')
            printf '  win32 idle   %s frames=%s idle_frames=%s idle_actions=%s click_frames=%s allocs=%s renderer=%s\n' \
                "${variant:-todo.exe}" "$(kv "$line" frames)" "$(kv "$line" idle_frames)" \
                "$(kv "$line" idle_actions)" "$(kv "$line" click_frames)" \
                "$(kv "$line" idle_pool_alloc_delta)" "$(kv "$line" renderer)"
        done
    fi
    if [ -n "$atspi_line" ]; then
        printf '  atspi        nodes=%s write_frames=%s\n' \
            "$(kv "$atspi_line" nodes)" "$(kv "$atspi_line" write_frames)"
    fi
    if [ -n "$molc_checks" ]; then
        printf '  codegen      %s checks ok\n' "$molc_checks"
    fi
    if [ -n "$load_notes" ]; then
        printf '%s\n' "$load_notes" | sed 's/^- /  load WARN    /'
    fi
    printf 'VERDICT: %s — %s\n' "$verdict" "$verdict_detail"
    printf 'report: %s\n' "$report"
}

exit "$exit_code"
