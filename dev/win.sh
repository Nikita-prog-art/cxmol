#!/bin/sh
# One gate command for the Windows target: build stdwin's Windows libstd.a with
# the nix mingw-clang toolchain, cross-build this project into .build-win, then
# run the produced .exe files natively (WSL interop; no wine, no emulator).
#
#   ./dev/win.sh                # full gate: build, test.exe, counter.exe, todo.exe
#   CX_NO_TEST=1 ./dev/win.sh   # build only, skip the native .exe runs
#   JOBS=8 ./dev/win.sh         # override parallelism (default: nproc)
#
# The gate also exercises the DirectWrite text backend: it stages the committed
# DejaVuSans.ttf at a Windows-visible path and exports CX_DWRITE_FONT, the
# test.exe TextDWrite suite runs against it, `todo.exe --text=dwrite --headless`
# must install the backend and pass the whole self-check, and the Win32
# --win32-idle/--win32-shot gates run again with --text=dwrite so the captured
# window shows real glyphs (the default cross build paints stub tofu).
# An inherited CX_DWRITE_FONT (a path the Windows process can read) is used as is.
#
# Staging is sandbox-independent: the primary location is .tmp/win-stage inside
# this worktree, handed to Windows through its \\wsl.localhost UNC path (the one
# spelling every WSL2 distro has; $WSL_DISTRO_NAME + wslpath decide it) and
# forwarded with WSLENV. /mnt/c is only ever *read* here, so a read-only mount
# under the file sandbox changes nothing; two fallbacks remain for hosts where
# the UNC view is unavailable (a %TEMP% copy performed by cmd.exe itself, then
# the worktree font path) and each one is verified from the Windows side before
# it is used. CX_STAGE_DIR overrides the staging directory (a Linux path).
# BMP outputs stay in %TEMP%: the .exe writes them and this shell only reads the
# result, so they never needed a writable /mnt/c.
#
# The native .build* directories are never touched. stdwin's Windows library and
# the toolchain are cached, so re-runs are incremental and need no network once
# nix has the packages in its store.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$root"

target=x86_64-w64-mingw32
build_dir=.build-win
stdwin_build=third_party/stdwin/.build-win
stdwin_lib=$stdwin_build/libstd.a
nix_clang='pkgsCross.mingw-ucrt-x86_64-llvm.buildPackages.llvmPackages_23.clang'
cc=$target-clang
cxx=$target-clang++
ar=$target-ar
jobs=${JOBS:-$(nproc 2>/dev/null || echo 4)}

say() {
    printf 'dev/win.sh: %s\n' "$*" >&2
}

die() {
    say "$*"
    exit 1
}

# Windows interop helpers.
#
# cmd.exe started from a WSL UNC working directory prints a "UNC paths are not
# supported" banner and falls back to C:\Windows; WSL interop sets exactly that
# cwd, so every interop call here runs from the Windows drive root instead (a
# read-only /mnt/c is fine, it is only the cwd). One helper keeps the banner out
# of the gate log and the exit codes meaningful.
win_cwd=${CX_WIN_CWD:-/mnt/c}

win_cmd() {
    ( cd "$win_cwd" 2>/dev/null && cmd.exe "$@" )
}

# True when a native Windows process can read the Windows path $1. `dir /b` is
# the cheapest check that goes through the same CreateFile path the app uses.
win_visible() {
    win_cmd /c dir /b "$1" >/dev/null 2>&1
}

# Creates a Windows directory (a no-op when it exists).
win_mkdir() {
    win_visible "$1" || win_cmd /c mkdir "$1" >/dev/null 2>&1
    win_visible "$1"
}

command -v nix-shell >/dev/null 2>&1 || die "missing 'nix-shell' in PATH (provides the mingw-clang toolchain)"
command -v python3 >/dev/null 2>&1 || die "missing 'python3' in PATH"
command -v wslpath >/dev/null 2>&1 || die "missing 'wslpath' in PATH (WSL interop provides the Windows paths)"
command -v cmd.exe >/dev/null 2>&1 || die "cmd.exe is missing from PATH (WSL interop is required for the Win32 gates)"
[ -d third_party/stdwin ] || die "third_party/stdwin is missing; run dev/wt.sh or 'git submodule update --init'"
[ -x third_party/stdwin/build ] || die "third_party/stdwin/build is missing; the stdwin submodule is not initialized"

if [ -f "$stdwin_lib" ]; then
    say "step 1/3: stdwin Windows library already built: $stdwin_lib"
