#!/bin/sh
# M0 acceptance gate: build, unit suite (3x, deterministic), hello, counter.
#
#   ./dev/accept.sh
#
# Exits 0 only when every M0 acceptance criterion in docs/ARCH.md §14 holds. Uses a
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

if [ -x ./todo ]; then
    say "todo headless self-check (tree-driven UI, model mutations, idle)"
    todo_line=$(./todo --headless) || fail "todo --headless exited non-zero"
    tg() {
        printf '%s\n' "$todo_line" | sed -n "s/.* $1=\([0-9-]*\).*/\1/p" | tail -1
    }
    [ "$(tg rows)" -ge 1 ] || fail "todo: add did not create a row"
    [ "$(tg deleted)" -ge 1 ] || fail "todo: delete did not remove a row"
    [ "$(tg pool_alloc_delta)" = 0 ] || fail "todo: interaction allocated pool blocks"
    [ "$(tg idle_frames)" = 0 ] || fail "todo: idle frames must be 0, got $(tg idle_frames)"
    [ "$(tg idle_actions)" = 0 ] || fail "todo: idle actions must be 0"
    [ "$(tg idle_pool_alloc_delta)" = 0 ] || fail "todo: idle allocated pool blocks"
    for step in focus type submit add toggle delete; do
        frames=$(tg "${step}_frames")
        [ "$frames" -ge 1 ] && [ "$frames" -le 2 ] || fail "todo: ${step} took $frames frames (want 1..2)"
    done

    say "todo inspector (deterministic dump, theme-independent structure, no addresses)"
./todo --inspector > .tmp/inspector-a.txt 2>&1 || fail "todo --inspector failed"
./todo --inspector > .tmp/inspector-b.txt 2>&1 || fail "todo --inspector failed (second run)"
cmp -s .tmp/inspector-a.txt .tmp/inspector-b.txt || fail "inspector dump is not deterministic"
./todo --theme=dark --inspector > .tmp/inspector-dark.txt 2>&1 || fail "todo --theme=dark --inspector failed"
cmp -s .tmp/inspector-a.txt .tmp/inspector-dark.txt || fail "theme changed the inspector structure"
if grep -q "0x" .tmp/inspector-a.txt; then fail "inspector dump leaks addresses"; fi

say "todo a11y mirror (roles/names/bounds dump, deterministic)"
./todo --a11y > .tmp/a11y-a.txt 2>&1 || fail "todo --a11y failed"
./todo --a11y > .tmp/a11y-b.txt 2>&1 || fail "todo --a11y failed (second run)"
cmp -s .tmp/a11y-a.txt .tmp/a11y-b.txt || fail "a11y dump is not deterministic"
./todo --theme=dark --a11y > .tmp/a11y-dark.txt 2>&1 || fail "todo --theme=dark --a11y failed"
cmp -s .tmp/a11y-a.txt .tmp/a11y-dark.txt || fail "theme changed the a11y dump"

say "AT-SPI2 live client (private session bus, real registry, libatspi assertions)"
if ./dev/atspi.sh > .tmp/atspi-gate.log 2>&1; then
    say "ok: $(grep -o 'todo atspi ok .*' .tmp/atspi-gate.log | tail -n 1)"
else
    cat .tmp/atspi-gate.log >&2
    fail "AT-SPI2 live client gate failed"
fi

say "embedded font blob generator (committed TTF -> C++, two generations identical)"
python3 tools/embed_font.py check \
    --input mol/text/sdl_ttf/DejaVuSans.ttf \
    --label mol/text/sdl_ttf/DejaVuSans.ttf \
    --scratch .tmp \
    >/dev/null || fail "font blob generation is not deterministic"

say "Vulkan shader blob generator (GLSL -> SPIR-V C++, two generations identical)"
python3 tools/embed_spv.py check --root . >/dev/null 2>&1 || fail "Vulkan shader blob generation is not deterministic"

