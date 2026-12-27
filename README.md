# cxmol

A native C++26 UI toolkit built on [stdwin](third_party/stdwin), with the
reactive model of `$mol` (atoms, fibers, display lists) implemented as
composited library code. UI trees are declared in `.view.tree` and compiled to
C++ at build time; layout is a flexbox subset; paint is a deterministic CPU
display list. No CSS, no runtime DOM, no golden screenshots: layout and paint
are verified by invariants, display-list dumps, frame/allocation counters and a
1440p benchmark.

## Requirements

Debian 13 packages only, no nix for the native build:

- `clang-22`, `llvm-ar-22`, `python3`
- `libsdl3-dev`, `libsdl3-ttf-dev`, `libfreetype-dev` (window host and real text)
- optional: `libpango1.0-dev` (native Linux text), `libdbus-1-dev` +
  `libatspi2.0-dev` (AT-SPI provider and `dev/atspi.sh`), Qt5, Qt6 Widgets and
  GTK4 development packages (embedding adapters compile out when absent; Qt5
  gets its own test binary because it cannot share a process with Qt6)
- optional, for the Vulkan renderer (`mol/vk`): `libvulkan-dev` 1.3+ headers (the
  module compiles out without them or with an older SDK), `glslang-tools` (the
  GLSL→SPIR-V step at build time; without it the renderer reports "no SPIR-V")
  and a runtime ICD such as `mesa-vulkan-drivers`' lavapipe (without one,
  `--compare --vk` prints an honest SKIP)
- optional, for the Windows gate: the nix mingw-clang 23 toolchain
  (`dev/win.sh` enters it; no apt mingw, the compiler must be clang)

`third_party/stdwin` is a submodule; its prebuilt `libstd.a` is required
(`clang-22` is the reference compiler; nix-clang23 is only used for the
self-contained Windows cross build, because nix glibc and apt libraries cannot
be mixed at runtime).

## Build, test, run

```sh
./build                 # libmol.a, .build/tst/test, app binaries + root symlinks
./dev/build.sh          # build + the whole suite
./.build/tst/test       # suite directly (filter: -f MolMem, -f AppTodo, ...)
./.build/tst/test-qt5   # Qt5 adapter suite (built and run by dev/build.sh when Qt5Widgets exists)
./dev/accept.sh         # M0 + M1 acceptance gates (build, tests, todo, bench, pango, AT-SPI)
./dev/win.sh            # Windows cross build: suite + headless, dwrite, win32-idle/shot (CPU and --gl), compare, bench4k
./dev/atspi.sh          # AT-SPI2 live gate: private bus, registry, todo provider, libatspi client and event listener
./dev/uia.sh            # Windows UIA cross-process gate: todo.exe --uia-provider + a separate uia_client.exe that walks the tree and receives focus/name/value/enabled/structure events
./dev/live.sh           # B15 live gate: visible Wayland SDL3+GL window (frames, swaps, GL capture, idle CPU from /proc/<pid>/stat) and Win32+GL through WSL interop (idle counters, back-buffer BMP->PNG)
./dev/matrix.sh         # every gate in one run: one log per step + numbers and PASS/FAIL in .tmp/matrix-<timestamp>/report.md
./dev/shot.sh .tmp/live-win32.bmp 0,0,640,120   # a captured BMP -> PNG + crops under .tmp/ (python3 only, no ImageMagick)
./dev/mac.sh            # macOS only (Apple toolchain); exits with instructions elsewhere
./hello                 # prints hello from cxmol
./.build/tst/test EmbedIme  # Qt/GTK IME bridge: preedit, preedit cursor, commit (1 frame), cancel, caret query
./counter --headless    # M0 slice: click increments, 1 frame, 0 allocations idle
./todo --headless       # M1 slice: type/submit/add/toggle/delete through the UI
./counter               # real window (SDL3 on Linux, Win32Host on Windows; needs a display)
./todo --bench          # 10k rows, 2560x1440, prints p50/p95 and verifies p95 <= 4.5 ms
./todo --bench4k        # 3840x2160, per renderer (cpu, gl): p95 <= 16.6 ms
./todo --compare        # same scene through CPU and GL, pixel comparison (cpu vs gl)
./todo --compare --vk   # the same scene through CPU and Vulkan (offscreen VkImage + readback,
                        # same tolerances); prints a SKIP line when no ICD is visible in-process
                        # and names the path it ran: vk_path=classic|dynamic, vk_api=, vk_features=
./todo --vk-identity    # one scene, two recorders: the classic render-pass path and the modern
                        # dynamic-rendering path must read back byte-identical pixels (diff=0)
CX_VK_PATH=classic ./todo --compare --vk   # force a path (auto|classic|dynamic); a forced path
                                           # the device cannot run is an honest SKIP, not a fallback
./todo --compare --scale=1.25   # the same comparison at a display density (1.25, 1.5, 2.0):
                                # both renderers rasterize at the physical size, so a
                                # magnified instead of re-rasterized GL glyph atlas shows up
./todo --text=pango --compare --script-scene  # shaped ligatures + Arabic/RTL through CPU and GL
./todo --inspector      # deterministic view-tree dump (kinds, bounds, flags, props)
./todo --theme=dark     # typed theme tokens, same layout
./todo --text=ttf|pango|dwrite|stub   # text backend (dwrite is Windows-only)
./todo --a11y           # runtime accessibility mirror (roles, names, bounds)
./todo --atspi          # publish the mirror on the accessibility bus, then verify names/values/actions/cache/events with libatspi
./todo --win32-idle     # Windows: scripted input through a real hidden window, idle proof
./todo --win32-shot=C:\Temp\shot.bmp  # Windows: real present + GDI capture to a BMP
./todo --uia-provider   # Windows: publish UIA and wait for the external client (dev/uia.sh runs both processes)
./todo --win32-idle --gl / --win32-shot=... --gl  # the same through the windowed WGL surface (back-buffer capture)
./todo --gl --gl-idle   # interactive GL path / idle proof (no idle frames, actions or heap growth)
./todo --live-idle      # Linux/WSLg: visible Wayland window + GlRenderer, real swaps; prints live-ready then live-idle counters (dev/live.sh drives it and samples CPU)
./todo --live-idle --live-shot=.tmp/live.bmp  # the same, plus the GL back-buffer frame captured as a BMP
bash tools/molc/selftest.sh   # codegen determinism and compile-fail gates
```