else
    say "step 1/3: building stdwin Windows libstd.a into $stdwin_build (first run takes a few minutes)"
    nix-shell -p "$nix_clang" --run "
        set -eu
        for tool in '$cc' '$cxx' '$ar'; do
            command -v \"\$tool\" >/dev/null || {
                echo \"dev/win.sh: '\$tool' is not in the nix mingw shell\" >&2
                exit 1
            }
        done
        cd '$root/third_party/stdwin'
        CC='$cc' CXX='$cxx' AR='$ar' \
            ./build --target '$target' -B .build-win libstd
    " || die "stdwin Windows build failed"
    [ -f "$stdwin_lib" ] || die "stdwin Windows build produced no $stdwin_lib"
    say "built $stdwin_lib"
fi

# Vulkan headers for the cross build: nixpkgs ships them header-only, so the
# Windows binary can use the real struct layouts instead of compiling mol/vk out.
# An inherited CX_VK_INCLUDE wins (a caller may point at a local SDK); a missing
# one is not an error, it just leaves the backend on its honest SKIP path.
vk_include=${CX_VK_INCLUDE:-}

if [ -z "$vk_include" ] && command -v nix-build >/dev/null 2>&1; then
    vk_root=$(nix-build '<nixpkgs>' -A vulkan-headers --no-out-link 2>/dev/null || true)

    if [ -n "$vk_root" ] && [ -f "$vk_root/include/vulkan/vulkan_core.h" ]; then
        vk_include=$vk_root/include
    fi
fi

if [ -n "$vk_include" ]; then
    say "vulkan headers: $vk_include"
else
    say "vulkan headers: none found; mol/vk compiles to its SKIP path"
fi

say "step 2/3: cross-building $target into $build_dir ($jobs jobs)"
targets=$(./build --target "$target" -B "$build_dir" --list) || die "target list failed"
printf '%s\n' "$targets" | grep -qx test || die "target list does not contain 'test'"
say "targets: $(printf '%s ' $targets)"

nix-shell -p "$nix_clang" --run "
    set -eu
    for tool in '$cc' '$cxx' '$ar'; do
        command -v \"\$tool\" >/dev/null || {
            echo \"dev/win.sh: '\$tool' is not in the nix mingw shell\" >&2
            exit 1
        }
    done
    cd '$root'
    CC='$cc' CXX='$cxx' AR='$ar' \
    CX_STDWIN_LIB='$root/$stdwin_lib' \
    CX_VK_INCLUDE='$vk_include' \
        ./build --target '$target' -B '$build_dir' -j '$jobs'
" || die "Windows cross build failed"

if [ "${CX_NO_TEST:-0}" = 1 ]; then
    say "CX_NO_TEST=1: skipping the native .exe runs"
    exit 0
fi

say "step 3/4: staging the committed font for DirectWrite"
# DirectWrite cannot use the "DejaVu Sans" family (Windows has none) and a .exe
# started from WSL cannot rely on a Linux path, so the backend reads a
# Windows-visible TTF named by CX_DWRITE_FONT. The copy is staged inside the
# worktree and handed over as its \\wsl.localhost UNC path (the primary path
# takes no writable /mnt/c at all); when the Windows side cannot read that UNC
# view the gate falls back to a %TEMP% copy made by cmd.exe itself, then to the
# committed font's own UNC path. An inherited CX_DWRITE_FONT wins: that is how a
# CI or a sandbox hosts the asset elsewhere.
stage_dir=${CX_STAGE_DIR:-$root/.tmp/win-stage}
mkdir -p "$stage_dir" || die "could not create the staging directory $stage_dir"
# The Windows spelling of the staging directory. wslpath derives the server
# (\\wsl.localhost on WSL2, \\wsl$ on older hosts) and the distro name.
stage_win=$(wslpath -w "$stage_dir" 2>/dev/null) || stage_win=
case "$stage_win" in
    '\\'*) ;;
    *) stage_win= ;;
esac
staged_ttf=$stage_dir/DejaVuSans.ttf
cp mol/text/sdl_ttf/DejaVuSans.ttf "$staged_ttf" || die "could not stage the font into $staged_ttf"

dwrite_font=${CX_DWRITE_FONT:-}
font_source=inherited
if [ -z "$dwrite_font" ] && [ -n "$stage_win" ] && win_visible "$stage_win\\DejaVuSans.ttf"; then
    dwrite_font="$stage_win\\DejaVuSans.ttf"
    font_source=worktree
