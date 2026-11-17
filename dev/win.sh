#!/bin/sh
# One gate command for the Windows target: build stdwin's Windows libstd.a with
# the nix mingw-clang toolchain, cross-build this project into .build-win, then
# run the produced .exe files natively (WSL interop; no wine, no emulator).
#
#   ./dev/win.sh                # full gate: build, test.exe, counter.exe
#   CX_NO_TEST=1 ./dev/win.sh   # build only, skip the native .exe runs
#   JOBS=8 ./dev/win.sh         # override parallelism (default: nproc)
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

command -v nix-shell >/dev/null 2>&1 || die "missing 'nix-shell' in PATH (provides the mingw-clang toolchain)"
command -v python3 >/dev/null 2>&1 || die "missing 'python3' in PATH"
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
        ./build --target '$target' -B '$build_dir' -j '$jobs'
" || die "Windows cross build failed"

if [ "${CX_NO_TEST:-0}" = 1 ]; then
    say "CX_NO_TEST=1: skipping the native .exe runs"
    exit 0
fi

say "step 3/3: running the Windows binaries natively (WSL interop)"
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

# M2: the CPU and Win32+GL renderers must agree and both hold the 60 fps 4K gate.
if [ -x "./$build_dir/app/todo.exe" ]; then
    if ! compare=$("./$build_dir/app/todo.exe" --compare); then
        die "todo.exe --compare failed (CPU vs win32+gl pixels)"
    fi
    say "todo.exe: $compare"

    if ! bench4k=$("./$build_dir/app/todo.exe" --bench4k); then
        die "todo.exe --bench4k failed (4K renderer gate)"
    fi
    printf '%s\n' "$bench4k" | while IFS= read -r line; do
        case "$line" in
            *"todo bench ok"*) say "todo.exe: $line" ;;
        esac
    done
    printf '%s\n' "$bench4k" | grep -q "renderer=win32+gl" || die "todo.exe --bench4k printed no win32+gl result"
fi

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
    say "restored native symlinks (./todo -> .build/app/todo)"
fi

say "Windows gate passed"
