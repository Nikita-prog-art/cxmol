# cxmol — backlog

## Done

Closed by a merged gate; numbers come from the merge run. A done item keeps only
what the gate proves — the historical detail lives in the commit.

- **B23 — One matrix gate**
  `dev/matrix.sh` runs build → accept → win → atspi → molc, writes one log per
  step plus `report.md` with the numbers, prints PASS/FAIL naming the failed
  step, WARNs when 1-min load exceeds nproc/2, flags `--quick`, `--no-win`,
  `--no-atspi`, `--jobs N`. Quick 21.6 s, full matrix 50.7 s
  (agent run); merge run on a quiet machine: 354 native tests, 0 ERR, bench
  1440p p50 1521 µs / p95 2148 µs (max 2953), pango 1430/2136, 4K cpu p95
  3480 µs, sdl+gl 10782 µs, compare mean 0.837 / fraction 0.0208. Windows side
  of the matrix run: 333 tests, 0 ERR; 4K cpu p95 1927 µs, win32+gl 9911 µs;
  compare mean 0.428 / fraction 0.0041. Not covered: the macOS gate; `--compare` prints no
  `max_abs_diff`; `--quick` still runs the AT-SPI client inside `accept.sh`.

- **B12 — Damage refinement**
  Overflow no longer collapses to `bounds()`: the pair of stored rects with the
  smallest area growth is united, `absorb()` takes the rects the grown box now
  touches, and `overflow()` still counts every capacity event. 9 edits keep
  1000 px² stored vs 1700 for `bounds()` and 4000 for the window; 13 edits in
  96×64 store 2112 px² vs a 6144 px² full repaint and the damaged render is
  byte-identical to the full one; 40 edits store 12384 vs 76800. `sizeof(Damage)`
  is still 152 bytes, NaN components are ignored. Gate: 6 new tests (9, 40 and
  13-edit cases, a 200-iteration seeded property over coverage/disjointness/
  determinism, raster pixel equality, fixed size) that fail on the old
  implementation (ERR 5). Not covered: multi-rect damage through a real GL
  context; the eviction is greedy, not globally optimal.

- **B26 — Property-test coverage**
  Seeded property tests for the a11y snapshot diff (3 seeds × 60 random trees:
  every event justified by a changed channel, count and focus→pre-order order
  exact; idempotence; overflow stops exactly at 256) and for GL batching
  (3×80 random lists: one batch per non-empty scissor run, 4 vertices per
  command, no empty batches; 2×60: a per-row pixel model over a 128×96 readback
  matches command order and clip bounds). Injections prove the gates: a spurious
  `NameChanged` gives 9 ERR, no flush on a clip change gives 1 ERR, ignoring the
  per-command scissor gives 3 ERR. No production bugs found. Not covered: a
  texture-change flush (the GL path has one shader/atlas), text in the pixel
  model, AA edges.

- **B7 — UAX#14 line breaking and cluster-aware splits**
  `breakLines` is one greedy pass over clusters with a last-opportunity record:
  an LB7/LB9/LB12/LB13/LB14/LB21/LB8a/LB28 subset, space runs skipped as whole
  clusters, forced splits keep base + marks + ZWJ sequences together and absorb a
  trailing hyphen/closer. O(n), no heap, deterministic. Gate: 12 new tests
  (TextBreak + a Pango Arabic case) that fail on the old implementation
  (ERR 10); a 400k-case scratch fuzz (not committed) found 0 invariant
  violations. Not covered: LB25 numbers, dictionary rules (Thai/Indic), the CJK
  ID class, mandatory BK/CR/LF breaks, a hyphen glyph at a soft break, LB19
  quotes, only ASCII SP is a delimiter; proportional backends still measure
  advance per code point.

- **B4 — Shaped-glyph ink**
  `Glyph` carries `u32 glyph` (last field, defaults to `noGlyphId`), so shaper
  indices survive into `rasterize()`: Pango stamps `pango_glyph_string` ids
  behind a font-program guard (`checkSumAdjustment`), DirectWrite stamps
  analyzer indices, stub/sdl_ttf keep the codepoint path byte-identically.
  `InkStats` counts glyph vs codepoint loads. Gate: recording tests (3 glyph /
  0 codepoint loads for "سلام"), joined vs isolated ink differs by ~30 % of
  pixels and repeats byte-identically, "لا" and "fi" collapse to one glyph at
  the same width; 7 new tests, red before (ERR 4); window gate `test.exe` 337.
  Not covered: the GL atlas is still keyed by codepoint (B13), sdl_ttf has no
  shaper, an id is only valid for the same font program, DWrite has no visual
  joined-form check, bidi stays at B6.