fi
if [ -z "$dwrite_font" ]; then
    # Fallback 1: let cmd.exe copy the staged file into %TEMP%; Windows writes
    # it, so a read-only /mnt/c from this shell does not matter.
    win_temp=$(win_cmd /c 'echo %TEMP%' 2>/dev/null | tr -d '\r' | tail -n 1) || win_temp=
    case "$win_temp" in
        [A-Za-z]:\\*) ;;
        *) win_temp= ;;
    esac
    if [ -n "$stage_win" ] && [ -n "$win_temp" ] && win_mkdir "$win_temp\\cxmol-dwrite"; then
        win_cmd /c copy /y "$stage_win\\DejaVuSans.ttf" "$win_temp\\cxmol-dwrite\\DejaVuSans.ttf" >/dev/null 2>&1 || true
        if win_visible "$win_temp\\cxmol-dwrite\\DejaVuSans.ttf"; then
            dwrite_font="$win_temp\\cxmol-dwrite\\DejaVuSans.ttf"
            font_source=temp
        fi
    fi
fi
if [ -z "$dwrite_font" ]; then
    # Last resort: the committed file's own UNC path, in place.
    dwrite_font=$(wslpath -w "$root/mol/text/sdl_ttf/DejaVuSans.ttf" 2>/dev/null) || dwrite_font=
    [ -n "$dwrite_font" ] || die "could not derive a Windows path for the DirectWrite font (is wslpath working?)"
    font_source=worktree-source
    say "warning: no Windows-visible staging path; using the committed font path directly"
fi
export CX_DWRITE_FONT="$dwrite_font"
# WSL interop only forwards variables named in WSLENV to a Windows process; the
# value is a Windows path, so no /p translation flag.
case "${WSLENV:-}" in
    *CX_DWRITE_FONT*) ;;
    "") export WSLENV=CX_DWRITE_FONT ;;
    *) export WSLENV="$WSLENV:CX_DWRITE_FONT" ;;
esac
say "staging: dir=$stage_dir windows=$stage_win source=$font_source window_cwd=$win_cwd"
say "DirectWrite font: $CX_DWRITE_FONT"

say "step 4/4: running the Windows binaries natively (WSL interop)"
mkdir -p .tmp
log=.tmp/win-test.log
if ! "./$build_dir/tst/test.exe" >"$log" 2>&1; then
    tail -n 20 "$log" >&2
    die "test.exe failed"
fi
if grep -q 'ERR' "$log"; then
    tail -n 20 "$log" >&2
    die "test.exe reported ERR"
fi
grep -q 'OK:' "$log" || die "test.exe printed no OK summary"
# The Win32 host tests live in mol/host/win32_ut.cpp and are part of test.exe;
# a gate that silently lost them (a stale object, a wrong guard) must not pass.
grep -q 'HostWin32::' "$log" || die "test.exe did not run the HostWin32 suite"
grep -q 'HostWin32Uia::' "$log" || die "test.exe did not run the HostWin32Uia suite"
# B3 rule: the Windows build has no SDL3 host, so UIA is Win32-host-only. The
# line is printed by HostSDL3::WindowsBuildHasNoSdl3Window; the exact match
# fails if a future Windows build gains SDL3 without the provider work
# (docs/ARCH.md §10 records the rule and the wndproc-subclass path).
grep -q 'HostSDL3::' "$log" || die "test.exe did not run the HostSDL3 suite"
# WSL interop gives the .exe's stdout CRLF line endings; strip the CR while
# capturing, so both the exact match and the echoed line are clean.
sdl3_host=$(grep '^sdl3: windows ' "$log" | tail -n 1 | tr -d '\r')
[ -n "$sdl3_host" ] || die "test.exe printed no sdl3 Windows host line"
[ "$sdl3_host" = 'sdl3: windows compiled=0 uia=win32-only' ] || die "the Windows build claims an SDL3 host ($sdl3_host); B3 rule: Win32 host on Windows (docs/ARCH.md §10)"
say "test.exe: $sdl3_host"
# UIA events: the live client must attach and receive the scripted focus,
# property, structure and text-changed events. A silent fallback (live=0) fails
# the gate; the text= field also proves B22's subscription is in the line and
# not merely in a comment.
uia_events=$(grep '^win32uia: events ' "$log" | tail -n 1)
[ -n "$uia_events" ] || die "test.exe printed no win32uia events line"
case "$uia_events" in
    *live=1*text=*) ;;
    *) die "the UIA event client did not run live or reported no text channel: $uia_events" ;;
esac
say "test.exe: $uia_events"
# The DirectWrite suite is the only place the Windows text backend is exercised;
# a gate that silently skipped it must not pass.
grep -q 'TextDWrite::' "$log" || die "test.exe did not run the TextDWrite suite"
clean_log=$(tr -d '\033' <"$log" | sed 's/\[[0-9;]*m//g')
say "test.exe: $(printf '%s\n' "$clean_log" | grep 'OK:' | tail -n 1)"
printf '%s\n' "$clean_log" | grep '^win32host:' | while IFS= read -r line; do
    say "test.exe: $line"
done

if ! counter=$("./$build_dir/app/counter.exe" --headless); then
    die "counter.exe --headless failed"
