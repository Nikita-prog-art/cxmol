#!/bin/sh
# B15 live gate: one interactive session per platform, on a real display.
#
#   ./dev/live.sh                 # Wayland (WSLg or a desktop) + Windows interop
#   ./dev/live.sh --no-win        # Linux branch only
#   ./dev/live.sh --no-linux      # Windows branch only
#
# Linux/WSLg: `todo --live-idle` creates a visible SDL3 window (Wayland; the
# offscreen driver is refused by the app), renders the todo scene through
# GlRenderer, presents real frames with swap() and reads the last frame from the
# GL back buffer before its swap. The BMP under .tmp/ is converted to PNG with a
# dependency-free python3 encoder; the pixel-variety and non-blank counts come
# from the BMP, never from a stored golden image. While the window idles for
# 6 s, this script samples /proc/<pid>/stat (utime+stime, fields 14+15) before
# and after a 3 s window and asserts the process spent ~0 % CPU.
#
# Windows: the cross-built todo.exe runs through WSL interop in the real Windows
# Console session (cmd.exe reports SESSIONNAME=Console): `--gl --win32-idle`
# gives the idle frame/action/allocation/swap counters through a windowed WGL
# surface, and `--gl --win32-shot=<C:\...>` renders one frame, reads the WGL back
# buffer before SwapBuffers and writes it as a BMP; the BMP is copied into
# .tmp/, checked for non-blank pixels and converted to PNG.
#
# Skips honestly with exit 0 when a platform has no display/socket or no WSL
# interop; exits 1 when a branch ran and its numbers are wrong. Scratch is only
# .tmp/ inside this worktree.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$root"

jobs=${JOBS:-4}
do_linux=1
do_win=1
ran=0

say() {
    printf 'live: %s\n' "$*" >&2
}

skip() {
    printf 'live: SKIP %s\n' "$*"
}

fail() {
    printf 'live: FAIL: %s\n' "$*" >&2
    exit 1
}

usage() {
    cat <<'EOF'
usage: dev/live.sh [--no-linux] [--no-win]

  --no-linux   skip the Wayland/WSLg interactive branch
  --no-win     skip the Windows interop branch
  -h|--help    this text

Exit 0 when every branch that ran passed (a branch with no display or no WSL
interop is reported as SKIP); exit 1 on a failed assertion.
EOF
}

while [ $# -gt 0 ]; do
    case "$1" in
        --no-linux)
            do_linux=0
            ;;
        --no-win)
            do_win=0
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            usage >&2
            fail "unknown argument: $1"
            ;;
    esac
    shift
done

mkdir -p .tmp

# The value of key=... in one gate line; the field never contains a space.
kv() {
    printf '%s\n' "$1" | sed -n "s/.* $2=\([^ ]*\).*/\1/p" | tail -n 1
}

is_uint() {
    case "$1" in
        ''|*[!0-9]*) return 1 ;;
    esac

    return 0
}

# A BMP from --live-idle / --win32-shot --gl, decoded without any image library:
# 24-bit BI_RGB, bottom-up (or top-down when the height is negative). Prints
# `pixels=<n> differing=<n> colors=<n> png=<path>` and writes the PNG. The
# differing count is against the top-left pixel; `colors` is sampled every
# fourth pixel and capped by the pixel count, so it only proves "not a flat
# frame", never "this is the expected image".
bmp_to_png() {
    python3 - "$1" "$2" <<'PY'
import struct
import sys
import zlib

src, dst = sys.argv[1], sys.argv[2]
data = open(src, "rb").read()
if data[:2] != b"BM":
    sys.exit("not a BMP (missing BM header)")

offset = struct.unpack_from("<I", data, 10)[0]
header = struct.unpack_from("<I", data, 14)[0]
if header < 40:
    sys.exit("unsupported BMP header size")
width, height = struct.unpack_from("<ii", data, 18)
bpp = struct.unpack_from("<H", data, 28)[0]
compression = struct.unpack_from("<I", data, 30)[0]
if bpp != 24 or compression != 0:
    sys.exit("unsupported BMP: %d bpp, compression %d" % (bpp, compression))
if width <= 0 or height == 0:
    sys.exit("empty BMP")

bottom_up = height > 0
rows_count = abs(height)
stride = (width * 3 + 3) // 4 * 4
rows = []
for y in range(rows_count):
    source = rows_count - 1 - y if bottom_up else y
    start = offset + source * stride
    line = data[start:start + width * 3]
    if len(line) != width * 3:
        sys.exit("truncated BMP scanline")
    # BMP stores BGR; the PNG is RGB. Slice assignment keeps this linear.
    out = bytearray(width * 3)
    out[0::3] = line[2::3]
    out[1::3] = line[1::3]
    out[2::3] = line[0::3]
    rows.append(bytes(out))

first = rows[0][:3]
differing = 0
colors = set()
for line in rows:
    for x in range(0, width * 3, 3):
        if line[x:x + 3] != first:
            differing += 1
    for x in range(0, width * 3, 12):
        colors.add(line[x:x + 3])

raw = b"".join(b"\x00" + line for line in rows)


def chunk(kind, payload):
    body = kind + payload
    return struct.pack(">I", len(payload)) + body + struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF)


