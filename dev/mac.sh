#!/usr/bin/env bash
# macOS entry point. There is no cross toolchain for macOS here: this script
# runs only on Darwin and says so clearly everywhere else. It builds with the
# system clang, runs the suite and the two headless app checks.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$root"

if [ "$(uname -s)" != "Darwin" ]; then
    cat >&2 <<'MSG'
dev/mac.sh: this script only runs on macOS.

The project cross-builds Windows from Linux (dev/win.sh). A macOS build needs
an Apple toolchain and the frameworks/Dynamic libraries from Homebrew:

    brew install sdl3 sdl3-ttf pango pkg-config

then on a Mac:

    ./dev/mac.sh
MSG
    exit 2
fi

command -v pkg-config >/dev/null || {
    echo "dev/mac.sh: pkg-config is missing (brew install pkg-config)" >&2
    exit 1
}
pkg-config --exists sdl3 || {
    echo "dev/mac.sh: SDL3 is missing (brew install sdl3)" >&2
    exit 1
}

echo "dev/mac.sh: building with $(clang++ --version | head -1)"
JOBS=${JOBS:-4} ./dev/build.sh

echo "dev/mac.sh: running the suite"
./test

echo "dev/mac.sh: running the headless apps"
./counter --headless | tail -1
./todo --headless | tail -1
./todo --a11y >/dev/null

echo "dev/mac.sh: macOS gate passed"