fi
say "counter.exe: $counter"

if ! todo=$("./$build_dir/app/todo.exe" --headless); then
    die "todo.exe --headless failed"
fi
say "todo.exe: $todo"

# The DirectWrite backend on the real tree: the app must install it (checked on
# stderr) and the whole headless self-check must stay green with it.
dwrite_log=.tmp/win-todo-dwrite.log
if ! dwrite_todo=$("./$build_dir/app/todo.exe" --text=dwrite --headless 2>"$dwrite_log"); then
    cat "$dwrite_log" >&2
    die "todo.exe --text=dwrite --headless failed"
fi
grep -q 'text backend=dwrite' "$dwrite_log" || die "todo.exe --text=dwrite did not install the DirectWrite backend"
say "todo.exe (dwrite): $dwrite_todo"

# M2: the CPU and Win32+GL renderers must agree and both hold the 60 fps 4K gate.
if [ -x "./$build_dir/app/todo.exe" ]; then
    if ! compare=$("./$build_dir/app/todo.exe" --compare); then
        die "todo.exe --compare failed (CPU vs win32+gl pixels)"
    fi
    say "todo.exe: $compare"

    # Vulkan on the Windows driver, when one is installed: the same comparison
    # the Linux accept gate runs on lavapipe, but here the ICD is the vendor's
    # (Intel Iris Xe reports Vulkan 1.4). No ICD is an honest SKIP, not a
    # failure, so this check never turns a machine without Vulkan red.
    if ! vk_compare=$("./$build_dir/app/todo.exe" --compare --vk 2>&1); then
        die "todo.exe --compare --vk failed (CPU vs Vulkan pixels)"
    fi
    case "$vk_compare" in
        *"todo compare ok renderer=cpu,vk"*) say "todo.exe: $vk_compare" ;;
        *SKIP*) say "todo.exe: $vk_compare (no Vulkan ICD; the Windows driver runs nothing here)" ;;
        *) die "todo.exe --compare --vk printed neither a comparison nor a SKIP: $vk_compare" ;;
    esac

    # B27: both Vulkan paths on the vendor driver. `--vk-identity` records one
    # scene with the classic render pass and with dynamic rendering in one
    # process (one device) and compares the readback bytes: a difference is a
    # transition/clear/blend bug, not a tolerance. The auto choice must be the
    # modern path wherever the driver supports it (the Intel driver reports
    # Vulkan 1.4); a driver that only has the classic path stays honest.
    case "$vk_compare" in
        *"vk_path=dynamic"*)
            if ! vk_identity=$("./$build_dir/app/todo.exe" --vk-identity 2>&1); then
                die "todo.exe --vk-identity failed (classic and modern readbacks differ)"
            fi
            case "$vk_identity" in
                *"diff=0"*) say "todo.exe: $vk_identity" ;;
                *) die "todo.exe --vk-identity reported a byte diff: $vk_identity" ;;
            esac
            ;;
        *"vk_path=classic"*)
            vk_minor=$(printf '%s\n' "$vk_compare" | sed -n 's/.* vk_api=1\.\([0-9]*\)\..*/\1/p')
            if [ -n "$vk_minor" ] && [ "$vk_minor" -ge 3 ]; then
                die "the Windows driver reports Vulkan 1.$vk_minor but only the classic path ran"
            fi
            say "todo.exe: classic Vulkan path only (driver reports Vulkan 1.${vk_minor:-?}: no dynamic rendering)"
            ;;
    esac

    if ! bench4k=$("./$build_dir/app/todo.exe" --bench4k); then
        die "todo.exe --bench4k failed (4K renderer gate)"
    fi
    printf '%s\n' "$bench4k" | while IFS= read -r line; do
        case "$line" in
            *"todo bench ok"* | "budget: "*) say "todo.exe: $line" ;;
        esac
    done
    printf '%s\n' "$bench4k" | grep -q "renderer=win32+gl" || die "todo.exe --bench4k printed no win32+gl result"
    # B14: the limit comes from the actual GL renderer (mol/gl/budget.h); the
    # app must name it for the win32+gl run, and the exit code already enforces
    # the p95 it printed.
    printf '%s\n' "$bench4k" | grep -q '^budget: renderer=win32+gl ' || die "todo.exe --bench4k printed no win32+gl budget line"
fi

# Win32 interactive-host gates: the headless scripted sequence through a real
# hidden window (idle must stay at zero frames/actions/allocations) and a GDI
# capture of the real present path. The .exe writes the BMP and this shell only
# reads it, so the output goes to the Windows %TEMP% (created by cmd.exe, no
# writable /mnt/c needed) and is copied into the repository .tmp/ afterwards.
win_tmp=$(win_cmd /c echo %TEMP% 2>/dev/null | tr -d '\r')
case "$win_tmp" in
    [A-Za-z]:\\*) ;;
    *) die "could not resolve a local Windows %TEMP% directory (got '$win_tmp')" ;;