## Backlog

### Platform coverage

**B1 — CoreText backend and macOS run** · blocked on hardware
`mol/text/coretext` (`CTLine`/`CTRun` shaping, A8 ink), a native macOS suite and
`dev/mac.sh` becoming a real gate. `dev/mac.sh` already fails honestly without
the toolchain. macOS windowing goes through unchanged `SDL3Host`; document the
`SDL_WINDOW_METAL` vs `SDL_WINDOW_OPENGL` choice. Done when the suite runs on
macOS and `todo` opens a window there.

**B2 — Qt5 adapter**
Qt 5.15.15 dev packages are installed (`pkg-config Qt5Widgets`), so a Qt5
`QWidget` adapter on `EmbedHost` is a gate, not new code: no `Q_OBJECT`,
`QImage::Format_RGBA8888`, compiled only when pkg-config finds Qt5, mirrored off
the Qt6 adapter and its tests. Done when it compiles, passes the embed tests and
is skipped honestly elsewhere.
The native-MSVC build path is dropped: stdwin has no MSVC support at all (no
`_MSC_VER` branches, clang-only), so the Windows gate stays nix mingw-clang 23.

**B3 — SDL3 host on Windows has no UIA provider**
Only `Win32Host` answers `WM_GETOBJECT`. Either wrap the SDL3 HWND with the same
provider or make "Win32 host on Windows" the documented rule.

### Text

**B4 — Shaped-glyph ink**
`rasterize()` loads the glyph for `Glyph::codepoint`, so Arabic joining forms and
ligatures get correct advances but isolated-form ink (Pango and DirectWrite
alike). Needs a glyph-id field in `Glyph` or a per-run side channel — a contract
change, so it needs a plan, not a patch. Acceptance: "سلام" paints joined forms,
byte-identical across repeats, existing glyph-count invariants unchanged.

**B5 — DPI-scaled GL glyph atlas**
Under `setContentScale(1.25)` the atlas is magnified, not re-rasterized, so GL
text edges are softer than CPU/DPI-native text at 125 % and above. Acceptance:
at 1.0/1.25/1.5/2.0 the GL glyph cache is keyed by (font, style size × scale) and
`--compare` stays within mean ≤ 4/255, edge fraction ≤ 3 %.

**B6 — Full UAX#9 for mixed runs, mirroring, alignment**
We rely on Pango's levels and item reorder; there is no line-level reordering, no
punctuation mirroring, and only `String` aligns to direction. Label/Button/Page
alignment needs a new brick property. Also: the caret in mixed runs uses
`measure(prefix)` and the paragraph direction, which can differ from full-run
shaping by up to one advance.

**B7 — UAX#14 line breaking and cluster-aware splits**
`breakLines` is greedy on ASCII spaces plus code-point split for over-long words;
a split can start a line with a combining mark. Add break opportunities per
UAX#14 and keep a base with its marks when splitting.

**B8 — `String` editing gaps**
No punctuation in `Key` (letters/digits/space only), no selection, clipboard,
Home/End/Delete, and the cursor shape requested by the view is not applied by
`mol/host`. `setValue` still truncates on a byte boundary, so an over-long value
can end mid-code-point. Acceptance: typing punctuation and RTL text works, the
stored value is always valid UTF-8, and the host applies `Cursor`.

**B9 — `sdl_ttf` metrics and font embedding**
`metrics().advance` is the nominal `M` advance, so inherited breaking is
approximate on a proportional face (Pango is exact on Linux). The font is a
committed file loaded at its compile-time path; embed the bytes so a binary is
self-contained and `CX_FONT_PATH` becomes an experiment only.

**B10 — Pango glyph raster cache**
Shaping is cached; `FT_Load_Char` per glyph per draw is not. Only worth doing if
a future frame rasterizes much more text — the SDL_ttf `GlyphAtlas` is the model.

### Rendering

**B11 — Vulkan renderer**
A third renderer behind the same `GlSurface`-style seam (an explicit
`Renderer` seam would be the first step). Known trap: the dozen driver in WSL only
loads when the app is started via `wsl.exe … app.exe` from Windows.

**B12 — Damage refinement**
8 rects with bounding-box collapse on overflow, and touching rects merge. A deep
tree edit can degrade to a full repaint. Acceptance: 9+ simultaneous edits repaint
less than the window, pixel-equality preserved.