say "todo deterministic stub text backend (--text=stub)"
./todo --text=stub --headless >/dev/null 2>&1 || fail "todo --text=stub --headless failed"

say "todo native text (Pango shaping through the tree-driven UI)"
./todo --text=pango --headless >/dev/null 2>&1 || fail "todo --text=pango --headless failed"

say "todo bench (2560x1440, 10k rows, virtualized, p95 <= 4.5 ms)"
    bench_line=$(./todo --bench) || fail "todo --bench exited non-zero (budget or virtualization violation)"
    bg() {
        printf '%s\n' "$bench_line" | sed -n "s/.* $1=\([0-9-]*\).*/\1/p" | tail -1
    }
    p95=$(bg p95_us)
    [ -n "$p95" ] && [ "$p95" -le 4500 ] || fail "todo bench p95 ${p95:-?} us exceeds 4500 us"
    painted=$(bg rows_painted)
    visible=$(bg rows_visible)
    created=$(bg rows_created)
    [ "$painted" -le $((visible + 2)) ] || fail "todo bench paints $painted rows for $visible visible"
    [ "$created" -le $((visible + 2)) ] || fail "todo bench created $created row views for $visible visible"
    say "ok: $(printf '%s' "$bench_line" | sed 's/^todo bench ok //')"
fi

if [ -x ./todo ]; then
    say "todo pango bench (2560x1440, shaping cache, p95 <= 4.5 ms)"
    pango_bench=$(./todo --text=pango --bench) || fail "todo --text=pango --bench exited non-zero (budget or virtualization violation)"
    pb() {
        printf '%s\n' "$pango_bench" | sed -n "s/.* $1=\([0-9-]*\).*/\1/p" | tail -1
    }
    pango_p95=$(pb p95_us)
    [ -n "$pango_p95" ] && [ "$pango_p95" -le 4500 ] || fail "todo pango bench p95 ${pango_p95:-?} us exceeds 4500 us"
    pango_painted=$(pb rows_painted)
    pango_visible=$(pb rows_visible)
    pango_created=$(pb rows_created)
    [ "$pango_painted" -le $((pango_visible + 2)) ] || fail "todo pango bench paints $pango_painted rows for $pango_visible visible"
    [ "$pango_created" -le $((pango_visible + 2)) ] || fail "todo pango bench created $pango_created row views for $pango_visible visible"
    say "ok: $(printf '%s' "$pango_bench" | sed 's/^todo bench ok //')"
fi

if [ -x ./todo ]; then
    say "todo bench4k (3840x2160, p95 limits from the app: 16.6 ms hardware, 25 ms software GL)"
    bench4k=$(./todo --bench4k) || fail "todo --bench4k exited non-zero"
    printf '%s\n' "$bench4k" | grep -q 'todo bench ok' || fail "todo --bench4k printed no result"
    # B14: one `budget: renderer=<...> p95_limit_us=<...>` line per renderer,
    # printed from mol/gl/budget.h (the actual GL_RENDERER/GL_VENDOR decides
    # between the hardware 16 600 us and the software 25 000 us limit). The gate
    # asserts the limit the app reported instead of hard-coding one and
    # special-casing llvmpipe here.
    printf '%s\n' "$bench4k" | grep -q '^budget: renderer=' || fail "todo --bench4k printed no budget line"
    printf '%s\n' "$bench4k" | grep '^budget: renderer=' | while IFS= read -r line; do
        say "$line"
    done
    while IFS= read -r line; do
        case "$line" in
            *"todo bench ok"*) ;;
            *) continue ;;
        esac
        renderer=$(printf '%s\n' "$line" | sed -n 's/.* renderer=\([a-z0-9+]*\).*/\1/p')
        p95=$(printf '%s\n' "$line" | sed -n 's/.* p95_us=\([0-9]*\).*/\1/p')
        limit=$(printf '%s\n' "$bench4k" | sed -n "s/^budget: renderer=$renderer p95_limit_us=\([0-9]*\).*/\1/p" | tail -n 1)
        [ -n "$p95" ] || fail "todo --bench4k: no p95 for renderer ${renderer:-?}"
        [ -n "$limit" ] || fail "todo --bench4k: renderer ${renderer:-?} printed no budget line"
        [ "$p95" -le "$limit" ] || fail "todo --bench4k: renderer ${renderer:-?} p95 ${p95} us exceeds its ${limit} us budget"
        say "ok: renderer=${renderer:-?} p95=$p95 us (limit $limit)"
    done <<MARK