esac
shot_dir="$win_tmp\\cxmol-win-$$"
# Separate argv (not one quoted command string): WSL interop then hands cmd a
# normal `mkdir "C:\..."` and a %TEMP% path with spaces still works.
win_mkdir "$shot_dir" || die "could not create the Windows temp dir $shot_dir"
shot_win="$shot_dir\\todo-shot.bmp"

if ! idle=$("./$build_dir/app/todo.exe" --win32-idle); then
    die "todo.exe --win32-idle failed"
fi
say "todo.exe: $idle"
printf '%s\n' "$idle" | grep -q '^todo win32-idle ok ' || die "todo.exe --win32-idle printed no gate line"
printf '%s\n' "$idle" | grep -q 'idle_frames=0' || die "todo.exe --win32-idle ran idle frames"
printf '%s\n' "$idle" | grep -q 'idle_actions=0' || die "todo.exe --win32-idle ran idle actions"
printf '%s\n' "$idle" | grep -q 'idle_pool_alloc_delta=0' || die "todo.exe --win32-idle allocated while idle"
click_range=$(printf '%s\n' "$idle" | sed -n 's/.* click_frames=\([0-9][0-9]*\)\.\.\([0-9][0-9]*\) .*/\1 \2/p')
[ -n "$click_range" ] || die "todo.exe --win32-idle printed no click_frames range"
# shellcheck disable=SC2086
set -- $click_range
[ "$1" -ge 1 ] && [ "$2" -le 2 ] && [ "$1" -le "$2" ] || die "todo.exe --win32-idle reported interaction frames outside 1..2 ($1..$2)"
printf '%s\n' "$idle" | grep -q 'renderer=win32' || die "todo.exe --win32-idle did not name the win32 renderer"
# HiDPI: a logical canvas presented into a bigger window is stretched by the
# window system (COLORONCOLOR = nearest neighbour), which turns every stroke into
# a 1.25 px block. The CPU path must therefore paint at the physical size; the
# canvas equals pixelSize() whenever the window is scaled.
idle_scale=$(printf '%s\n' "$idle" | sed -n 's/.* scale=\([0-9.]*\) .*/\1/p')
idle_pixels=$(printf '%s\n' "$idle" | sed -n 's/.* pixels=\([0-9]*x[0-9]*\) .*/\1/p')
idle_canvas=$(printf '%s\n' "$idle" | sed -n 's/.* canvas=\([0-9]*x[0-9]*\).*/\1/p')
[ -n "$idle_scale" ] && [ -n "$idle_pixels" ] && [ -n "$idle_canvas" ] || die "todo.exe --win32-idle printed no scale/pixels/canvas fields"
if [ "$idle_scale" != "1.00" ] && [ "$idle_canvas" != "$idle_pixels" ]; then
    die "todo.exe --win32-idle paints a $idle_canvas canvas into $idle_pixels pixels at scale $idle_scale (the window system would stretch it)"
fi
say "todo.exe: dpi scale=$idle_scale canvas=$idle_canvas pixels=$idle_pixels"

if ! shot=$("./$build_dir/app/todo.exe" --win32-shot="$shot_win"); then
    die "todo.exe --win32-shot failed"
fi
say "todo.exe: $shot"
printf '%s\n' "$shot" | grep -q '^todo win32-shot ok path=' || die "todo.exe --win32-shot printed no gate line"
shot_path=$(printf '%s\n' "$shot" | sed -n 's/.* path=\([^ ]*\) width=.*/\1/p')
[ -n "$shot_path" ] || die "todo.exe --win32-shot printed no path"
shot_dims=$(printf '%s\n' "$shot" | sed -n 's/.* width=\([0-9][0-9]*\) height=\([0-9][0-9]*\) nonblank=\([0-9][0-9]*\).*/\1 \2 \3/p')
[ -n "$shot_dims" ] || die "todo.exe --win32-shot printed no dimensions"
# shellcheck disable=SC2086
set -- $shot_dims
[ "$1" -gt 0 ] && [ "$2" -gt 0 ] && [ "$3" -gt 0 ] || die "todo.exe --win32-shot reported an empty or blank capture"
case "$shot_path" in
    [A-Za-z]:\\*) ;;
    *) die "todo.exe --win32-shot reported a non-Windows path: $shot_path" ;;