`./dev/build.sh` resolves stdwin's `libstd.a` locally, or copies it from the
main worktree when run inside a linked worktree (see below).

`./dev/win.sh` stages the DirectWrite font inside the worktree
(`.tmp/win-stage`, override with `CX_STAGE_DIR`) and hands Windows its
`\\wsl.localhost\<distro>\...` UNC path through `WSLENV`, so the primary path
never needs a writable `/mnt/c`: that mount is only ever read. Two verified
fallbacks remain (a `%TEMP%` copy made by `cmd.exe`, then the committed font
path), and every `cmd.exe` call runs from `C:\` (`win_cmd`) so the interop never
starts in a UNC working directory.

`./dev/matrix.sh` runs the gates in order (`build`, `accept`, `win`, `atspi`,
`codegen`) and only parses their output: one log per step in
`.tmp/matrix-<timestamp>/`, the extracted numbers (suite counts and ERR, 1440p
p50/p95, per-renderer 4K p95, compare mean/fraction, Win32 idle counters,
AT-SPI line) plus a PASS/FAIL verdict in `report.md`, and the same summary on
stdout with a non-zero exit on the first failed step. Flags: `--quick`
(build + accept + codegen), `--no-win`, `--no-atspi`, `--jobs N`,
`--prune` (earlier `matrix-*` runs are kept by default). It samples
`/proc/loadavg` before the benches and prints `WARN` when the 1-minute load is
above nproc/2 — the 1440p gate is load-sensitive (§15), and the matrix never
retries a loaded run.

## Layout

| Path | Contents |
| --- | --- |
| `mol/mem` | `Mem<T>` atoms: lazy/deduplicating recompute, `Pool` lifetimes, subscriptions, `same()` cutoff, `Fiber` (64–256 KB stack tasks) |
| `mol/action`, `mol/frame` | non-memoized `Action`, frame queue, deadlines, counters |
| `mol/paint` | frozen `geom.h`/`canvas.h`, `DrawList` and its deterministic dump |
| `mol/raster` | CPU RGBA8 rasterizer: AA rects/rounds, clip, text through a `TextBackend`, opaque-rect fast paths |
| `mol/text` | `TextBackend` interface, deterministic stub, UAX#14 line breaking, UAX#9 bidi levels/L2 reorder/L4 mirroring (`bidiLevels`, `lineVisualOrder`, `mirroredCodepoint`), `TextAlign` |
| `mol/terminal` | headless VT screen emulator (`TerminalEmulator`): UTF-8 input, cursor/erase/edit commands, SGR/indexed/true colors, main/alternate screens, 1000-line scrollback, OSC title, bracketed paste and cursor-position responses; no I/O or process, so it embeds in any app and is directly unit-tested |
| `mol/process` | cross-platform child process primitives (`ProcessArgs`, `Process`, `runProcess`, `currentProcessId`): non-blocking stdio pipes, stderr capture, timeouts and lifecycle management on POSIX and Windows |
| `mol/json` | arena-based JSON (`JsonValue`, `jsonParse`, accessors, writer helpers): every node and decoded string lives in the caller's `ObjPool`/`Buffer`, with no owning std containers |
| `mol/text/sdl_ttf` | SDL3_ttf/FreeType backend, antialiased A8 glyph atlas, exact line-breaking advances, committed DejaVuSans embedded at build time |
| `mol/text/dwrite` | Windows DirectWrite backend: analyzer shaping, line metrics, grayscale-AA A8 masks, committed TTF through a custom `IDWriteFontFileLoader` |
| `mol/host` | `Host` interface, scriptable `HeadlessHost`, `SDL3Host`, `Win32Host` (DPI, message pump, idle `MsgWait`, windowed WGL `GlSurface`, UIA provider, GDI `captureClientArea`, `readGlPixels`), WGL offscreen surface, `CpuPresenter` (density-aware CPU present with an optional physical-pixel image overlay hook) |
| `mol/gl` | self-contained GL 3.3/GLES3 loader, one-shader SDF/round/text renderer over the shared scene builder, R8 glyph atlas keyed by (backend, style size × content scale, shaped glyph id), scissor-based damage, `setContentScale` |
| `mol/render` | the renderer seam (`Renderer`/`Surface`) and the backend-neutral `SceneBuilder`: shared vertex batching, clip groups, R8 glyph atlas keyed by (backend epoch, style size × content scale, shaped glyph id | code point), `GlyphSink` for the texture write |
| `mol/vk` | Vulkan renderer behind the same seam: one pipeline (SDF fills/rounds, R8-glyph text, whole-pixel fills), two recorders chosen from device capabilities — classic render pass + framebuffer (Vulkan 1.0/1.2, what dzn needs) and modern dynamic rendering (`vkCmdBeginRendering`, explicit `vkCmdPipelineBarrier2` transitions, `vkQueueSubmit2`, push descriptors when available) — both byte-identical, offscreen `VkImage` target with a host-visible readback, damage-as-scissor; loader and 1.3+ headers optional, no link dependency, honest SKIP reason, `CX_VK_PATH` override |
| `mol/a11y` | typed mirror (`dumpA11yTree`), snapshot, platform-free event diff and AT-SPI cache items, live AT-SPI2 provider (`atspi`, libdbus) with value/focus/action writes, cache (`Cache.GetItems`, Add/Remove) and events |
| `mol/host/embed` | `EmbedHost` for Qt/GTK-style embedding: caller canvas, thread-safe event queue, damage present |
| `mol/host/qt6`, `mol/host/qt5`, `mol/host/gtk4` | QWidget / GtkDrawingArea adapters on `EmbedHost`; compiled only when the toolkit is found, Qt5 into its own test binary |
| `mol/text/pango` | native shaping: Pango itemize (item levels + mol/text L2)/shape over a FreeType font map, A8 rasterization with a fixed-capacity glyph raster cache, 512-byte-key LRU shape/metrics cache |
| `mol/view` inspector | `dumpViewTree`/`viewKind`/`dumpProps` runtime mirror of the arranged tree |
| `mol/paint/damage` | bounded dirty-rect list, pixel snapping, partial present and raster scissoring |
| `mol/time` | frozen shared monotonic clock (`nowUs`, `foreverUs`, `noWaitUs`) |
| `mol/layout` | flexbox subset (row/column, grow/shrink/basis, gap, align, justify, min/max), `MeasureCache` |
| `mol/view` | view tree, manual bind, measure/arrange/paint, focus, keyboard/wheel/scroll, hover, clipping |
| `mol/bricks` | page, button, string (shaped bidi caret/selection), row, scroll, virtualized list, label, theme; `Align` on Label/Button/Page/String |
| `mol/prop` | `CX_PROP*` property macros used by bricks and generated classes |
| `tools/molc`, `tools/embed_font.py` | `.view.tree` → `.build/gen/<Class>.view.h` + localization, and the committed TTF → `.build/gen/DejaVuSans_ttf.cpp`; both wired into `build.py` |
| `app/hello`, `app/counter`, `app/todo` | smoke binary, M0 slice, M1 todo slice |
| `app/uia_client` | external Windows UI Automation client (Windows SDK only, no cxmol code) for `dev/uia.sh`; built from `main_win32.cpp`, so only for the Windows target |
| `docs/ARCH.md` | architecture: layers, one frame end to end, seams, invariants, gates, traps |
| `docs/BACKLOG.md` | status, milestone history, remaining work with acceptance criteria |
| `dev/atspi.sh` | live accessibility gate: private bus + registryd + libatspi client |
| `dev/uia.sh` | cross-process UIA gate: provider process + external client process by pid |
| `dev/shot.sh` | visual check helper: a BMP from `--win32-shot`/`--live-shot`/`dev/live.sh` becomes a PNG plus crops (one encoder for the gates and the release checklist) |

Unit tests are `*_ut.cpp` next to the code using stdwin's `STD_TEST_SUITE` /
`STD_TEST` with inline expectations; golden files are forbidden.

## Tree language (M1)

```tree
$TodoView $TodoBase
    title @ \Todos
    <= Input $cx_string
        hint @ \What needs doing?
        submit? => add
    <= Add $cx_button
        label @ \Add
        click? => add
    <= Items $todo_list
        rows? <=> Rows