$bench4k
MARK
fi

if [ -x ./todo ]; then
    say "todo compare (CPU vs GL pixels, mean <= 4/255, edge pixels <= 3%)"
    # Echo the numbers: the assertion and its tolerance are unchanged, but
    # dev/matrix.sh reports the mean/fraction the gate actually saw.
    compare=$(./todo --compare) || fail "todo --compare failed (renderer mismatch or tolerance)"
    say "compare: $(printf '%s\n' "$compare" | tail -n 1)"

    # B5: the same scene at a non-unit display density. Both halves render at
    # the physical size — the CPU display list is scaled and its text backend
    # shapes at style.size * scale, the GPU keeps the logical scene and scales
    # its viewport/scissor and its glyph atlas — so a magnified (not
    # re-rasterized) GL glyph mask shows up as a larger mean/fraction here.
    for scale in 1.25 1.5 2.0; do
        say "todo compare at scale=$scale"
        line=$(./todo --compare --scale=$scale) || fail "todo --compare --scale=$scale failed (renderer mismatch or tolerance)"
        say "compare scale=$scale: $(printf '%s\n' "$line" | tail -n 1)"
    done

    # B13: a shaped-run scene — Latin ligatures, joined Arabic and RTL — through
    # the shaping backend, so the GL atlas is compared against CPU ink that came
    # from shaped glyph ids rather than code points. A code point key paints the
    # isolated forms and shows up as a larger mean/fraction here. Unit scale and
    # one display density (the atlas is keyed by the physical em too).
    for scale in 1 1.25; do
        say "todo compare script scene (ligatures/Arabic/RTL) scale=$scale"
        line=$(./todo --text=pango --compare --script-scene --scale=$scale) || fail "todo --text=pango --compare --script-scene --scale=$scale failed (renderer mismatch or tolerance)"
        say "compare script scale=$scale: $(printf '%s\n' "$line" | tail -n 1)"
    done
fi

say "shot.sh visual check (BMP -> PNG + crops: fails on an empty or unreadable BMP)"
if ./dev/shot.sh --selftest > .tmp/shot-selftest.log 2>&1; then
    say "ok: $(tail -n 1 .tmp/shot-selftest.log)"
else
    cat .tmp/shot-selftest.log >&2
    fail "dev/shot.sh --selftest failed"
fi

