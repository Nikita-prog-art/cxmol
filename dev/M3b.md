# M3 contract — wave 2: interactive GL, a11y mirror, IME

Inherits `dev/M0.md`, `dev/M1.md`, `dev/M2.md`, `dev/M3.md`. Wave 1 (Pango,
inspector/themes, localization) merges first; these three pieces are independent
of each other and of the wave-1 owners' files, except where noted. Gates stay:
`./dev/accept.sh` → `M0 ACCEPTED` / `M1 ACCEPTED` (250+ tests, 0 ERR), and
`./dev/win.sh` keeps passing.

## 4. Interactive GL present path and `--gl-idle`

- `mol/host/sdl3.h/.cpp` (owner: this task; wave-1 owners do not touch it):
  additive `bool enableGl() noexcept` — creates a GLES 3.0 (fallback 3.3 core)
  context on the host's existing window, makes it current, exposes
  `gl::GlSurface* glSurface() noexcept` (a `GlSurface` implementation backed by
  that window: framebuffer 0, `present()` no-op, `swap()` = `SDL_GL_SwapWindow`)
  and `bool glReady() const noexcept`. Failures degrade to `false`; the CPU path
  keeps working.
- `app/todo` (owner: this task; coordinate with the inspector owner, who also
  adds `--theme`/`--inspector`): the interactive loop uses the GL renderer when
  `host.glReady()` and a `GlRenderer` initialised against `host.glSurface()`,
  else rasterizes as today. `--gl` forces the GL path (error if unavailable),
  `--gl-idle` runs the scripted headless-equivalent interaction sequence with
  the offscreen SDL driver + GL: warm-up frame, then N idle `host.wait(...)`
  calls, and prints exactly one machine-readable line
  `todo gl-idle ok frames=<n> idle_frames=0 idle_actions=0 idle_pool_alloc_delta=0
  presented_rects=<n> renderer=sdl+gl`; any idle frame/action/allocation or a
  missing renderer exits non-zero. `--gl-idle` must not create a visible window.
- Tests: `#if defined(_WIN32)` unaffected; on Linux the suite may construct
  `SDL3Host` only under `SDL_VIDEODRIVER=offscreen` (set it inside the test and
  restore it). Assert: `enableGl()` false without SDL, `--gl-idle` line parses,
  damage rects from `ViewRoot::takeDamage()` are what the GL path is handed
  (unit test of the loop helper, no window needed).

## 5. Accessibility mirror: `mol/a11y`

- New `mol/a11y` (owner: this task): typed roles `enum class A11yRole : u8 {
  Page, Button, Text, TextField, List, ListItem, Scroll, Row, Unknown }`,
  `struct A11yNode { role, name, value, rect, focused, disabled, childCount }`
  collected from the arranged tree. `View` gains additive
  `virtual A11yRole a11yRole() const` (Unknown), `virtual void a11yName(Buffer&)
  const` / `a11yValue(Buffer&) const` (empty); bricks override role and text
  (button label, string value/hint, label text, list rows, page title).
  `void cx::dumpA11yTree(View const& root, stl::Buffer& out)` prints a
  deterministic pre-order: `role "name" value="value" bounds=x,y,w,h
  focused=0|1 disabled=0|1 children=n`, no addresses — this is the runtime
  mirror that UIA/AT-SPI adapters will consume later (the platform adapters
  themselves are out of scope for this wave).
- `app/todo` gains `--a11y` (arranged tree → `dumpA11yTree` on stdout, exit 0);
  tests: dump deterministic, contains roles/names/bounds in pre-order, focus
  and disabled flags track state, no platform text/addresses, and the a11y tree
  child counts match `dumpViewTree` children.
- Must not depend on `mol/gl`/`mol/raster`; must compile inertly on mingw.

## 6. IME composition in the view layer

- `mol/view` (owner: this task): additive composition state on the focused
  `String`: `void startComposition(StringView preview)`,
  `void updateComposition(StringView preview)`, `void commitComposition()`
  (commits the preview into the value, one `invalidate()`), `void
  cancelComposition()` (reverts), plus `StringView composition() const` and
  `bool composing() const`. Preview text is drawn as a value overlay with the
  cursor at the end; no new DrawCommand kinds.
- `mol/host/headless` gains scriptable `EventType::CompositionStart/Update/
  Commit/Cancel` events (fields reuse `text`); `mol/host/sdl3` maps
  `SDL_EVENT_TEXT_EDITING` to start/update, `SDL_EVENT_TEXT_INPUT` to
  `Text` (commit path unchanged), and `mol/host/win32` maps `WM_IME_*`
  deterministically to the same events (its current ignore-list becomes a
  mapping; no IME UI window). `mol/host/host.h` event enum is extended
  additively; existing pollers ignore unknown types.
- Tests: typing preview shows in the value overlay (`paintTree` contains the
  preview glyphs), commit makes the preview part of the value with exactly one
  frame, cancel restores the pre-composition value and produces one frame,
  empty/whitespace previews are no-ops, headless and SDL3 event mapping both
  drive the same state transitions, and the Win32 mapping unit-tests (guarded,
  no window needed for the mapper).
- Out of scope this wave: candidate windows, dead keys on Win32, IME on macOS.

## Gates

Each owner: `JOBS=2 ./dev/build.sh` green (0 ERR), `./dev/accept.sh` still
`M0 ACCEPTED`/`M1 ACCEPTED`, commit on the branch, worktree clean, report
numbers, exact API, and any edit outside the owner's paths.