```

`$cx_*` maps to `cx::*`, other `$snake_case` to `UpperCamelCase` in the global
namespace; `<=>` binds `CX_PROP_MEM` properties, `=>` binds an action to a
generated `virtual void peer()`. `@ \Text` goes to `loc.json` + a sorted table
in `loc.h`; unknown properties or types are C++ compile errors, and regenerating
the same tree is byte-identical.

## Release checklist

Run on an unloaded machine (ARCH §15: the 1440p gate drifts under parallel
builds), and paste the numbers into the release report.

1. `./dev/build.sh` — build + the whole suite, `0 ERR`.
2. `./dev/matrix.sh` — every gate in one run, numbers and PASS/FAIL in
   `.tmp/matrix-<timestamp>/report.md`. `--quick` is not enough for a release:
   it skips the Windows and AT-SPI gates.
3. `./dev/live.sh` — the interactive gate on a real display: a visible Wayland
   window (frames = swaps, non-blank GL back buffer, idle CPU from
   `/proc/<pid>/stat`) and the Win32+GL shot through WSL interop.
4. `./dev/uia.sh` — the external UIA client against the provider process.
5. **Look at the pixels** (the one check no assertion replaces):
   - Take a BMP. `./dev/live.sh` already writes `.tmp/live-win32.bmp` (Win32+GL)
     and `.tmp/live-wayland.bmp` (Wayland); on its own, Windows produces one with
     `todo.exe --gl --win32-shot=%TEMP%\shot.bmp`, which is then copied into
     `.tmp/`. The shot window is hidden and the frame is read from the GL back
     buffer before the swap, so the file is deterministic (ARCH §9).
   - Convert and crop: `./dev/shot.sh .tmp/live-win32.bmp 0,0,640,120 8,72,600,160`
     writes `.tmp/live-win32.png` plus one PNG per `x,y,w,h` crop (top-left
     pixels, clamped to the image). The script prints `size`, `pixels`,
     `differing`, `nonblank_share` and `colors` per image and exits non-zero on a
     missing, unreadable, truncated, empty or flat BMP.
   - Open the PNGs and look: rows, text and buttons where they belong, no
     garbage, no blank band, no clipped edge. The script only proves "not a flat
     frame" — this step is the human look, which is why it lives in a checklist
     and not in a golden file (ARCH §14).

## Worktrees

Parallel work uses linked worktrees with submodules from the local gitdir
(offline):

```sh
dev/wt.sh .wt/feature feature   # creates .wt/feature on a new branch
cd .wt/feature
./dev/build.sh                  # copies libstd.a from the main worktree
```

## Documentation

- [docs/ARCH.md](docs/ARCH.md) — architecture: module layers, the frame path,
  frozen value vocabulary, renderer/host/text seams, build and gates, invariants
  and environment traps.
- [docs/BACKLOG.md](docs/BACKLOG.md) — status and gate numbers, milestone
  history, remaining work (prioritized, with acceptance criteria).
- [STYLE_PRJ.md](STYLE_PRJ.md) — namespace `cx`, `CX_` macros, `stl::`
  containers, `StringView`.
- [third_party/stdwin/STYLE.md](third_party/stdwin/STYLE.md) — shared style.