if [ -x ./todo ]; then
    say "todo compare vs Vulkan (CPU vs VK pixels, mean <= 4/255, edge pixels <= 3%)"
    # B11: the same scene through mol/vk's offscreen target. The tolerances are the
    # GL ones by construction (the comparison body is shared), so a tolerance
    # failure is a renderer bug, not a policy choice. A host without a usable
    # in-process ICD prints `todo compare skip renderer=cpu,vk reason=...` and stays
    # green: an honest SKIP beats a fabricated pass, and the gate line says which
    # one happened.
    vk_compare=$(./todo --compare --vk) || fail "todo --compare --vk failed (renderer mismatch or tolerance)"
    say "compare vk: $(printf '%s\n' "$vk_compare" | tail -n 1)"
    vk_scaled=$(./todo --compare --vk --scale=1.5) || fail "todo --compare --vk --scale=1.5 failed (density mismatch or tolerance)"
    say "compare vk scale=1.5: $(printf '%s\n' "$vk_scaled" | tail -n 1)"

    # B27: the path is chosen from the device, and the gate must see the modern
    # one wherever the device can record it. The line carries `vk_path=` (and
    # `vk_api=`/`vk_features=`) after the pre-B27 fields, so nothing above
    # changes for the older parsers.
    vk_line=$(printf '%s\n' "$vk_compare" | tail -n 1)

    case "$vk_line" in
        *"vk_path=dynamic"*)
            # The two recorders must agree byte for byte on the same scene: a
            # diff is a transition/clear/blend bug, not a tolerance question.
            vk_classic=$(CX_VK_PATH=classic ./todo --compare --vk --vk-dump=.tmp/vk-classic.rgba) || fail "CX_VK_PATH=classic todo --compare --vk failed"
            case "$vk_classic" in
                *"vk_path=classic"*) ;;
                *) fail "CX_VK_PATH=classic did not record the classic path: $(printf '%s\n' "$vk_classic" | tail -n 1)" ;;
            esac
            vk_dynamic=$(CX_VK_PATH=dynamic ./todo --compare --vk --vk-dump=.tmp/vk-dynamic.rgba) || fail "CX_VK_PATH=dynamic todo --compare --vk failed"
            case "$vk_dynamic" in
                *"vk_path=dynamic"*) ;;
                *) fail "CX_VK_PATH=dynamic did not record the modern path: $(printf '%s\n' "$vk_dynamic" | tail -n 1)" ;;
            esac
            cmp -s .tmp/vk-classic.rgba .tmp/vk-dynamic.rgba || fail "the classic and the modern Vulkan path read back different bytes for the same scene"
            say "ok: vk classic/dynamic readback byte-identical ($(wc -c < .tmp/vk-classic.rgba) bytes)"

            vk_identity=$(./todo --vk-identity) || fail "todo --vk-identity failed (classic and dynamic readbacks differ)"
            case "$vk_identity" in
                *"diff=0"*) say "vk identity: $(printf '%s\n' "$vk_identity" | tail -n 1)" ;;
                *) fail "todo --vk-identity reported a byte diff: $(printf '%s\n' "$vk_identity" | tail -n 1)" ;;
            esac
            ;;
        *"vk_path=classic"*)
            # A device without dynamic rendering (dzn is Vulkan 1.2) legitimately
            # runs only the render pass path; a 1.3+ device must not.
            vk_minor=$(printf '%s\n' "$vk_line" | sed -n 's/.* vk_api=1\.\([0-9]*\)\..*/\1/p')
            if [ -n "$vk_minor" ] && [ "$vk_minor" -ge 3 ]; then
                fail "the device reports Vulkan 1.$vk_minor but only the classic path ran: the modern path did not engage"
            fi
            say "vk: classic path only (device reports Vulkan 1.${vk_minor:-?}: no dynamic rendering)"
            ;;
        *"skip"*) say "vk: SKIP, no ICD visible in-process (classic/dynamic identity not applicable)" ;;
        *) fail "todo --compare --vk printed neither a path nor a SKIP: $vk_line" ;;
    esac
fi

# The one real Vulkan 1.2 device here is Mesa's dzn (Vulkan over D3D12): its ICD
# lives in /usr/local/share/vulkan/icd.d, outside the loader's default search
# path, and its /dev/dxg is only visible to a process started through wsl.exe, so
# the in-process gate above cannot reach it. It is the configuration that proves
# both recorders on 1.2 hardware, so it gets its own step with an honest SKIP.
dzn_icd=/usr/local/share/vulkan/icd.d/dzn_icd.x86_64.json