esac
shot_drive=$(printf '%s' "$shot_path" | cut -c1 | tr 'A-Z' 'a-z')
shot_tail=$(printf '%s' "$shot_path" | cut -c3- | tr '\\' '/')
shot_src="/mnt/$shot_drive$shot_tail"
[ -f "$shot_src" ] || die "the BMP is not visible from WSL: $shot_src"
mkdir -p .tmp
shot_copy=.tmp/win32-shot.bmp
cp "$shot_src" "$shot_copy" || die "could not copy $shot_src into $shot_copy"
[ "$(dd if="$shot_copy" bs=1 count=2 2>/dev/null)" = "BM" ] || die "$shot_copy is not a BMP (missing BM header)"
shot_size=$(wc -c <"$shot_copy")
[ "$shot_size" -gt 1000 ] || die "$shot_copy is implausibly small ($shot_size bytes)"
say "win32-shot: $shot_copy (${shot_size} bytes, ${1}x${2} nonblank=${3})"

# The same real window with the DirectWrite text backend. The cross build has no
# SDL_ttf/Pango, so the default capture above paints the deterministic stub's
# tofu boxes; this run must install DirectWrite and capture real glyphs.
dwrite_idle_log=.tmp/win32-idle-dwrite.log
if ! idle_dwrite=$("./$build_dir/app/todo.exe" --text=dwrite --win32-idle 2>"$dwrite_idle_log"); then
    cat "$dwrite_idle_log" >&2
    die "todo.exe --text=dwrite --win32-idle failed"
fi
say "todo.exe (dwrite): $idle_dwrite"
printf '%s\n' "$idle_dwrite" | grep -q '^todo win32-idle ok ' || die "todo.exe --text=dwrite --win32-idle printed no gate line"
printf '%s\n' "$idle_dwrite" | grep -q 'idle_frames=0' || die "todo.exe --text=dwrite --win32-idle ran idle frames"
printf '%s\n' "$idle_dwrite" | grep -q 'idle_actions=0' || die "todo.exe --text=dwrite --win32-idle ran idle actions"
printf '%s\n' "$idle_dwrite" | grep -q 'renderer=win32' || die "todo.exe --text=dwrite --win32-idle did not name the win32 renderer"
grep -q 'text backend=dwrite' "$dwrite_idle_log" || die "todo.exe --text=dwrite --win32-idle did not install the DirectWrite backend"

shot_win_dwrite="$shot_dir\\todo-shot-dwrite.bmp"
dwrite_shot_log=.tmp/win32-shot-dwrite.log
if ! shot_dwrite=$("./$build_dir/app/todo.exe" --text=dwrite --win32-shot="$shot_win_dwrite" 2>"$dwrite_shot_log"); then
    cat "$dwrite_shot_log" >&2
    die "todo.exe --text=dwrite --win32-shot failed"
fi
say "todo.exe (dwrite): $shot_dwrite"
grep -q 'text backend=dwrite' "$dwrite_shot_log" || die "todo.exe --text=dwrite --win32-shot did not install the DirectWrite backend"
printf '%s\n' "$shot_dwrite" | grep -q '^todo win32-shot ok path=' || die "todo.exe --text=dwrite --win32-shot printed no gate line"
dwrite_path=$(printf '%s\n' "$shot_dwrite" | sed -n 's/.* path=\([^ ]*\) width=.*/\1/p')
dwrite_dims=$(printf '%s\n' "$shot_dwrite" | sed -n 's/.* width=\([0-9][0-9]*\) height=\([0-9][0-9]*\) nonblank=\([0-9][0-9]*\).*/\1 \2 \3/p')
[ -n "$dwrite_path" ] && [ -n "$dwrite_dims" ] || die "todo.exe --text=dwrite --win32-shot printed no path/dimensions"
case "$dwrite_path" in
    [A-Za-z]:\\*) ;;
    *) die "todo.exe --text=dwrite --win32-shot reported a non-Windows path: $dwrite_path" ;;
esac
dwrite_drive=$(printf '%s' "$dwrite_path" | cut -c1 | tr 'A-Z' 'a-z')
dwrite_tail=$(printf '%s' "$dwrite_path" | cut -c3- | tr '\\' '/')
dwrite_src="/mnt/$dwrite_drive$dwrite_tail"
[ -f "$dwrite_src" ] || die "the DirectWrite BMP is not visible from WSL: $dwrite_src"
dwrite_copy=.tmp/win32-shot-dwrite.bmp
cp "$dwrite_src" "$dwrite_copy" || die "could not copy $dwrite_src into $dwrite_copy"
[ "$(dd if="$dwrite_copy" bs=1 count=2 2>/dev/null)" = "BM" ] || die "$dwrite_copy is not a BMP (missing BM header)"
dwrite_size=$(wc -c <"$dwrite_copy")
[ "$dwrite_size" -gt 1000 ] || die "$dwrite_copy is implausibly small ($dwrite_size bytes)"
# The stub capture (tofu) and the DirectWrite capture (real glyphs) must not be
# the same image: identical pixels mean --text=dwrite never reached the paint.
if cmp -s "$shot_copy" "$dwrite_copy"; then
    die "the DirectWrite capture is pixel-identical to the stub capture (the backend did not paint)"