**B13 — GL atlas parity**
Atlas keyed per code point (no kerning/ligatures), `linear` filtering, so GPU and
CPU AA differ on edges by design. Optional goal: derive atlas keys from shaped
glyph ids (depends on B4) and match CPU coverage more closely.

**B14 — Software-GL budget**
llvmpipe has its own 25 ms budget while hardware GL is gated at 16.6 ms; the
budget list is a special case. Revisit if the gate host changes.

### Hosts and interactivity

**B15 — Live interactive GL on a real display**
Every GL gate here is offscreen/hidden-window: SDL with the offscreen driver,
Win32 hidden windows, EGL surfaceless FBOs. "0 % CPU while idling" is proven by
frame/action/swap counters and by `MsgWaitForMultipleObjectsEx` timings, not by a
live window on screen. Acceptance: one interactive session per platform with a
real display, an idle CPU sample and a visible GL frame.

**B16 — IME beyond composition**
Candidate windows, Win32 dead keys and macOS IME are out of scope; Qt's
`QInputMethodEvent` and GTK's `GtkIMContext` are not bridged to `Composition*`
events, so an embedded widget gets no composition. Acceptance: composition
commits through both embedding adapters with one frame per commit.

**B17 — Windowed GL gates**
`--win32-shot --gl` reads the back buffer and swaps afterwards; hidden windows are
what make this deterministic. Keep documenting the swap-before-read rule, and add
a human visual check recipe (the BMP → PNG crops under `.tmp/`) to the release
checklist.

### Accessibility

**B18 — Caret, selection and granular edits**
`EditableText.InsertText`/`DeleteText`/`SetCaretOffset` and all selection methods
return false, and UIA has no range provider: only a whole value can be written.
A screen reader can read and replace text, but not navigate inside it. Acceptance:
insert/delete at a caret offset reach `String` in one frame and emit
`TextChanged` spans.

**B19 — Cross-process UIA verification**
The UIA client is in-process (`test.exe`); no Inspect.exe or Narrator run. The
hidden test window has no session desktop of its own under WSL, so this needs a
real interactive Windows session. Acceptance: an external client walks the tree and
receives focus/name/value/enabled/structure events.

**B20 — AT-SPI cache**
`Cache.GetItems` returns an empty array and no `Cache.AddAccessible`/
`RemoveAccessible` is emitted, so clients fall back to per-property calls. A real
cache also removes the per-call cost of a 512-node snapshot walk. Note the event
form: we send `siiv(so)`, not `siiva{sv}` with a property dictionary.

**B21 — State sources and coordinates**
`enabled` has one source (`Button::Disabled()`); other bricks have no disabled
property. Screen and window coordinates are identical because there is no
decorated top-level window above the page. `GetApplicationBusAddress` returns `""`
on purpose — returning a bus address makes libatspi openP connection the
daemon drops. If a peer-to-peer bus is ever added, that is the switch.

**B22 — UIA text-changed assertion**
The provider raises `UIA_Text_TextChangedEventId` but the client test does not
subscribe to it; the write is asserted through the property event and a fresh
`ValuePattern` read. Also: structure events carry a null runtime id.

### Build, gates, developer workflow

**B24 — `win.sh` staging fragility**
Windows temp staging falls back to a worktree UNC path when `/mnt/c` is read-only
under the file sandbox; `cmd.exe` warns on a UNC cwd. Works, but the fallback
branch is the one that usually runs here — worth making the primary path
sandbox-independent.

**B25 — Ungated GTK controller field reads**
GTK4 has no public `GdkEvent` constructors, so the suite drives the `dispatch*`
entry points directly; the ~10 lines per controller that read fields off a
`GdkEvent` are not exercised. Same shape of gap: Qt wheel sign is unit-tested but
not verified against a real wheel.

**B26 — Property-test coverage**
Layout has randomized seed-stable property tests; damage merging, the a11y event
diff and GL batching would benefit from the same treatment (bounded, inline
expectations, no goldens).

## How a backlog item is closed

Every item above needs, in this order:

1. a gate that fails before the change and passes after it — a new counter, a new
   assertion or a new line in `accept.sh`/`win.sh`/`atspi.sh`, never a stored image;
2. a run of the whole matrix on an unloaded machine, with the numbers pasted into
   the change report;
3. a note on what is still not covered (the honest-limitations section of the
   original track document);
4. no regression in: idle = 0 frames, ≤ 2 frames per interaction, 0 pool
   allocations per frame, byte-identical suite over three runs.