if [ -f "$dzn_icd" ] && command -v wsl.exe >/dev/null 2>&1 && wsl.exe ls /dev/dxg >/dev/null 2>&1; then
    say "Vulkan on the D3D12 device (dzn): 1.2 with KHR dynamic rendering, classic and modern"
    repo=$(pwd)
    dzn_auto=$(wsl.exe -e sh -lc "cd '$repo' && VK_ICD_FILENAMES=$dzn_icd ./todo --compare --vk" 2>/dev/null | tr -d '\r' | grep '^todo compare' | tail -n 1) || fail "dzn: todo --compare --vk failed"
    case "$dzn_auto" in
        *"vk_path=dynamic"*) say "dzn auto: $(printf '%s\n' "$dzn_auto" | sed 's/.*mean_abs_diff/mean_abs_diff/')" ;;
        *"vk_path=classic"*) say "dzn auto: classic path ($(printf '%s\n' "$dzn_auto" | sed 's/.*vk_api/vk_api/'))" ;;
        "") fail "dzn: todo --compare --vk printed nothing" ;;
        *) fail "dzn: unexpected compare line: $dzn_auto" ;;
    esac
    dzn_classic=$(wsl.exe -e sh -lc "cd '$repo' && VK_ICD_FILENAMES=$dzn_icd CX_VK_PATH=classic ./todo --compare --vk" 2>/dev/null | tr -d '\r' | grep '^todo compare' | tail -n 1) || fail "dzn: CX_VK_PATH=classic todo --compare --vk failed"
    case "$dzn_classic" in
        *"vk_path=classic"*) say "dzn forced classic: $(printf '%s\n' "$dzn_classic" | sed 's/.*vk_path/vk_path/')" ;;
        *) fail "dzn: CX_VK_PATH=classic did not force the render pass path: $dzn_classic" ;;
    esac
    dzn_identity=$(wsl.exe -e sh -lc "cd '$repo' && VK_ICD_FILENAMES=$dzn_icd ./todo --vk-identity" 2>/dev/null | tr -d '\r' | grep '^todo vk identity' | tail -n 1) || fail "dzn: todo --vk-identity failed"
    case "$dzn_identity" in
        *"diff=0"*) say "dzn identity: $(printf '%s\n' "$dzn_identity" | sed 's/.*bytes/bytes/')" ;;
        *) fail "dzn: the two Vulkan paths read back different bytes on 1.2 hardware: $dzn_identity" ;;
    esac
else
    say "dzn: SKIP (no dzn ICD at $dzn_icd or /dev/dxg not reachable)"
fi

say "todo --shot (portable CPU screenshot of the todo scene)"
./todo --shot=.tmp/shot-a.bmp >/dev/null 2>&1 || fail "todo --shot failed"
./todo --shot=.tmp/shot-b.bmp >/dev/null 2>&1 || fail "todo --shot failed on the second run"
cmp -s .tmp/shot-a.bmp .tmp/shot-b.bmp || fail "todo --shot is not deterministic (two runs wrote different BMPs)"
if [ -x dev/shot.sh ]; then
    ./dev/shot.sh .tmp/shot-a.bmp >/dev/null 2>&1 || fail "dev/shot.sh could not read the --shot BMP"
fi
say "ok: --shot deterministic ($(wc -c < .tmp/shot-a.bmp) bytes, text backend $(./todo --text=pango --shot=.tmp/shot-pango.bmp >/dev/null 2>&1 && echo pango || echo default))"

say "todo GL idle (SDL offscreen window + GlRenderer: no idle frames/actions/allocs)"
if ./todo --gl-idle > .tmp/gl-idle.log 2>&1; then
    say "ok: $(cat .tmp/gl-idle.log)"
else
    cat .tmp/gl-idle.log >&2
    fail "todo --gl-idle failed"
fi

if [ "${CX_CROSS:-0}" = 1 ]; then
    say "Windows cross build and native .exe run"
    ./dev/win.sh >/dev/null 2>&1 || fail "cross-build gate failed"
fi

say "M0 ACCEPTED"
say "M1 ACCEPTED"
