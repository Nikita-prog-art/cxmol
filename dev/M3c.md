# M3 contract — wave 3: accessibility mirror, platform text, embedding

Wave 2 (`--gl-idle` interactive GL, IME composition) merges first. This wave is
three separable tracks; gates stay `./dev/accept.sh` → `M0 ACCEPTED` /
`M1 ACCEPTED` and `./dev/win.sh` green.

## 7. Accessibility mirror on the runtime tree

- New `mol/a11y` (owner: this track): `enum class A11yRole : u8 { Page, Button,
  Text, TextField, List, ListItem, Scroll, Row, Unknown }`, `struct A11yNode {
  A11yRole role; StringView name; StringView value; Rect rect; bool focused;
  bool disabled; u32 childCount; }` and `void cx::dumpA11yTree(View const&,
  stl::Buffer&)` — deterministic pre-order, one line per node:
  `role "name" value="value" bounds=x,y,w,h focused=0|1 disabled=0|1 children=n`,
  no addresses, no platform text. `dumpA11yTree` is the provider the UIA/AT-SPI
  adapters will call; those adapters are out of scope here.
- `View` gains additive `virtual A11yRole a11yRole() const` (`Unknown`),
  `virtual void a11yName(stl::Buffer&) const`, `a11yValue(stl::Buffer&) const`
  (both empty); bricks override them (button label, string value/hint, label
  text, list rows, page title) on top of the inspector `viewKind()`.
- `app/todo --a11y` prints the tree of the arranged scene and exits 0.
- Tests: deterministic dump; roles/names/bounds in pre-order; focused/disabled
  flags track state; child counts equal `dumpViewTree`; no allocation after the
  buffer warms; `--a11y` output has no addresses.
- Implemented deviation: the model currently has one text channel per node
  (`View::a11yText` → `name`), so the dump prints no separate `value=` field.
  A field/button distinction (name vs value) needs a second virtual and is
  deferred with the UIA/AT-SPI adapters.

## 8. Platform text backends (DirectWrite testable via WSL interop)

- `mol/text/dwrite` (Windows): `DirectWriteTextBackend` behind `_WIN32` +
  `__has_include(<dwrite.h>)`, using `IDWriteTextAnalyzer`/`IDWriteTextLayout`
  for shaping and DirectWrite glyph runs for A8 masks, exposing the same
  `TextBackend` contract and `available()`; the mingw build links it inertly
  until a Windows host opts in (`--text=dwrite`).
- `mol/text/coretext` (macOS): `CoreTextBackend` behind `__has_include(<CoreText/CoreText.h>)`, `CTLine`/`CTRun` for shaping and
  CoreText glyph rasterization; same contract, inert elsewhere.
- Both must compile only on their platform, keep `mol/text/text.h` untouched,
  and land with a unit test that is `#if`-guarded to that platform plus a native
  "guard is inert" test (the class does not exist / `available()` false).
- Environment facts (verified): the nix mingw-w64 headers ship `dwrite.h`
  (`mingw_w64-headers-14.0.0`), and `dev/win.sh` runs `test.exe` natively through
  WSL interop, so the DirectWrite backend can be shaped/rasterized **and tested
  in the cross `.exe`**, not merely compiled. CoreText stays macOS-only.
  `/mnt/c` has Qt 5.12.12 (not Qt6) plus MSVC 18 and Windows Kits 10, so a
  Qt5 embedding adapter and a native-MSVC Windows build are also possible
  without new downloads. DirectWrite was probed from this checkout: a mingw
  `.exe` created the shared factory, a "DejaVu Sans 16" text format and a text
  layout for "Hi" and read `DWRITE_TEXT_METRICS` (width 15.23, height 21.28,
  1 line) — the API is live under WSL, so the backend plan is sound.
  Two Windows-only facts learned the hard way: (a) Windows has no "DejaVu Sans"
  family, so the backend must load the committed TTF; (b) loading that TTF by
  path from the cross `test.exe` failed (`CreateFontFileReference` on the WSL
  UNC path) — the Windows backend needs either a Windows-visible font path
  (`CX_FONT_PATH`) or `CreateCustomFontFileReference` over the embedded bytes.
  Follow-up probe: a `.exe` run from WSL cannot open WSL files at all
  (`CreateFileW` on `\\wsl.localhost\...` returns error 3, and `_wfopen` fails
  the same way) — the Windows process gets no 9P access to the Linux FS. So the
  DirectWrite test must receive the TTF through a Windows-visible path: `win.sh`
  can copy it to the Windows temp dir and export `CX_DWRITE_FONT=C:\...`, which
  also exercises the production override the backend will support.
  First raster attempt (`GetGlyphIndices` → `CreateGlyphRunAnalysis` →
  `GetAlphaTextureBounds`) built and linked but failed at runtime: the glyph
  advances passed to `DWRITE_GLYPH_RUN` must be in DIPs (design units scaled by
  `fontEmSize / designUnitsPerEm`), and `CreateGlyphRunAnalysis` takes
  `renderingMode`/`measuringMode` (not a texture type). The probe was reverted to
  keep the cross gate green; the backend must scale advances and then request
  `DWRITE_TEXTURE_ALIASED_1x1` bounds.
  Follow-up: a standalone `.exe` now succeeds end to end with
  `DWRITE_MEASURING_MODE_GDI_CLASSIC` (`createGlyphRunAnalysis` OK, bounds
  1,-11,10,0 for "H" at 16pt, gi=43, upem=2048) — so `NATURAL` was the failing
  mode. The same code inside the test suite still fails for an unknown reason;
  the next attempt must print the failing step/HRESULT (the suite only reports
  the test name), then move the working sequence into the backend.
- No new dependencies in `build.py` for other platforms; Windows links
  `dwrite`/`d2d1` only in the Windows branch, macOS frameworks only on macOS.

## 9. Embedding hosts and macOS (design + skeleton)

- `mol/host/embed.h`: a host-agnostic `Host` wrapper that renders into a
  caller-provided canvas and receives events through a queue
  (`EmbedHost::setCanvas(Canvas)`, `EmbedHost::pushEvent(Event)`), so a Qt/GTK
  widget can own the surface and pump. Qt (`mol/host/qt6`) and GTK
  (`mol/host/gtk4`) adapters stay behind `__has_include` and are not built in
  CI here; the queue/render loop and its tests are platform-free.
- macOS through SDL: reuse `SDL3Host`/`Sdl3GlSurface` unchanged; document the
  required `SDL_WINDOW_METAL`/`SDL_GL` choice and ship a `dev/mac.sh` skeleton
  that fails with a clear message when the toolchain is absent (no pretending).
- Tests: `EmbedHost` canvas/event queue contract, resize, damage forwarding,
  idle when the queue is empty; platform adapters compile-only guards.

## Gates

Each track: `JOBS=2 ./dev/build.sh` green (0 ERR), `./dev/accept.sh`
`M0 ACCEPTED`/`M1 ACCEPTED` (plus new gates), `./dev/win.sh` still passes for
anything touching shared code; commit on the branch, worktree clean, report the
API, numbers and edits outside the owner's paths.