png = b"\x89PNG\r\n\x1a\n"
png += chunk(b"IHDR", struct.pack(">IIBBBBB", width, rows_count, 8, 2, 0, 0, 0))
png += chunk(b"IDAT", zlib.compress(raw, 6))
png += chunk(b"IEND", b"")
open(dst, "wb").write(png)
print("pixels=%d differing=%d colors=%d png=%s" % (width * rows_count, differing, len(colors), dst))
PY
}

# utime+stime of /proc/<pid>/stat. Comm may contain spaces and parentheses, so
# cut at the last ')': after that, state is field 1, utime field 14 -> 12.
proc_ticks() {
    sed 's/^[^)]*) //' "/proc/$1/stat" 2>/dev/null | awk '{print $12 + $13}'
}

linux_live() {
    if [ ! -x .build/app/todo ]; then
        say "native binary missing; running dev/build.sh once"
        JOBS="$jobs" ./dev/build.sh >.tmp/live-build.log 2>&1 || fail "dev/build.sh failed (see .tmp/live-build.log)"
    fi

    wayland_dir=
    wayland_display=
    for candidate in "${XDG_RUNTIME_DIR:-}" /mnt/wslg/runtime-dir "/run/user/$(id -u 2>/dev/null || echo 0)"; do
        [ -n "$candidate" ] || continue
        for socket in wayland-0 wayland-1 wayland-2; do
            if [ -S "${candidate%/}/$socket" ]; then
                wayland_dir=${candidate%/}
                wayland_display=$socket
                break
            fi
        done
        if [ -n "$wayland_dir" ]; then
            break
        fi
    done

    if [ -z "$wayland_dir" ]; then
        skip "wayland: no Wayland socket in XDG_RUNTIME_DIR, /mnt/wslg/runtime-dir or /run/user/$(id -u 2>/dev/null || echo 0)"
        return 0
    fi

    ran=1
    bmp=.tmp/live-wayland.bmp
    png=.tmp/live-wayland.png
    log=.tmp/live-wayland.log
    rm -f "$bmp" "$png" "$log"

    say "wayland: $wayland_dir/$wayland_display, window 960x600, 6 s idle sample"
    # DISPLAY is dropped: WSLg advertises :0 without /tmp/.X11-unix, and SDL's
    # X11 backend would block in connect. SDL_VIDEODRIVER pins Wayland; the app
    # refuses the offscreen driver, so this cannot silently go headless.
    env -u DISPLAY \
        SDL_VIDEODRIVER=wayland \
        XDG_RUNTIME_DIR="$wayland_dir" \
        WAYLAND_DISPLAY="$wayland_display" \
        GSETTINGS_BACKEND=memory \
        ./.build/app/todo --live-idle --live-shot="$bmp" >"$log" 2>&1 &
    pid=$!

    ready=
    tries=0
    while [ "$tries" -lt 600 ]; do
        ready=$(grep '^todo live-ready ' "$log" 2>/dev/null | head -n 1 || true)
        if [ -n "$ready" ]; then
            break
        fi
        kill -0 "$pid" 2>/dev/null || break
        sleep 0.05
        tries=$((tries + 1))
    done

    if [ -z "$ready" ]; then
        kill -9 "$pid" 2>/dev/null || true
        wait "$pid" 2>/dev/null || true
        sed -n '1,20p' "$log" >&2 || true
        fail "wayland: the app never reached the live-ready line"
    fi

    platform=$(kv "$ready" platform)
    window=$(kv "$ready" window)
    size=$(kv "$ready" size)
    pixels=$(kv "$ready" pixels)
    frames=$(kv "$ready" frames)
    swaps=$(kv "$ready" swaps)
    nonblank=$(kv "$ready" nonblank)
    app_bmp=$(kv "$ready" bmp)
    renderer=$(kv "$ready" renderer)
    gl_version=$(printf '%s\n' "$ready" | sed -n 's/.* gl=//p')

    say "wayland ready: platform=$platform window=$window size=$size frames=$frames swaps=$swaps nonblank=$nonblank renderer=$renderer"

    [ "$platform" = wayland ] || fail "wayland: the app used the '$platform' video driver, not wayland"
    [ "$renderer" = "sdl+gl" ] || fail "wayland: renderer=$renderer, expected sdl+gl"
    is_uint "$frames" && [ "$frames" -ge 1 ] || fail "wayland: no frame was presented (frames=${frames:-?})"
    is_uint "$swaps" && [ "$swaps" -ge 1 ] || fail "wayland: no swap was counted (swaps=${swaps:-?})"
    [ "$swaps" = "$frames" ] || fail "wayland: frames=$frames but swaps=$swaps"
    is_uint "$nonblank" && [ "$nonblank" -gt 0 ] || fail "wayland: the GL back buffer is a flat frame (nonblank=${nonblank:-?})"
    case "$size" in
        [1-9][0-9]*x[1-9][0-9]*) ;;
        *) fail "wayland: implausible window size '$size'" ;;
    esac

    # CPU of the live process across a 3 s quiet slice of its 6 s idle window.
    # One second of settle first: llvmpipe/EGL may still be draining the warm
    # frames when the ready line appears, and that tail is not idle work.
    # /proc/<pid>/stat is read from this shell, not self-reported by the app.
    sleep 1
    hz=$(getconf CLK_TCK 2>/dev/null || echo 100)
    is_uint "$hz" && [ "$hz" -gt 0 ] || fail "wayland: cannot read CLK_TCK (got '$hz')"

    tick0=$(proc_ticks "$pid")
    is_uint "$tick0" || fail "wayland: cannot read /proc/$pid/stat (process gone)"
    ms0=$(date +%s%3N 2>/dev/null || echo 0)
    sleep 3
    tick1=$(proc_ticks "$pid")
    ms1=$(date +%s%3N 2>/dev/null || echo 0)
    is_uint "$tick1" || fail "wayland: cannot read /proc/$pid/stat after the idle sample"
    is_uint "$ms0" && is_uint "$ms1" && [ "$ms1" -gt "$ms0" ] || fail "wayland: no millisecond clock for the idle sample"

    tick_delta=$((tick1 - tick0))
    idle_ms=$((ms1 - ms0))
    idle_cpu=$(awk -v ticks="$tick_delta" -v hz="$hz" -v ms="$idle_ms" 'BEGIN { printf "%.2f", 100.0 * (ticks / hz) / (ms / 1000.0) }')

    say "wayland idle: ${idle_ms} ms, ${tick_delta} ticks @ ${hz} Hz -> ${idle_cpu}% CPU"

    set +e
    wait "$pid"
    app_status=$?
    set -e

    [ "$app_status" -eq 0 ] || {
        sed -n '1,20p' "$log" >&2 || true
        fail "wayland: --live-idle exited $app_status"
    }

    idle=$(grep '^todo live-idle ok ' "$log" | tail -n 1)
    [ -n "$idle" ] || fail "wayland: the app printed no live-idle summary"
    idle_frames=$(kv "$idle" idle_frames)
    idle_actions=$(kv "$idle" idle_actions)
    idle_events=$(kv "$idle" idle_events)
    idle_allocs=$(kv "$idle" idle_pool_alloc_delta)
    idle_swaps=$(kv "$idle" idle_swaps)
    idle_held=$(kv "$idle" idle_ms)

    is_uint "$idle_allocs" && [ "$idle_allocs" = 0 ] || fail "wayland: idle allocated from the pool ($idle_allocs)"
    is_uint "$idle_swaps" && [ "$idle_swaps" = "$idle_frames" ] || fail "wayland: idle frames=$idle_frames but swaps=$idle_swaps"
    is_uint "$idle_held" && [ "$idle_held" -ge 5000 ] || fail "wayland: the idle window lasted only ${idle_held:-?} ms"
    if [ "$idle_events" = 0 ]; then
        is_uint "$idle_frames" && [ "$idle_frames" = 0 ] || fail "wayland: a quiet window ran $idle_frames frames"
    fi

    awk -v cpu="$idle_cpu" 'BEGIN { exit !(cpu < 1.0) }' || fail "wayland: idle CPU ${idle_cpu}% is not ~0% (limit 1.0%)"

    [ -f "$bmp" ] || fail "wayland: the app wrote no BMP ($bmp)"
    [ "$(dd if="$bmp" bs=1 count=2 2>/dev/null)" = "BM" ] || fail "wayland: $bmp is not a BMP"
    bmp_bytes=$(wc -c <"$bmp")
    [ "$bmp_bytes" -gt 1000 ] || fail "wayland: $bmp is implausibly small ($bmp_bytes bytes)"

    converted=$(bmp_to_png "$bmp" "$png") || fail "wayland: BMP -> PNG conversion failed"
    differing=$(printf '%s\n' "$converted" | sed -n 's/.* differing=\([0-9]*\).*/\1/p')
    colors=$(printf '%s\n' "$converted" | sed -n 's/.* colors=\([0-9]*\).*/\1/p')
    is_uint "$differing" && [ "$differing" -gt 0 ] || fail "wayland: the captured frame has no differing pixels"
    is_uint "$colors" && [ "$colors" -gt 1 ] || fail "wayland: the captured frame is a flat colour"
    [ -f "$png" ] || fail "wayland: no PNG artifact"

    printf 'live: platform=wayland window=%s size=%s frames=%s swaps=%s idle_cpu=%s%% idle_ms=%s idle_frames=%s idle_actions=%s idle_allocs=%s pixels=%s nonblank=%s differing=%s colors=%s png=%s bmp=%s renderer=%s gl="%s"\n' \
        "$window" "$size" "$frames" "$swaps" "$idle_cpu" "$idle_ms" "$idle_frames" "$idle_actions" "$idle_allocs" \
        "$pixels" "$nonblank" "$differing" "$colors" "$png" "$bmp" "$renderer" "$gl_version"
}

