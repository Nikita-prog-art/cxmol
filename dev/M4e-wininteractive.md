# M4e — Windows interactive host: real Win32 windows, idle + shot gates

Track: Windows interactive-host. Branch `wt-4e-wininteractive`. Scope: make
`app/todo` and `app/counter` open a real Win32 window on the Windows target,
and add two deterministic gates that prove the interactive host works without
a human: `todo --win32-idle` and `todo --win32-shot=<path>`.

Everything below is additive to the M0–M3 contracts; the CPU present path stays
the default, no scene/layout code changed and `./dev/accept.sh` still prints
`M0 ACCEPTED` / `M1 ACCEPTED`.

## 1. Interactive host selection

Before this track the cross build had no SDL3, so `todo.exe` (and
`counter.exe`) with no flags fell straight into the headless self-check: the
Win32 host existed and was unit-tested, but no app ever created a window.

`app/todo/main.cpp` and `app/counter/main.cpp` now select the host once:

- `#if defined(_WIN32)`: construct `cx::Win32Host` (`todoDefaultWindow` /
  `counterDefaultWindow`); if `available()`, `host.show()` and run the normal
  `runInteractive(host, …)` loop. Otherwise fall through to the headless check.
- elsewhere: unchanged `#if cx::sdl3Compiled` / `cx::SDL3Host` path.
- `--headless` still forces the headless self-check on every platform.
- The apps remain host-agnostic: they only drive `cx::Host&`, so the only
  platform-specific code is host construction plus the `_WIN32` show call.

`todo --gl` keeps the host GL path where the host lends one (SDL3 today). The
Win32 host owns a WGL context for the offscreen `Win32GlSurface`
(`--compare` / `--bench4k`) but does not expose a window `gl::GlSurface`, so the
interactive window prints one stderr note and keeps the CPU path (deviation,
see §7).

## 2. Win32Host additions (`mol/host/win32.h/.cpp`)

All additive; the class still has no code on non-Windows targets.

| API | Contract |
| --- | --- |
| `void show()` | `SW_SHOWNORMAL` + `UpdateWindow`; the interactive window. The host never shows a window by itself (construction keeps `WS_VISIBLE` off). |
| `void showNoActivate()` | `SW_SHOWNOACTIVATE` + `UpdateWindow`: visible to the compositor/screenshot path, never activates, no focus steal. |
| `struct Capture { Canvas canvas; bool varied; bool fromWindow; }` | Result of a GDI readback. `canvas` views the caller's `stl::Buffer` (top-down RGBA8) and always has the client rectangle's physical extent (`pixelSize()`), scaling a smaller presented canvas exactly like `present()`. `varied == false` means every captured pixel is identical; `fromWindow` says which DC was read. |
| `Capture captureClientArea(stl::Buffer& rgba, bool preferWindow = false)` | `preferWindow=true` BitBlts from the window DC; if that fails it falls back to the host's retained DIB (`fromWindow=false`). `preferWindow=false` reads the retained DIB directly — the reliable source while the window is hidden, which is what the unit test uses. No per-frame allocation: the caller owns the buffer. |
| `static bool writeBmp(stl::StringView utf8Path, Canvas const&)` | Self-contained 24-bit bottom-up BI_RGB BMP via `CreateFileW` (UTF-8 path → wide). Alpha dropped, padding zeroed, a partial file is deleted on failure. Gate helper only. |

`Impl::blit()` was split into `blitTo(dc, width, height)` so `present()` and the
capture path share the same 1:1 BitBlt / DPI StretchBlt logic; behaviour of
`present()` is unchanged.

## 3. `todo --win32-idle`

Runs the headless self-check's scripted sequence through a real `Win32Host`
whose window is created hidden and never shown: focus the input, type
`buy milk`, submit with Enter, click Add with an empty draft, toggle and delete
the row, then sit in an idle window. Input is posted as real window messages
(`WM_MOUSEMOVE`/`WM_LBUTTONDOWN`/`WM_LBUTTONUP`, `WM_KEYDOWN`/`WM_KEYUP`) so the
gate exercises `wndProc` and the event translation, not a test-only queue.
Every painted frame goes through `rasterize` + `Win32Host::present`. The idle
window blocks in `Win32Host::wait` (`MsgWaitForMultipleObjectsEx`), i.e. it
pumps messages instead of sleeping; the queue is empty, so it returns after the
deadline with zero events.

One machine-readable line, and nothing else on stdout:

