# cxmol

A native C++26 UI toolkit built on [stdwin](third_party/stdwin), with the
reactive model of `$mol` (atoms, fibers, display lists) implemented as
composited library code. UI trees are declared in `.view.tree` and compiled to
C++ at build time; layout is a flexbox subset; paint is a deterministic CPU
display list. No CSS, no runtime DOM, no golden screenshots: layout and paint
are verified by invariants, display-list dumps, frame/allocation counters and a
1440p benchmark.

Status: **M3 complete, wave 5 landed** — M2 plus the product layer. Text is
native per platform: Pango on Linux, DirectWrite on Windows (committed DejaVu
through a custom `IDWriteFontFileLoader`, because DirectWrite's path loader
rejects the file), SDL_ttf and the deterministic stub elsewhere; all real
backends now produce **grayscale-antialiased** A8 masks (DirectWrite switched
from `ALIASED` to Factory2 grayscale; AA coverage is a locked property test for
DW/ttf/Pango). RTL works end to end: first-strong direction detection,
Pango visual-order runs, cluster-safe caret/Backspace and right-aligned
`String`. Runtime inspector, typed light/dark tokens, localized labels, IME
composition on SDL3 and Win32, and an accessibility mirror with live providers:
AT-SPI2 over D-Bus (`--atspi`, libatspi client in a private bus session) and UI
Automation (`HostWin32Uia`, in-process UIA client). Both now have separate
name/value channels, real enabled state, writable value/focus and **pushed
events** (focus/name/value/text/children/enabled), checked live by those
clients. Qt6/GTK4 embedding adapters sit on `EmbedHost`; the Pango backend has
a bounded shaping cache (512-byte keys); `todo --gl` runs on a real Win32
windowed WGL surface with `--win32-idle --gl` and back-buffer GL capture;
`todo`/`counter` open a real Win32 window with deterministic `--win32-idle` /
`--win32-shot`. Gates: Linux suite **354 tests**, Windows cross suite **333**,
`./dev/accept.sh` M0/M1, `./dev/atspi.sh`, and the 4K/compare numbers stay at
M2. Remaining backlog: CoreText/macOS backend, full UAX#9 reordering of mixed
LTR/RTL runs, AT-SPI caret/selection and cache, DPI-scaled GL glyph atlas,
cross-process UIA verification, and a Vulkan renderer (dozen needs a `wsl.exe`
launch).

## Requirements

Debian 13 packages only, no nix for the native build:

- `clang-22`, `llvm-ar-22`, `python3`
- `libsdl3-dev`, `libsdl3-ttf-dev`, `libfreetype-dev` (window host and real text)
- optional: `libpango1.0-dev` (native Linux text), `libdbus-1-dev` +
  `libatspi2.0-dev` (AT-SPI provider and `dev/atspi.sh`), Qt6 Widgets and GTK4
  development packages (embedding adapters compile out when absent)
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
./dev/accept.sh         # M0 + M1 acceptance gates (build, tests, todo, bench, pango, AT-SPI)
./dev/win.sh            # Windows cross build: suite + headless, dwrite, win32-idle/shot (CPU and --gl), compare, bench4k
./dev/atspi.sh          # AT-SPI2 live gate: private bus, registry, todo provider, libatspi client and event listener
./dev/mac.sh            # macOS only (Apple toolchain); exits with instructions elsewhere
./hello                 # prints hello from cxmol
./counter --headless    # M0 slice: click increments, 1 frame, 0 allocations idle
./todo --headless       # M1 slice: type/submit/add/toggle/delete through the UI
./counter               # real window (SDL3 on Linux, Win32Host on Windows; needs a display)
./todo --bench          # 10k rows, 2560x1440, prints p50/p95 and verifies p95 <= 4.5 ms
./todo --bench4k        # 3840x2160, per renderer (cpu, gl): p95 <= 16.6 ms
./todo --compare        # same scene through CPU and GL, pixel comparison (cpu vs gl)
./todo --inspector      # deterministic view-tree dump (kinds, bounds, flags, props)
./todo --theme=dark     # typed theme tokens, same layout
./todo --text=ttf|pango|dwrite|stub   # text backend (dwrite is Windows-only)
./todo --a11y           # runtime accessibility mirror (roles, names, bounds)
./todo --atspi          # publish the mirror on the accessibility bus, then verify names/values/actions/events with libatspi
./todo --win32-idle     # Windows: scripted input through a real hidden window, idle proof
./todo --win32-shot=C:\Temp\shot.bmp  # Windows: real present + GDI capture to a BMP
./todo --win32-idle --gl / --win32-shot=... --gl  # the same through the windowed WGL surface (back-buffer capture)
./todo --gl --gl-idle   # interactive GL path / idle proof (no idle frames, actions or heap growth)
bash tools/molc/selftest.sh   # codegen determinism and compile-fail gates
```

`./dev/build.sh` resolves stdwin's `libstd.a` locally, or copies it from the
main worktree when run inside a linked worktree (see below).

## Layout

| Path | Contents |
| --- | --- |
| `mol/mem` | `Mem<T>` atoms: lazy/deduplicating recompute, `Pool` lifetimes, subscriptions, `same()` cutoff, `Fiber` (64–256 KB stack tasks) |
| `mol/action`, `mol/frame` | non-memoized `Action`, frame queue, deadlines, counters |
| `mol/paint` | frozen `geom.h`/`canvas.h`, `DrawList` and its deterministic dump |
| `mol/raster` | CPU RGBA8 rasterizer: AA rects/rounds, clip, text through a `TextBackend`, opaque-rect fast paths |
| `mol/text` | `TextBackend` interface, deterministic stub, line breaking, `textDirection` (first-strong LTR/RTL) |
| `mol/text/sdl_ttf` | SDL3_ttf/FreeType backend, antialiased A8 glyph atlas, committed DejaVuSans font |
| `mol/text/dwrite` | Windows DirectWrite backend: analyzer shaping, line metrics, grayscale-AA A8 masks, committed TTF through a custom `IDWriteFontFileLoader` |
| `mol/host` | `Host` interface, scriptable `HeadlessHost`, `SDL3Host`, `Win32Host` (DPI, message pump, idle `MsgWait`, windowed WGL `GlSurface`, UIA provider, GDI `captureClientArea`, `readGlPixels`), WGL offscreen surface |
| `mol/gl` | self-contained GL 3.3/GLES3 loader, one-shader SDF/round/text renderer, R8 glyph atlas, scissor-based damage, `setContentScale` |
| `mol/a11y` | typed mirror (`dumpA11yTree`), snapshot, platform-free event diff, live AT-SPI2 provider (`atspi`, libdbus) with value/focus/action writes and events |
| `mol/host/embed` | `EmbedHost` for Qt/GTK-style embedding: caller canvas, thread-safe event queue, damage present |
| `mol/host/qt6`, `mol/host/gtk4` | QWidget / GtkDrawingArea adapters on `EmbedHost`; compiled only when the toolkit is found |
| `mol/text/pango` | native shaping: Pango itemize/reorder/shape over a FreeType font map, A8 rasterization, 512-byte-key LRU shape/metrics cache |
| `mol/view` inspector | `dumpViewTree`/`viewKind`/`dumpProps` runtime mirror of the arranged tree |
| `mol/paint/damage` | bounded dirty-rect list, pixel snapping, partial present and raster scissoring |
| `mol/time` | frozen shared monotonic clock (`nowUs`, `foreverUs`, `noWaitUs`) |
| `mol/layout` | flexbox subset (row/column, grow/shrink/basis, gap, align, justify, min/max), `MeasureCache` |
| `mol/view` | view tree, manual bind, measure/arrange/paint, focus, keyboard/wheel/scroll, hover, clipping |
| `mol/bricks` | page, button, string (RTL caret/alignment), row, scroll, virtualized list, label, theme |
| `mol/prop` | `CX_PROP*` property macros used by bricks and generated classes |
| `tools/molc` | `.view.tree` → `.build/gen/<Class>.view.h` + localization, wired into `build.py` |
| `app/hello`, `app/counter`, `app/todo` | smoke binary, M0 slice, M1 todo slice |
| `dev/M0.md`, `dev/M1.md` | working contracts: seams, ownership, invariants, gates |
| `dev/M4a-dwrite.md` … `dev/M4e-wininteractive.md` | wave-4 contracts: DirectWrite, embedding adapters, Pango cache, a11y adapters, Win32 interactive/capture |
| `dev/M5a-win32gl.md` … `dev/M5c-rtl.md` | wave-5 contracts: windowed Win32 GL, a11y v2 events/writes, RTL/bidi |
| `dev/M4f-dwrite-aa.md` | DirectWrite grayscale AA: API path, coverage histograms, cost, fallbacks |
| `dev/atspi.sh` | live accessibility gate: private bus + registryd + libatspi client |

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

## Worktrees

Parallel work uses linked worktrees with submodules from the local gitdir
(offline):

```sh
dev/wt.sh .wt/feature feature   # creates .wt/feature on a new branch
cd .wt/feature
./dev/build.sh                  # copies libstd.a from the main worktree
```

## Documentation

- [PLAN.md](PLAN.md) — milestones M0…M3, bans, status.
- [dev/M1.md](dev/M1.md) — M1 contract: tree language, bricks, layout, text,
  interactivity, cross build, acceptance gates.
- [dev/M0.md](dev/M0.md) — M0 contract (still the base for commands and bans).
- [STYLE_PRJ.md](STYLE_PRJ.md) — namespace `cx`, `CX_` macros, `stl::`
  containers, `StringView`.
- [third_party/stdwin/STYLE.md](third_party/stdwin/STYLE.md) — shared style.

## Known limits (post-M1)

- Damage tracking is conservative (8 rects, touching rects merge to a bounding
  box) and the interactive todo window still renders through the CPU path;
  the Linux GL renderer runs in an SDL window with the offscreen video driver
  (EGL surfaceless as a no-SDL fallback) and Win32+GL runs headless (FBO +
  readback) because this environment has no display; the interactive todo
  window itself still uses the CPU path.
- The GL text atlas is keyed per code point (no kerning/ligatures) and filters
  linearly, so GPU and CPU antialiasing differ on shape/text edges by design
  (cross-check tolerance: mean ≤ 4/255, ≤ 3% edge pixels).
- `metrics().advance` of the ttf backend is the nominal `M` advance, so the
  inherited line breaker is approximate on a proportional face; exact shaping
  and per-run breaking are a follow-up.
- The font is a committed file loaded at its compile-time path (`CX_FONT_PATH`
  overrides); embedding into the binary is deferred.
- `String` accepts letters/digits/space only (`Key` has no punctuation); the
  cursor shape is requested view-side, `mol/host` does not apply it yet.
- One renderer (CPU) and two hosts (headless, SDL3); GL and Win32 are M2.
