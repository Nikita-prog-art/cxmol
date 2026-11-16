# dev/ gates

Two gate commands build and test the project. Both are plain shell, exit
non-zero on the first failure, and are safe to re-run.

| Command | Target | Toolchain | Output |
| --- | --- | --- | --- |
| `./dev/build.sh` | native Linux (this host) | apt clang-22 (`CC`/`CXX`/`AR` overridable) | `.build/` |
| `./dev/win.sh` | Windows x64 (`x86_64-w64-mingw32`, UCRT) | nix mingw-clang 23 | `.build-win/` |

## Native: `./dev/build.sh`

Resolves `third_party/stdwin/libstd.a` (from `CX_STDWIN_LIB`, a local
`.build-c22`/`.build-nix`/`.build`, the main worktree, or by building stdwin
with the apt clang), builds with `-j $(nproc)`, then runs `./.build/tst/test`.
`JOBS=8` overrides parallelism; `CX_NO_TEST=1` builds without running the suite.
No nix, no network.

## Cross: `./dev/win.sh`

1. builds stdwin's **Windows** `libstd.a` into `third_party/stdwin/.build-win/`
   on first use (cached afterwards, skipped when the file is present);
2. cross-builds this project into `.build-win/` with
   `CX_STDWIN_LIB=<abs path> ./build --target x86_64-w64-mingw32 -B .build-win`;
3. runs `./.build-win/tst/test.exe` and `./.build-win/app/counter.exe --headless`
   **natively**: this is WSL, so the `.exe` runs without wine or an emulator
   (`.build-win/app/hello.exe` too).

It enters the toolchain through
`nix-shell -p 'pkgsCross.mingw-ucrt-x86_64-llvm.buildPackages.llvmPackages_23.clang'`
with `CC=x86_64-w64-mingw32-clang`, `CXX=x86_64-w64-mingw32-clang++`,
`AR=x86_64-w64-mingw32-ar`. `JOBS=8` overrides parallelism;
`CX_NO_TEST=1` stops after the build. Once nix has the toolchain in its store,
re-runs need no network. Native `.build*` directories are never touched.

`./build --target x86_64-w64-mingw32 -B .build-win --list` prints the Windows
targets; it works after the first `dev/win.sh` run (which provides
`third_party/stdwin/.build-win/libstd.a`, the default `CX_STDWIN_LIB` for that
target). SDL3, SDL3_ttf and FreeType are Linux-only here: the Windows build is
headless, and the sources guard those backends with `__has_include`.