```
todo win32-idle ok frames=6 idle_frames=0 idle_actions=0 click_frames=1..1 idle_pool_alloc_delta=0 renderer=win32
```

- `frames`: presents during the scripted interactions (must be > 0).
- `idle_frames`, `idle_actions`, `idle_pool_alloc_delta`: the idle window's
  frame count, action count and model-pool allocation delta; all must be 0.
- `click_frames=<lo>..<hi>`: min/max frame count of the six scripted
  interactions; each must be within the 1..2 budget and `lo <= hi`.
- `renderer=win32`.

Any failed scripted assertion (same set as the headless check), a frame outside
1..2, any idle work, or a quit prints a message to stderr and exits non-zero.
The window is hidden throughout: no activation, no focus change, no user
interaction.

## 4. `todo --win32-shot=<path>`

Builds a deterministic scene (six rows, row 1 toggled), arranges, then paints →
rasterizes → `present()`s one real frame into the Win32 window's retained DIB
and window DC. It then calls `showNoActivate()` (visible without activation),
drains the show's `WM_PAINT`, presents again, and captures:

1. `GetClientRect` of the host window (`pixelSize()`).
2. A scratch top-down 32bpp DIB (`CreateDIBSection`) of exactly that size.
3. `BitBlt(dst, …, hostWindowDC, …, SRCCOPY)` — a real window-DC readback. If
   that fails, the same `blitTo` path copies the retained DIB instead
   (`capture=dib` in the line).
4. BGRA → RGBA into the caller's `stl::Buffer`; `nonblank` counts pixels whose
   RGB differs from the top-left pixel.
5. `Win32Host::writeBmp` writes the 24-bit BMP.

Gate line:

```
todo win32-shot ok path=C:\Users\pc\AppData\Local\Temp\cxmol-win-3\todo-shot.bmp width=1250 height=875 nonblank=950706 capture=window
```

`width`/`height` are physical client pixels (1000×700 logical × 1.25 display
DPI here, so 1250×875). Non-zero exit when the capture is missing, all one
colour (`varied == false` or `nonblank == 0`) or the file cannot be written.
After the run the BMP is copied into `.tmp/win32-shot.bmp` by `dev/win.sh`
(3,283,054 bytes for the 1250×875 frame: 54-byte header + 875 rows of 3752
bytes). Visual check: the page, title block, input, blue Add button, six rows
with toggle/delete buttons.

## 5. `dev/win.sh` gates

The existing `test.exe` / `--headless` / `--compare` / `--bench4k` / `hello.exe`
lines are untouched. After the 4K bench the script:

- resolves the Windows `%TEMP%` with `cmd.exe /c echo %TEMP%`, creates
  `%TEMP%\cxmol-win-<pid>` with `cmd.exe /c mkdir "<path>"` and passes
  `--win32-shot=<path>\todo-shot.bmp` to the .exe (a .exe started from WSL
  cannot open WSL paths — `CreateFileW` error 3);
- runs `todo.exe --win32-idle`, requires the `todo win32-idle ok` prefix,
  parses `click_frames=lo..hi` and requires `1 <= lo <= hi <= 2`, and requires
  `idle_frames=0`, `idle_actions=0`, `idle_pool_alloc_delta=0`,
  `renderer=win32`;
- runs `todo.exe --win32-shot=…`, requires the `todo win32-shot ok` prefix,
  positive `width`/`height`/`nonblank`, a `C:\` path, maps the path to
  `/mnt/<drive>/…`, copies the BMP to `.tmp/win32-shot.bmp`, checks the `BM`
  header and a plausible (> 1000 byte) size, then removes the Windows temp dir.

`CX_NO_TEST=1 ./dev/win.sh` still skips the native runs (build iteration only).

## 6. Unit tests (`mol/host/win32_ut.cpp`)

Both tests keep the window hidden and never activate it:

- `HostWin32::CaptureClientAreaIsNonBlankAndDeterministic` — present a
  deterministic 80×60 pattern into a 160×120-logical host, capture the client
  area twice from the retained DIB: capture extent equals the client rectangle,
  not the canvas (scaled like `present()`), the frame is non-blank, both
  captures are byte-identical, and `presentCount()` does not change.
- `HostWin32::IdleWaitRunsNoFrames` — after one present, `wait(nowUs + 60 ms)`
  with an empty queue returns false after the deadline, does not present,
  does not change the DIB checksum, does not set `frameNeeded()`, and `poll()`
  finds no event afterwards. This is the host-side contract behind
  `--win32-idle`.

They print only deterministic values (`win32host: capture=200x150`,
`win32host: idle presents=1`). The Windows suite is run by `dev/win.sh`
(`OK: 275`); the native suite that `accept.sh` runs is `OK: 281`. The Windows
tests are `#if defined(_WIN32)`, so the native (Linux) suite and its 3x
byte-identical output are unaffected.