win_live() {
    exe=.build-win/app/todo.exe

    if [ ! -f "$exe" ]; then
        if ! command -v nix-shell >/dev/null 2>&1; then
            skip "win32: no cross build ($exe) and no nix-shell for the mingw toolchain"
            return 0
        fi
        say "win32: no $exe; building it once (CX_NO_TEST=1 dev/win.sh)"
        CX_NO_TEST=1 JOBS="$jobs" ./dev/win.sh >.tmp/live-win-build.log 2>&1 || fail "dev/win.sh build failed (see .tmp/live-win-build.log)"
    fi

    if ! command -v cmd.exe >/dev/null 2>&1; then
        skip "win32: no WSL interop (cmd.exe is not in PATH)"
        return 0
    fi

    win_tmp=$(cmd.exe /c 'echo %TEMP%' 2>/dev/null | tr -d '\r' | tail -n 1 || true)
    case "$win_tmp" in
        [A-Za-z]:\\*) ;;
        *)
            skip "win32: no Windows %TEMP% through interop (got '${win_tmp:-none}')"
            return 0
            ;;
    esac

    session=$(cmd.exe /c 'echo %SESSIONNAME%' 2>/dev/null | tr -d '\r' | tail -n 1 || true)
    [ -n "$session" ] || fail "win32: interop reports no Windows session"
    [ "$session" != Services ] || fail "win32: interop is in the Services session, not a real desktop session"

    ran=1
    say "win32: session=$session temp=$win_tmp, todo.exe --gl --win32-idle and --win32-shot"

    idle_log=.tmp/live-win32-idle.log
    if ! idle=$("./$exe" --gl --win32-idle 2>"$idle_log"); then
        sed -n '1,20p' "$idle_log" >&2 || true
        fail "win32: todo.exe --gl --win32-idle failed"
    fi

    idle=$(printf '%s\n' "$idle" | tr -d '\r')
    printf '%s\n' "$idle" | grep -q '^todo win32-idle ok ' || fail "win32: no win32-idle gate line"
    renderer=$(kv "$idle" renderer)
    frames=$(kv "$idle" frames)
    swaps=$(kv "$idle" swaps)
    presents=$(kv "$idle" presents)
    idle_frames=$(kv "$idle" idle_frames)
    idle_actions=$(kv "$idle" idle_actions)
    idle_allocs=$(kv "$idle" idle_pool_alloc_delta)
    click_frames=$(kv "$idle" click_frames)

    [ "$renderer" = "win32+gl" ] || fail "win32: renderer=$renderer, expected win32+gl"
    is_uint "$frames" && [ "$frames" -gt 0 ] || fail "win32: no frame was presented (frames=${frames:-?})"
    is_uint "$swaps" && [ "$swaps" -gt 0 ] || fail "win32: no SwapBuffers was counted (swaps=${swaps:-?})"
    is_uint "$presents" || fail "win32: no present counter"
    [ "$idle_frames" = 0 ] || fail "win32: the idle window ran $idle_frames frames"
    [ "$idle_actions" = 0 ] || fail "win32: the idle window ran $idle_actions actions"
    [ "$idle_allocs" = 0 ] || fail "win32: the idle window allocated $idle_allocs pool blocks"
    case "$click_frames" in
        [1-2]\.\.[12]) ;;
        *) fail "win32: interaction frames outside 1..2 ($click_frames)" ;;
    esac

    shot_dir="$win_tmp\\cxmol-live-$$"
    cmd.exe /c mkdir "$shot_dir" >/dev/null 2>&1 || fail "win32: could not create $shot_dir"
    shot_win="$shot_dir\\live-shot.bmp"
    shot_log=.tmp/live-win32-shot.log
    if ! shot=$("./$exe" --gl --win32-shot="$shot_win" 2>"$shot_log"); then
        sed -n '1,20p' "$shot_log" >&2 || true
        cmd.exe /c rmdir /s /q "$shot_dir" >/dev/null 2>&1 || true
        fail "win32: todo.exe --gl --win32-shot failed"
    fi

    shot=$(printf '%s\n' "$shot" | tr -d '\r')
    shot_path=$(kv "$shot" path)
    shot_width=$(kv "$shot" width)
    shot_height=$(kv "$shot" height)
    shot_nonblank=$(kv "$shot" nonblank)
    shot_swaps=$(kv "$shot" swaps)
    shot_renderer=$(kv "$shot" renderer)

    [ "$shot_renderer" = "win32+gl" ] || fail "win32: shot renderer=$shot_renderer, expected win32+gl"
    is_uint "$shot_width" && [ "$shot_width" -gt 0 ] || fail "win32: shot width=${shot_width:-?}"
    is_uint "$shot_height" && [ "$shot_height" -gt 0 ] || fail "win32: shot height=${shot_height:-?}"
    is_uint "$shot_nonblank" && [ "$shot_nonblank" -gt 0 ] || fail "win32: the GL back buffer is a flat frame (nonblank=${shot_nonblank:-?})"
    is_uint "$shot_swaps" && [ "$shot_swaps" -ge 1 ] || fail "win32: the shot never swapped (swaps=${shot_swaps:-?})"
    case "$shot_path" in
        [A-Za-z]:\\*) ;;
        *) fail "win32: the shot reported a non-Windows path: $shot_path" ;;
    esac

    shot_drive=$(printf '%s' "$shot_path" | cut -c1 | tr 'A-Z' 'a-z')
    shot_tail=$(printf '%s' "$shot_path" | cut -c3- | tr '\\' '/')
    shot_src="/mnt/$shot_drive$shot_tail"
    [ -f "$shot_src" ] || fail "win32: the BMP is not visible from WSL: $shot_src"

    bmp=.tmp/live-win32.bmp
    png=.tmp/live-win32.png
    cp "$shot_src" "$bmp" || fail "win32: could not copy $shot_src"
    cmd.exe /c rmdir /s /q "$shot_dir" >/dev/null 2>&1 || true
    [ "$(dd if="$bmp" bs=1 count=2 2>/dev/null)" = "BM" ] || fail "win32: $bmp is not a BMP"
    bmp_bytes=$(wc -c <"$bmp")
    [ "$bmp_bytes" -gt 1000 ] || fail "win32: $bmp is implausibly small ($bmp_bytes bytes)"

    converted=$(bmp_to_png "$bmp" "$png") || fail "win32: BMP -> PNG conversion failed"
    differing=$(printf '%s\n' "$converted" | sed -n 's/.* differing=\([0-9]*\).*/\1/p')
    colors=$(printf '%s\n' "$converted" | sed -n 's/.* colors=\([0-9]*\).*/\1/p')
    is_uint "$differing" && [ "$differing" -gt 0 ] || fail "win32: the captured frame has no differing pixels"
    is_uint "$colors" && [ "$colors" -gt 1 ] || fail "win32: the captured frame is a flat colour"
    [ -f "$png" ] || fail "win32: no PNG artifact"

    printf 'live: platform=win32 window=win32+gl size=%sx%s frames=%s swaps=%s idle_cpu=n/a idle_frames=%s idle_actions=%s idle_allocs=%s presents=%s nonblank=%s differing=%s colors=%s png=%s bmp=%s session=%s renderer=%s\n' \
        "$shot_width" "$shot_height" "$frames" "$swaps" "$idle_frames" "$idle_actions" "$idle_allocs" \
        "$presents" "$shot_nonblank" "$differing" "$colors" "$png" "$bmp" "$session" "$renderer"
}

if [ "$do_linux" = 1 ]; then
    linux_live
fi
if [ "$do_win" = 1 ]; then
    win_live
fi

if [ "$ran" = 0 ]; then
    say "no platform branch ran (all skipped); nothing to assert"
fi

exit 0