fi
say "win32-shot (dwrite): $dwrite_copy (${dwrite_size} bytes, $dwrite_dims)"
win_cmd /c rmdir /s /q "$shot_dir" >/dev/null 2>&1 || true

# M5a: the interactive Win32+GL path. The same hidden, never-activated window,
# now through the host's windowed WGL surface (default framebuffer, SwapBuffers)
# plus the GlRenderer: the scripted sequence must render through GL and swap,
# while the idle window stays at zero frames/actions/allocations/swaps; the shot
# renders through GL and reads the frame back with glReadPixels from the back
# buffer before SwapBuffers (a windowed GL surface is not reliably
# GDI-readable). This block only adds checks; it is independent of the gates
# above and keeps its own Windows temp dir.
gl_idle_log=.tmp/win32-gl-idle.log
if ! gl_idle=$("./$build_dir/app/todo.exe" --gl --win32-idle 2>"$gl_idle_log"); then
    cat "$gl_idle_log" >&2
    die "todo.exe --gl --win32-idle failed"
fi
say "todo.exe (gl): $gl_idle"
printf '%s\n' "$gl_idle" | grep -q '^todo win32-idle ok ' || die "todo.exe --gl --win32-idle printed no gate line"
printf '%s\n' "$gl_idle" | grep -q 'renderer=win32+gl' || die "todo.exe --gl --win32-idle did not render through win32+gl"
printf '%s\n' "$gl_idle" | grep -q 'idle_frames=0' || die "todo.exe --gl --win32-idle ran idle frames"
printf '%s\n' "$gl_idle" | grep -q 'idle_actions=0' || die "todo.exe --gl --win32-idle ran idle actions"
printf '%s\n' "$gl_idle" | grep -q 'idle_pool_alloc_delta=0' || die "todo.exe --gl --win32-idle allocated while idle"
gl_click_range=$(printf '%s\n' "$gl_idle" | sed -n 's/.* click_frames=\([0-9][0-9]*\)\.\.\([0-9][0-9]*\) .*/\1 \2/p')
[ -n "$gl_click_range" ] || die "todo.exe --gl --win32-idle printed no click_frames range"
# shellcheck disable=SC2086
set -- $gl_click_range
[ "$1" -ge 1 ] && [ "$2" -le 2 ] && [ "$1" -le "$2" ] || die "todo.exe --gl --win32-idle reported interaction frames outside 1..2 ($1..$2)"
if grep -q 'using the CPU path' "$gl_idle_log"; then
    die "todo.exe --gl --win32-idle fell back to the CPU present path"
fi

gl_shot_dir="$win_tmp\\cxmol-gl-$$"
win_mkdir "$gl_shot_dir" || die "could not create the Windows temp dir $gl_shot_dir"
gl_shot_win="$gl_shot_dir\\todo-shot-gl.bmp"
gl_shot_log=.tmp/win32-gl-shot.log
if ! gl_shot=$("./$build_dir/app/todo.exe" --gl --win32-shot="$gl_shot_win" 2>"$gl_shot_log"); then
    cat "$gl_shot_log" >&2
    die "todo.exe --gl --win32-shot failed"
fi
say "todo.exe (gl): $gl_shot"
printf '%s\n' "$gl_shot" | grep -q '^todo win32-shot ok path=' || die "todo.exe --gl --win32-shot printed no gate line"
printf '%s\n' "$gl_shot" | grep -q 'renderer=win32+gl' || die "todo.exe --gl --win32-shot did not render through win32+gl"
gl_shot_path=$(printf '%s\n' "$gl_shot" | sed -n 's/.* path=\([^ ]*\) width=.*/\1/p')
gl_shot_dims=$(printf '%s\n' "$gl_shot" | sed -n 's/.* width=\([0-9][0-9]*\) height=\([0-9][0-9]*\) nonblank=\([0-9][0-9]*\).*/\1 \2 \3/p')
[ -n "$gl_shot_path" ] && [ -n "$gl_shot_dims" ] || die "todo.exe --gl --win32-shot printed no path/dimensions"
case "$gl_shot_path" in
    [A-Za-z]:\\*) ;;
    *) die "todo.exe --gl --win32-shot reported a non-Windows path: $gl_shot_path" ;;