## 7. Verification

```
JOBS=4 ./dev/build.sh        # OK: 281, 0 ERR
./dev/accept.sh              # M0 ACCEPTED / M1 ACCEPTED, suite byte-identical 3x
JOBS=4 ./dev/win.sh          # green, new gates included
```

`accept.sh` also re-ran its own suite and printed
`accept: suite: OK: 281`, `accept: M0 ACCEPTED`, `accept: M1 ACCEPTED`.

Windows gate summary (this box, Intel Iris Xe, 125 % display scale):

```
test.exe: OK: 275
test.exe: win32host: capture=200x150
test.exe: win32host: idle presents=1
todo.exe: todo win32-idle ok frames=6 idle_frames=0 idle_actions=0 click_frames=1..1 idle_pool_alloc_delta=0 renderer=win32
todo.exe: todo win32-shot ok path=C:\Users\pc\AppData\Local\Temp\cxmol-win-3\todo-shot.bmp width=1250 height=875 nonblank=950706 capture=window
win32-shot: .tmp/win32-shot.bmp (3283054 bytes, 1250x875 nonblank=950706)
Windows gate passed
```

The BMP proves the real present path: it is a GDI BitBlt of the window DC, and
the captured content is the arranged todo scene, not a synthetic pattern.

## 8. Deviations and gotchas

- **`--gl` on the Win32 interactive window keeps the CPU path.** The host has a
  WGL context and the offscreen `Win32GlSurface` used by `--compare`/`--bench4k`,
  but no window `gl::GlSurface`; the app prints a note and falls back to CPU.
  Adding a window surface is a separate piece (viewport/DPI mapping, swap
  behaviour) and was not needed for this mission.
- **Screenshot text is tofu on the default Windows build.** There is no
  SDL_ttf in the cross build, so `bricksTextBackend()` is the deterministic stub
  and glyphs paint as solid blocks. That is still a faithful layout capture;
  the DirectWrite track's `--text=dwrite` is the path to real glyphs once
  merged. Do not treat the blocks as a capture failure.
- **Capture source.** On this desktop the window-DC BitBlt works and reports
  `capture=window`; the retained-DIB fallback exists for remote/virtual
  desktops where a hidden/shown-no-activate window DC reads back black. The
  gate fails on a uniformly coloured capture either way.
- **WSL interop paths.** A .exe started from WSL cannot open `\\wsl.localhost`
  paths; pass `C:\…` and use `%TEMP%`. `cmd.exe` also prints a UNC warning when
  started from a WSL cwd (harmless). If a Windows cwd is genuinely needed, run
  `cmd.exe /c "cd /d C:\ && …"`; do not just `cd`.
- **Quoting through `cmd.exe /c`.** Passing the whole command as one quoted
  string mangles inner quotes for paths with spaces. Pass separate argv
  (`cmd.exe /c mkdir "C:\path with spaces"`) — that form works for both
  `mkdir` and `rmdir /s /q`.
- **Window minimum size.** `WS_OVERLAPPEDWINDOW` cannot go below Windows'
  minimum tracking size: an 80×60 logical host came out as a 148×75 client at
  125 % DPI. The capture test uses 160×120 so the extent is exactly the
  requested size × DPI.
- **Hand-built probe .exe files must link `-static`** (build.py does); otherwise
  Windows reports the missing `libc++.dll`. Use the nix mingw-clang 23 shell and
  run the .exe natively through WSL interop.
- **BMP format.** 24-bit BI_RGB, bottom-up, 54-byte `BITMAPINFOHEADER`; alpha
  is not stored. `.tmp/win32-shot.bmp` is self-contained and opens in any
  viewer/`PIL`; convert to PNG if the review surface wants one.
- **Ownership.** Only `mol/host/win32.h/.cpp`, `mol/host/win32_ut.cpp`,
  `app/todo/main.cpp`, `app/counter/main.cpp` and `dev/win.sh` were edited
  (plus this file). No edits outside the assigned paths; no merge, push or
  PLAN/README/AGENTS changes.
