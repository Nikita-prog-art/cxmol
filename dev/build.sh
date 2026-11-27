#!/bin/sh
# One gate command: resolve stdwin's libstd.a, build everything, run the tests.
#
# Works from the main worktree and from any linked worktree created with
# dev/wt.sh. A linked worktree has no build artifacts of its own; the library is
# taken from the main worktree (found via `git worktree list`) or built here.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$root"

jobs=${JOBS:-$(nproc)}

say() {
    printf 'dev/build.sh: %s\n' "$*" >&2
}

die() {
    say "$*"
    exit 1
}

cc=${CC:-clang-22}
cxx=${CXX:-clang++-22}
ar=${AR:-llvm-ar-22}
for tool in "$cc" "$cxx" "$ar" python3; do
    command -v "$tool" >/dev/null 2>&1 || die "missing '$tool' in PATH"
done

stdwin_builds=".build-c22 .build-nix .build"

# $1 is a worktree root; prints the first libstd.a it has, or fails.
find_libstd() {
    base=$1
    for directory in $stdwin_builds; do
        candidate=$base/third_party/stdwin/$directory/libstd.a
        if [ -f "$candidate" ]; then
            printf '%s\n' "$candidate"
            return 0
        fi
    done
    return 1
}

lib=

if [ -n "${CX_STDWIN_LIB:-}" ]; then
    [ -f "$CX_STDWIN_LIB" ] || die "CX_STDWIN_LIB does not exist: $CX_STDWIN_LIB"
    lib=$CX_STDWIN_LIB
    say "using CX_STDWIN_LIB=$lib"
elif lib=$(find_libstd "$root"); then
    say "using $lib"
else
    main=$(git worktree list --porcelain | sed -n '1s/^worktree //p')
    if [ -n "$main" ] && [ "$(realpath -- "$main")" != "$(realpath -- "$root")" ]; then
        if found=$(find_libstd "$main"); then
            # Land in stdwin's default, git-ignored .build directory: the
            # submodule checkout stays clean.
            mkdir -p "$root/third_party/stdwin/.build"
            cp -L "$found" "$root/third_party/stdwin/.build/libstd.a"
            lib=$root/third_party/stdwin/.build/libstd.a
            say "copied libstd.a from the main worktree: $found -> $lib"
        fi
    fi
fi

if [ -z "$lib" ]; then
    [ -d third_party/stdwin ] || die "third_party/stdwin is missing; run 'git submodule update --init' or use dev/wt.sh"
    [ -x third_party/stdwin/build ] || die "third_party/stdwin/build is missing; the stdwin submodule is not initialized"
    say "libstd.a not found; building stdwin with $cc/$cxx into third_party/stdwin/.build"
    (
        cd third_party/stdwin
        CC=$cc CXX=$cxx AR=$ar ./build -B .build -j "$jobs"
    ) || die "stdwin build failed"
    lib=$root/third_party/stdwin/.build/libstd.a
    [ -f "$lib" ] || die "stdwin build produced no $lib"
    say "built $lib"
fi

export CX_STDWIN_LIB=$lib
say "building with $cc ($jobs jobs), stdwin: $lib"
./build -j "$jobs" "$@"

if [ "${CX_NO_TEST:-0}" = 1 ]; then
    say "CX_NO_TEST=1: skipping .build/tst/test"
else
    # Qt5 cannot share a process with Qt6 (same C++ symbols, different ABI), so
    # its adapter has a dedicated test binary. Without Qt5Widgets it is not
    # built and the skip is printed, exactly like the other optional backends.
    # It runs BEFORE the main suite on purpose: dev/matrix.sh reads the last
    # "OK: N" line of this log as the main count, and the main suite must own it.
    if [ -x ./.build/tst/test-qt5 ]; then
        say "Qt5 adapter suite: ./.build/tst/test-qt5"
        ./.build/tst/test-qt5
    else
        say "Qt5 adapter suite SKIPPED: pkg-config found no Qt5Widgets"
    fi
    ./.build/tst/test
fi