esac
# shellcheck disable=SC2086
set -- $gl_shot_dims
[ "$1" -gt 0 ] && [ "$2" -gt 0 ] && [ "$3" -gt 0 ] || die "todo.exe --gl --win32-shot reported an empty or blank capture"
gl_drive=$(printf '%s' "$gl_shot_path" | cut -c1 | tr 'A-Z' 'a-z')
gl_tail=$(printf '%s' "$gl_shot_path" | cut -c3- | tr '\\' '/')
gl_src="/mnt/$gl_drive$gl_tail"
[ -f "$gl_src" ] || die "the GL BMP is not visible from WSL: $gl_src"
gl_copy=.tmp/win32-shot-gl.bmp
cp "$gl_src" "$gl_copy" || die "could not copy $gl_src into $gl_copy"
[ "$(dd if="$gl_copy" bs=1 count=2 2>/dev/null)" = "BM" ] || die "$gl_copy is not a BMP (missing BM header)"
gl_size=$(wc -c <"$gl_copy")
[ "$gl_size" -gt 1000 ] || die "$gl_copy is implausibly small ($gl_size bytes)"
# B17: the shot must come from the back buffer, and the swap that follows it is
# counted — `capture=backbuffer` is only printed on the read-before-swap path,
# so the pair pins the order instead of trusting a comment.
printf '%s\n' "$gl_shot" | grep -q 'capture=backbuffer' || die "todo.exe --gl --win32-shot did not report a back-buffer capture"
gl_swaps=$(printf '%s\n' "$gl_shot" | sed -n 's/.* swaps=\([0-9][0-9]*\).*/\1/p')
[ -n "$gl_swaps" ] && [ "$gl_swaps" -ge 1 ] || die "todo.exe --gl --win32-shot never swapped (swaps=${gl_swaps:-?})"
say "win32-shot (gl): $gl_copy (${gl_size} bytes, ${1}x${2} nonblank=${3}, capture=backbuffer, swaps=$gl_swaps)"

# The same hidden window, a second time: a back-buffer read of an unchanged
# scene is deterministic, so the two BMPs must be byte-identical. A capture that
# fell back to a screen/DWM read, or that read after the swap, would drift here.
gl_shot_win2="$gl_shot_dir\\todo-shot-gl2.bmp"
gl_shot_log2=.tmp/win32-gl-shot2.log
if ! gl_shot2=$("./$build_dir/app/todo.exe" --gl --win32-shot="$gl_shot_win2" 2>"$gl_shot_log2"); then
    cat "$gl_shot_log2" >&2
    die "todo.exe --gl --win32-shot (second run) failed"
fi
gl_shot_path2=$(printf '%s\n' "$gl_shot2" | tr -d '\r' | sed -n 's/.* path=\([^ ]*\) width=.*/\1/p')
gl_drive2=$(printf '%s' "$gl_shot_path2" | cut -c1 | tr 'A-Z' 'a-z')
gl_tail2=$(printf '%s' "$gl_shot_path2" | cut -c3- | tr '\\' '/')
gl_src2="/mnt/$gl_drive2$gl_tail2"
[ -f "$gl_src2" ] || die "the second GL BMP is not visible from WSL: $gl_src2"
gl_copy2=.tmp/win32-shot-gl2.bmp
cp "$gl_src2" "$gl_copy2" || die "could not copy $gl_src2 into $gl_copy2"
if ! cmp -s "$gl_copy" "$gl_copy2"; then
    die "two --gl --win32-shot runs on the hidden window differ ($gl_copy vs $gl_copy2): the capture is not deterministic"
fi
say "win32-shot (gl): $gl_copy2 is byte-identical to the first run (${gl_size} bytes)"
win_cmd /c rmdir /s /q "$gl_shot_dir" >/dev/null 2>&1 || true

if [ -x "./$build_dir/app/hello.exe" ]; then
    if ! hello=$("./$build_dir/app/hello.exe"); then
        die "hello.exe failed"
    fi
    say "hello.exe: $hello"
fi

# `./build` installs the group symlinks for the build it just ran, so after this
# script `./todo` (etc.) would point at the Windows .exe. Point them back at the
# native build when one exists; that keeps ad-hoc native checks and accept.sh
# from silently running cross binaries through WSL interop.
if [ -f .build/app/todo ] && [ -f .build/tst/test ]; then
    ln -sfn .build/tst/test test
    ln -sfn .build/app/hello hello
    ln -sfn .build/app/counter counter
    ln -sfn .build/app/todo todo
    [ -f .build/libmol.a ] && ln -sfn .build/libmol.a libmol
    # uia_client has no native counterpart (it is Windows-only), so the symlink
    # the cross build installed would dangle.
    rm -f uia_client
    say "restored native symlinks (./todo -> .build/app/todo)"
fi

say "Windows gate passed"
