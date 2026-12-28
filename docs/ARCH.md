# cxmol — architecture

A native C++26 UI toolkit built on [stdwin](../third_party/stdwin). It borrows
`$mol`'s execution model — atoms, fibers, display lists — as composited library
code. The thesis:

- **Declare UI in a tree language, compile it to C++.** `.view.tree` is generated
  by `tools/molc` into `.build/gen/*.view.h` at build time; there is no runtime
  DOM, no reflection and no hand-written `bind()`.
- **Typed everything.** Typed theme tokens instead of CSS-like style maps;
  `stl::` containers and `StringView` instead of the standard library.
- **Paint is a deterministic display list.** Layout and paint are verified by
  invariants, display-list dumps and counters — never by golden screenshots.
- **Idle costs nothing.** Zero frames, zero actions, zero pool allocations while
  the host waits.
- **Seams are real, not decorative.** Two hosts, one CPU and one GPU renderer and
  four text backends all run the same unit suite, and are cross-checked pixel to
  pixel against each other.

## 1. Layers

Dependencies point downward only; `mol/view`, `mol/bricks` and `app/*` never
reach into a host or renderer implementation.

```
        app/hello   app/counter   app/todo          tools/molc (build time)
             │           │            │                    │ generates
             └───────────┴────────────┘                    ▼
                          │                        .build/gen/*.view.h
                  mol/bricks  (page, row, button, string, label,
                          │    scroll, virtualized list, theme)
                  mol/view    (tree, bind, measure/arrange/paint, focus,
                          │    keys, wheel, scroll, hover, composition)
        ┌─────────────────┼──────────────────┬──────────────────┐
   mol/layout         mol/paint           mol/a11y           mol/prop
   (flexbox)      (geom, canvas,       (mirror, snapshot,    (CX_PROP*)
                   DrawList, damage)    diff, atspi)
                          │
             ┌────────────┴────────────┐
        mol/raster                  mol/gl
        (CPU RGBA8)                 (GL 3.3 / GLES3)
             └────────────┬────────────┘
                     mol/host   (Host iface, headless, SDL3, Win32, Embed,
                          │      Qt5, Qt6, GTK4; UIA lives here too)
             ┌────────────┴─────────────┐
        mol/mem, mol/action, mol/frame, mol/text, mol/time
```

`mol/time` (one monotonic clock), `mol/paint/geom.h` + `canvas.h` (the value
vocabulary) and `mol/text/text.h` (the text contract) are the shared floor:
everything else may depend on them, they depend on nothing in-tree.

## 2. Module reference

| Path | Role | Entry points |
| --- | --- | --- |
| `mol/mem` | atoms and tasks | `Mem<T>` (Stale/Doubt/Fresh/Final, lazy, deduplicating, `same()` cutoff), `Pool` lifetimes, subscriptions, `Fiber` |
| `mol/action`, `mol/frame` | side effects and the frame queue | `Action`, `Frame::schedule(deadline)`, `request_frame()`, frame/action counters |
| `mol/paint` | frozen vocabulary and the display list | `Size/Point/Rect/Color`, `Canvas`, `DrawList` (`rect`, `round`, `clip`, `text`, `image`, `toText()`), `Damage` |
| `mol/raster` | CPU RGBA8 rasterizer | `rasterize(DrawList, Canvas, Damage?, TextBackend*)`; AA rects/rounds, clip, text via backend, opaque-rect fast paths |
| `mol/text` | the text contract | `TextBackend` (`match`/`shape`/`rasterize`/`metrics`), deterministic `stub`, UAX#14 `breakLines`, UAX#9 `bidiClass`/`bidiParagraphLevel`/`bidiLevels`/`lineVisualOrder`/`reorderLine`/`mirroredCodepoint`/`bidiGlyphs`, `TextAlign`/`textAlignOffset`, `textDirection`, `nextClusterBoundary`/`prevClusterBoundary`, `FontChain`/`FaceStyle` |
| `mol/text/tex` | TeX math typesetter | `tex::layout(formula, baseSize, display)`: recursive-descent parser + layout to text/rule prims; fractions, roots, scripts, Greek/operators, sums/integrals with limits, matrices, aligned; unsupported input returns `ok=false` |
| `mol/text/sdl_ttf` | SDL3_ttf/FreeType backend | `SdlTtfBackend`, `GlyphAtlas` keyed by (font, size, dpi), committed DejaVuSans |
| `mol/text/pango` | native Linux shaping | `PangoTextBackend`: itemize + item `analysis.level` + mol/text L2 (`lineVisualOrder`), FreeType A8 ink, bounded LRU shape/metrics cache, fixed-capacity A8 glyph raster cache (256 entries, 256 KiB arena, strict LRU) |
| `mol/text/dwrite` | Windows shaping | `DirectWriteTextBackend`: `IDWriteTextAnalyzer`, grayscale-AA A8 masks, in-memory font file |
| `mol/host` | window/event/present seam | `Host` (`poll`, `wait`, `present`, `present(Canvas, Damage)`, size, dpi, GL hooks), `HeadlessHost`, `SDL3Host`, `Win32Host` (+`Win32UiaProvider`, `Win32WindowGlSurface`, GDI capture) |
| `mol/host/embed` | platform-free embedding | `EmbedHost`: caller-owned canvas, thread-safe event queue, damage present |
| `mol/host/qt6`, `mol/host/qt5`, `mol/host/gtk4` | widget adapters | `Qt6Surface`/`Qt6Embed`, `Qt5Surface`/`Qt5Embed`, `Gtk4Surface`/`Gtk4Embed`; compiled only when pkg-config finds the toolkit (Qt5 has its own test binary) |
| `mol/gl` | GPU renderer | self-contained loader (`gl::Api`), `GlSurface` seam, one-shader SDF + R8 text atlas, batches, scissor damage, `setContentScale` |
| `mol/layout` | flexbox subset | `FlexStyle`/`FlexItem`, `flexMeasure`/`flexArrange`, `MeasureCache` keyed by (width, version) |
| `mol/view` | the tree | `View` (children, bounds, `measure`/`arrange`/`paintTree`, `bind`, `invalidate`, focus/scroll/clip), `ViewRoot` (`handle`, `make<T>`, `frameNeeded`, `paint`, `takeDamage`, `drawnNodes`/`skippedNodes`, `focused`/`hovered`/`cursor`, `dumpViewTree`), a11y virtuals |
| `mol/bricks` | components | page, row/flex box, button, string, label, paragraph, text area, markdown (`MarkdownView` + `markdown::parse`/`layout`), scroll (sticky-bottom opt-in), virtualized list, `theme` (typed light/dark tokens incl. `link`/`divider`), `viewKind`/`dumpProps` |
| `mol/prop` | property macros | `CX_PROP`, `CX_PROP_TEXT`, `CX_PROP_MEM`, `CX_PROP_ACTION` |
| `mol/a11y` | accessibility mirror | `A11yRole`, `dumpA11yTree`, `buildA11ySnapshot`, `diffA11ySnapshots`, `buildAtspiCache`/`diffAtspiCaches`, `AtspiProvider` |
| `tools/molc` | tree compiler | `.view.tree` → `.build/gen/<Class>.view.h` + `loc.h`/`loc.json`; `selftest.sh` proves determinism and compile-failure gates |
| `app/hello`, `app/counter`, `app/todo` | smoke, M0 slice, M1+ slice | see `--help`/README flags |

## 3. One frame, end to end

```
host.poll(Event)            → Win32 WndProc / SDL events / scripted queue
  ViewRoot::handle(Event)   → hover, focus, keys, wheel→nearest scrollable
  Mem::invalidate()         → dependents go Stale/Doubt; equal value stops it
  Action queue              → coalesced: N changes in one frame = one frame
Frame::run()
  scene.arrange(size)       → View::arrange(Rect): measure (MeasureCache) + flexArrange
  ViewRoot::paint(list)     → DrawList, clips, scroll offsets; counts drawn nodes
  root.takeDamage(Damage)   → dirty rects recorded by invalidate()
  renderer:
    CPU: rasterize(list, canvas, damage)   → Canvas
         host.present(canvas, damage)      → copies damaged pixels only
    GL:  GlRenderer::draw(list, damage)    → scissor per damage rect, one VBO
         GlSurface::swap()                 → SDL_GL_SwapWindow / SwapBuffers
idle: Frame has no action and no deadline
  host.wait(deadline)       → blocks in MsgWaitForMultipleObjectsEx / SDL / queue
                              zero frames, zero actions, zero pool allocations
```

`mol/time/clock.h` is the only clock (`nowUs`, `foreverUs`, `noWaitUs`); frame
deadlines and host timeouts share its unit, so `Frame::nextDeadline()` is passed
straight to `Host::wait`. No wall-clock time in layout, paint or raster.

## 4. Frozen value vocabulary

`mol/paint/geom.h` and `mol/paint/canvas.h` are `constexpr`, header-only, in
namespace `cx`, and cross-module by contract. Do not add a second rect or pixel
buffer type; do not wrap `Rect`.

- `cx::f32` is `float`; `Size`, `Point`, `Rect` are aggregates; y grows down,
  origin is the window's top-left; pixel coordinates are continuous floats and
  the rasterizer rounds.
- `Rect::contains` is half-open `[x, right) × [y, bottom)`; `unite` ignores empty
  inputs; `isEmpty` covers `w <= 0`, `h <= 0` and NaN extents.
- `Color` is RGBA8 with `u8 == char8_t` (casts are explicit).
- `Canvas` is a **view, not an owner**: `width/height/stride/pixels`, RGBA8
  non-premultiplied, caller-owned storage, `empty()`, `row(y)`.

Conventions every renderer keeps: straight-alpha blending, deterministic
compositing, clipping never writes outside the clip stack, zero-size canvases
and empty lists are no-ops.

## 5. Reactivity

- `Mem<T>` statuses: **Stale** (needs recompute), **Doubt** (transitive input may
  have changed), **Fresh** (current), **Final** (never changes again). Lazy — a
  value is computed only when read. Deduplicating — one recompute serves all
  readers in a round. Equality stops propagation through `same()`, the
  per-type customization point. Cycles fail fast; re-entrancy is supported.
- Atoms and subscriptions live in pools. Pool death drops every subscription;
  nothing dereferences freed pool memory.
- `Action` is *not* memoized: every call runs its body. It is the escape hatch
  for side effects, not a `Mem`.
- `Frame` owns the per-frame queue. Actions scheduled during a frame run at the
  end of that frame or in the next, never twice. Two changes before `run()`
  coalesce into one pass.
- A `Fiber` is a task with a 64–256 KB stack. Never one fiber per atom.

## 6. View tree

- Parents own children through a pool; `bind()` wires `Mem`/`Action` — generated
  from the tree for app components, manual for bare `View`s.
- `measure(Constraints)` is pure and returns a `Size`; `arrange(Rect)` assigns
  bounds and offsets children; `paint(DrawList&)` appends in tree order.
- `invalidate()` marks the view dirty, records its arranged bounds into the
  root's `Damage` and asks for **at most one** frame.
- Input: `ViewRoot::handle` routes mouse move → hover + cursor, wheel → nearest
  scrollable ancestor (clamped), keys → focused view then ancestors, Tab/Shift+Tab
  → next/previous focusable in tree order, mouse down on a focusable view → focus.
  Painting clips children when `clipsChildren()` is set and offsets them by
  `scrollOffset()`.
- Cursor: a view overrides `cursor()` (String → Text, Button → Hand),
  `ViewRoot::cursor()` reports the first non-Arrow request of the hover chain,
  and the app loop forwards it to `Host::setCursor()`. A host applies it only
  when the shape changed: `HeadlessHost` records and counts it, `SDL3Host`
  caches system cursors and calls `SDL_SetCursor`, `Win32Host` calls
  `SetCursor` and re-applies from `WM_SETCURSOR` (Windows resets the cursor on
  every mouse move).
- IME composition lives on the focused `String`: `startComposition`,
  `updateComposition`, `commitComposition` (one frame), `cancelComposition`.
  Preview text is an overlay on the value — no new draw commands.
- Selection lives on the focused `String` as well: a caret and an anchor, both
  on cluster boundaries. Shift+arrows and Shift+Home/End extend it, a plain
  arrow collapses it, Ctrl+A/C/X/V go through the view context's clipboard, and typing,
  pasting or an IME commit replaces it. The highlight is one translucent `Rect`
  behind the text (`Theme::selection`), again no new draw command kind.
- Each `ViewRoot` owns its `Clipboard` (`mol/host/clipboard.h`): a dynamically
  sized in-process copy that always works (large selections are kept whole),
  plus an optional system backend a host installs (`SDL3Host` → `SDL_SetClipboardText`, `Win32Host` →
  `CF_UNICODETEXT`). `set()` writes through, `refresh()` pulls the system copy in
  before a paste; a failure keeps the in-process copy.
- The `Composition*` events are always queued by the host, never raised by the
  tree: the Win32 `WM_IME_*` handler, SDL3's IME events and the Qt
  `QInputMethodEvent`/GTK `GtkIMContext` bridges translate to one vocabulary,
  and only the app loop routes them to the focused field. `String::caretRect()`
  is the published caret (in `windowBounds()` space) that puts a candidate
  window at the caret: Qt answers `ImCursorRectangle`/`ImSurroundingText`/
  `ImCursorPosition` from it, GTK moves its IM context's cursor location.
- `Event::textCaret` is the IME cursor *inside* the preview: a UTF-8 byte offset
  (`noTextCaret` when the toolkit reports none). `String` snaps it down to an
  editing cluster, paints the composition caret there and publishes that
  rectangle through `caretRect()`, so the candidate window follows the
  composition cursor; a commit still inserts the whole preview in one frame.
- Introspection: `viewKind()` and `dumpProps()` feed `cx::dumpViewTree`, a
  deterministic pre-order dump with bounds and flags, used by `todo --inspector`.

## 7. Layout

`mol/layout` is a flexbox subset with no dependency on view or bricks:
`FlexAxis{Row,Column}`, `FlexAlign{Start,Center,End,Stretch}`,
`FlexJustify{Start,Center,End,SpaceBetween}`, `FlexStyle{axis, grow, shrink,
basis, gap, align, justify, min/max}`. Bottom-up: the caller fills `content`,
`flexMeasure` returns the container size, `flexArrange` computes offsets and
final sizes (grow by `grow`, shrink by `shrink * basis`, never negative, never
below min; min wins over shrink, max wins over grow). `MeasureCache` is keyed by
`(width, version)` and does not allocate on a hit.

## 8. Text

One contract, four backends. `TextBackend` = `match` / `shape` / `rasterize` /
`metrics` / `lineAdvance`; `shape()` without a glyph buffer is the measure call
and must report `count = 0`, `truncated = total > 0` (a violation here once made
Pango paint no ink at all — see §14).

| Backend | Platform | Shaping | Ink |
| --- | --- | --- | --- |
| `stub` | always | one 8 px box per code point | deterministic 1-bit |
| `sdl_ttf` | Linux/any with SDL3_ttf | FreeType | blended A8, glyph atlas |
| `pango` | Linux | Pango itemize + reorder + shape | FreeType A8 with a 256-entry / 256 KiB strict-LRU raster cache, 64-entry LRU shape cache |
| `dwrite` | Windows | `IDWriteTextAnalyzer` | DirectWrite grayscale-AA A8 |

Rules that hold across backends:

- Glyphs are stored in **visual** order (non-decreasing `x`); `byteOffset` and
  `cluster` stay **logical** UTF-8 byte offsets, and `level` is the UAX#9
  embedding level the glyph was shaped at. `width == sum(advance)`, and
  `measure() == shape().width`. `Glyph` is seven 4-byte fields (`codepoint`,
  `byteOffset`, `cluster`, `x`, `advance`, `glyph`, `level`), so it has no
  padding and `memcmp`/determinism checks keep meaning the same bytes; the GL
  and render atlases key on the shaped glyph id, never on `level`.
- `breakLines()` measures through `lineAdvance()`, never `metrics().advance`: the
  default is one nominal advance per code point (exact for the fixed-width stub),
  and `sdl_ttf` overrides it with the real per-glyph advances plus adjacent
  kerning, cached per (26.6 size, code point) and (size, glyph pair). On a
  proportional face the inherited nominal `M` advance wrapped twelve `i` into
  four lines and put 128 px of `W` ink on a 112 px line; the shaped advance does
  neither. The override is bit-identical to `measure()`, and it never touches the
  size stamp that pairs `shape()` with `rasterize()`.
- A display-list text command names its own `TextStyle` (defaulting to
  `defaultTextStyle()`), so one frame can mix caption, body and brand sizes:
  the CPU rasterizer shapes the run at that size and the GL scene keys its
  glyph atlas by it. `TextStyle` also carries a weight, an italic flag and a
  `FontFamily` (`Default`/`Mono`/`Math`); a single-face backend may ignore them
  (like it may ignore size), while a `FontChain` orders its faces by
  family/weight/slant match first and then falls back by coverage — so a bold
  run takes the bold face for its letters and the regular symbol face for an
  arrow the bold face lacks. `FontChain::add(backend, FaceStyle)` registers a
  face's style; the chain holds up to 16 faces (`FontChain::metrics` uses the
  style-preferred face, and the per-group rasterizer dispatch is unchanged).
- `rasterize()` carries no style, so it uses the em size stamped by the last
  `shape()` (the pairing rule). The GL glyph atlas relies on it: it shapes each
  run at `style.size * contentScale` and rasterizes at that em, keyed by the
  shaped glyph id (or the code point for a backend without a shaper), so a DPI
  change re-rasterizes the mask instead of magnifying a logical one (§9).
- Ink follows the shape: `Glyph::glyph` carries the shaper's own glyph id (Pango's
  `PangoGlyph`, `IDWriteTextAnalyzer`'s glyph index) and `rasterize()` loads that
  id, falling back to `codepoint` only when the field is `noGlyphId` — the stub
  and `sdl_ttf` stamp nothing, so their ink is unchanged. Ids are face-relative;
  Pango stamps them only for items whose font is the same font program as the
  rasterizer's face (`head.checkSumAdjustment`), so a fontconfig substitution
  degrades to the isolated form instead of a wrong outline. Joined Arabic forms
  and ligatures (`سلام`, `لا`, `fi`) therefore paint joined ink at the same width
  and the same logical `byteOffset`/`cluster`.
- Deterministic for the same font bytes. The committed DejaVuSans is **embedded**
  in libmol: `tools/embed_font.py` renders `mol/text/sdl_ttf/DejaVuSans.ttf` into
  `.build/gen/DejaVuSans_ttf.cpp` (generated, never committed, byte-identical on
  every regeneration) and `SdlTtfBackend` opens those bytes through
  `FT_New_Memory_Face` and `TTF_OpenFontIO`, using their FNV-1a hash as the atlas
  identity. `CX_FONT_PATH` still selects a file instead (an experiment:
  `SdlTtfBackend(u8"")` forces the embedded bytes), and DirectWrite keeps its own
  `IDWriteFontFileLoader` over the same TTF bytes (`CX_DWRITE_FONT`).
- Direction: `textDirection()` applies UAX#9 P2/P3 (first strong character,
  `Neutral` when there is none) and `bidiParagraphLevel()` turns the same answer
  into the paragraph embedding level (1 for RTL, 0 otherwise). Caret, Delete and
  Backspace move by editing cluster, never by byte.
- Bidi: `bidiLevels()` resolves P2/P3, W1–W7, N1/N2, I1/I2 and L1 into one level
  per code point in caller-owned storage, and `lineVisualOrder()`/`reorderLine()`
  apply L2 to the **whole line**, so a mixed line is one permutation instead of
  per-run mirrors (`BidiRun`, `lineVisualOrder(order[visual] = logical)`).
  Everything is deterministic and allocation-free. Pango takes `analysis.level`
  from each `PangoItem`, reorders items with the same L2 and stamps
  `Glyph::level`; the backends without a shaper (stub, `sdl_ttf`) call
  `bidiGlyphs()`, which computes levels, reorders whole clusters and restores a
  cluster's internal logical order. Explicit embedding/override/isolate
  controls and the N0 bracket-pair rule are not applied: formatting controls are
  boundary neutrals and brackets resolve through N1/N2.
- L4 mirroring: `mirroredCodepoint()` is the compact `Bidi_Mirroring_Glyph`
  table (brackets, quotes and the frequent math signs, ~130 pairs) applied only
  at odd levels. Pango mirrors through the shaped glyph id while the logical
  `codepoint`/`byteOffset` stay untouched, so existing ink and cache tests keep
  their meaning; `stub`/`sdl_ttf` replace the codepoint before rasterizing,
  which is how a backend without a shaper draws `(` as `)` after an RTL run.
- Alignment: `TextAlign{Start, End, Center}` with `textAlignOffset()` is a brick
  property (`Align` on `Label`, `Button`, `Page` and `String`). `Start`/`End`
  follow the brick's own paragraph direction, so an RTL label with the default
  `Start` paints at the right edge; `Button` defaults to `Center` (the M1 look)
  and the other bricks to `Start`. The offset may be negative for an overlong
  run; the caller clips.
- The `String` caret and selection come from the shaped glyph geometry
  (`glyph.x` plus `glyph.level`, a cluster's right edge at an odd level and left
  edge at an even one) rather than from `measure(prefix)`, so a mixed logical
  prefix whose visual span differs still places highlight and caret on the same
  visual boundary. A run that does not fit the fixed caret scratch falls back to
  the historical prefix-width mapping.
- Line breaking is inherited by every backend (`TextBackend::breakLines`) and is
  the pairwise subset of UAX#14: opportunity after a space, ZWSP and hyphen,
  glue on both sides of NBSP/WJ, no break before a closer or after an opener, no
  break before a mark or after a ZWJ. A word with no opportunity at all is split
  on cluster boundaries (base + marks, whole ZWJ sequence), never starting a line
  with a combining mark; `advance` per code point is the width, so a proportional
  face breaks approximately while `shape()` stays exact.
- Keys carry printable punctuation, not just letters/digits: `cx::keyAscii(key,
  mods)` is the one table (US layout, Shift gives `!` / `:` / `?` …) and
  `cx::keyFromAscii(code)` is its inverse, which every ASCII-keyed backend maps
  through. A host that knows the layout's character (Qt6, GTK4) also fills
  `Event::text` on a key down and the widget prefers it over the key code.
- `String` state is fixed-size: `setValue()`, the composition preview and
  insertions truncate on an editing-cluster boundary and never store half a
  code point, so `Value()` is valid UTF-8 whenever its input prefix is.
- Selection is an anchor plus the caret, drawn as one translucent `Rect` behind
  the text (`Theme::selection`, no new draw command); `Ctrl+A/C/X/V` go through
  the root-owned `mol/host/clipboard.h` seam (dynamically sized, system backend
  when the host has one) and typing, paste or an IME commit replace the selection.
- The cursor shape the view asks for is applied by the host (`Host::setCursor`,
  a no-op default; SDL3 caches `SDL_Cursor`, Win32 re-applies on `WM_SETCURSOR`).
- No text backend keeps caret/selection state: it is view-level, which is why
  the stub can drive the same editing tests as Pango.

- `TextArea::Flat` skips the surface and focus ring for a composer that paints
  its own card, but the caret is not part of the ring: a focused flat field
  still paints the caret (and `caretRect()` insets by the ring only when the
  ring is drawn), so a long input always shows where typing goes.

- `MarkdownView` (`mol/bricks/markdown.h`) parses Markdown once into flat
  `markdown::Document` arrays (blocks, spans, list items, TeX boxes; the
  document owns a copy of the source) and lays it out for a width into
  `markdown::Prim`s using only `theme()` tokens (`text`, `muted`, `link`,
  `divider`, `surface`, with `blend()` for code/quote tones). Inline and
  display TeX go through `cx::tex::layout` (`mol/text/tex.h`); a formula outside
  the supported subset keeps its source as visible paragraph text. Paint
  translates prims by `bounds()`, so it scrolls correctly inside a `Scroll`.
  Links are styled and underlined but not clickable (no URL hit-testing yet).
- `Scroll` has an opt-in sticky bottom (`setStickToBottom`/`scrollToBottom`):
  `arrangeContent` snapshots the previous maximum scroll before calling the
  virtual `arrangeChildren` hook, follows content growth while pinned, disarms
  when the offset was more than 12 px above the previous bottom, and re-arms
  once the offset is within 2 px of the bottom. `setStickToBottom(true)` and
  `scrollToBottom()` request a snap on the next arrange, so a caller can switch
  content before its new extent is measured. `holdScrollOnNextArrange()`
  suspends the follow for one arrange (a local expansion inside the content
  stays put while the pin keeps its state), and the offset still clamps when
  content shrinks. Wheel input on a sticky Scroll disarms the pin immediately
  when it moves up, even by a sub-notch touchpad delta, so the 12 px
  at-bottom window cannot snap small steps back. A changed content extent damages the scroll viewport even
  when the offset itself does not move, so partial presents repaint stale
  content after a contained block expands. With the option off the scroll is
  unchanged.

## 9. Renderers and damage

- **CPU** (`mol/raster`): RGBA8, AA rects/rounds, integer-pixel clip, text
  blended by coverage, fast paths for opaque rectangles, shared scratch grown
  once (no per-command allocation).
- **GPU** (`mol/gl`): no GL headers anywhere — `gl_api.h` declares its own types
  and resolves entry points through `getProcAddress`. One shader (SDF fills +
  rounded rects + textured text quads), one VBO/EBO, batches flushed on
  texture/scissor change, R8 glyph atlas keyed by (text backend, style size ×
  content scale, shaped glyph id), `setContentScale()` for DPI so the scene stays
  in logical points while the viewport/scissor use physical pixels. A scale change
  is a cache miss, so glyphs are rasterized at the physical em (`style.size *
  contentScale`) and their quads are placed on the physical pixel grid, not
  magnified. A shaped glyph's cell is its advance plus a small overhang margin
  (a joined or slanted outline can reach left of its origin, a ligature can
  overhang its advance); a zero-advance combining mark, which has no advance to
  bound it, gets a line-box-wide cell. Quads come from the run's `glyph.x` and
  advance, so kerning, ligatures and RTL visual order place GL ink exactly where
  the CPU places it. A backend that stamps no id (`stub`, `sdl_ttf`) keeps the
  pre-B13 code point key and mask. A backend whose metrics do not grow with
  `TextStyle::size` (the stub, by contract) keeps its logical mask and is
  magnified — re-shaping it would not produce a larger glyph.
  `GlRenderer::atlasGlyphs()`, `atlasGlyphWidth/Height()` (code point) and
  `atlasShapedGlyphWidth/Height()` (shaped id) expose the cache for the key
  tests.
- **`mol/render`** is the explicit seam and the backend-neutral half. A
  renderer is `cx::render::Renderer` (`valid`, `resize`, `setContentScale`,
  `draw(DrawList, damage, count)`, `setTextBackend`, dimensions, batch/atlas
  diagnostics, `backendName`) and a host lends it a `cx::render::Surface`
  (`begin`, `width/height`, `present(Rect)`, `swap`). Creation stays out of the
  seam: `init()` needs a backend-specific surface, so each renderer keeps its own
  overload. `cx::render::SceneBuilder` turns a `DrawList` into the shared
  batching (one index group per clip change, the vertex layout both pipelines
  declare, the R8 glyph atlas keyed by backend epoch × style size × content
  scale × (shaped glyph id | code point), the B13 shaped-cell/overhang rule, the
  em-scale rule for size-invariant backends) and hands masks to a `GlyphSink`
  the backend implements. `GlRenderer` and `VkRenderer` are thin API layers over
  that builder, so the two renderers cannot drift apart.
- **Vulkan** (`mol/vk`, B11): `VkRenderer` behind the same seam, one graphics
  pipeline (the same three modes: SDF fills/rounds, R8-glyph text, whole-pixel
  fill), the same damage-as-scissor contract, straight-alpha blending in the
  UNORM space GL uses (not sRGB, not premultiplied). `OffscreenTarget` — a
  `VkImage`, a host-visible readback buffer and `draw()` returning after the
  fence, so `pixel(x, y)` is a pointer read with a top-left origin — is the
  target. Headless only: no swapchain, no window, no present. The loader is
  opened at run time (`dlopen`/`LoadLibrary`) and every failure names itself, so
  `todo --compare --vk` prints an honest SKIP instead of a fabricated pass.
  Shaders live in `mol/vk/shaders/*.{vert,frag}` and are compiled to an embedded
  SPIR-V blob at build time (`tools/embed_spv.py`); nothing generated is
  committed.
- **Two Vulkan paths, chosen by what the device advertises, not by the platform**
  (`mol/vk/vk_path`). *classic* is B11's recorder: `vkCreateRenderPass` +
  `VkFramebuffer` + `vkQueueSubmit`, 1.0-era and therefore the only one the
  Vulkan 1.2 device behind WSL interop (dzn) can run. *dynamic* is the modern
  one: no render pass and no framebuffer at all — `vkCmdBeginRendering` /
  `vkCmdEndRendering` with `VkRenderingAttachmentInfo` (the clear is the
  attachment's `loadOp`), the pipeline carries a `VkPipelineRenderingCreateInfo`
  with the colour format instead of a `renderPass`, the layout transitions are
  explicit `vkCmdPipelineBarrier2` calls (`UNDEFINED`→`ATTACHMENT_OPTIMAL`
  before recording, `ATTACHMENT_OPTIMAL`→`TRANSFER_SRC_OPTIMAL` after it —
  dynamic rendering has no implicit transitions), the readback is submitted with
  `vkQueueSubmit2`, and the glyph atlas is bound with push descriptors
  (`VK_KHR_push_descriptor`, or the 1.4 core feature) when the device has them,
  otherwise with an ordinary descriptor set. Viewport and scissor are dynamic
  state (`VK_DYNAMIC_STATE_VIEWPORT/SCISSOR`) on both paths, so damage stays a
  per-group `vkCmdSetScissor`. The path decision is `route::choose()`: `auto`
  picks *dynamic* when the device has core 1.3 `dynamicRendering` +
  `synchronization2`, or 1.2 with `VK_KHR_dynamic_rendering` +
  `VK_KHR_synchronization2`; *classic* otherwise. `CX_VK_PATH=classic|dynamic|
  auto` forces the choice per process for the gate, and a forced path the device
  cannot run is an honest SKIP naming the reason, never a silent fallback. The
  device is created once with the union of what both paths need (only features
  the device actually reports), so one process can record either path — which is
  what makes an identity test possible. **The two paths must read back
  byte-identical pixels for the same scene**: `MolVk::VkClassicAndDynamic-
  ProduceTheSameBytes` asserts it in-process, and `todo --vk-identity` plus the
  `--vk-dump=` + `cmp` pair in `dev/accept.sh` assert it from the gate. A
  difference is a bug, not a tolerance. The comparison line ends with
  `vk_path=classic|dynamic vk_api=1.4.359
  vk_features=dynamicRendering,sync2[,pushDescriptors]` (or
  `renderPass,framebuffer` for the classic path), appended after the pre-B27
  fields so every existing parser keeps reading the same prefix.
- `GlSurface` is what a host lends the GL renderer: `makeCurrent` (`begin()`
  through the seam), `width/height`, `framebuffer()` (0 = window),
  `present(Rect)`, `swap()`. Implementations: EGL surfaceless + FBO (tests),
  SDL3 window, Win32 windowed WGL.
- **Windowed GL capture: read the back buffer before the swap.** A surface with
  `framebuffer() == 0` draws into the window's default framebuffer. The capture
  calls `glReadPixels` while those pixels are still the *back* buffer and swaps
  only afterwards (`Win32Host::readGlPixels` + `glSurface()->swap()`,
  `Sdl3GlSurface::readPixels` in `--live-idle`); `SwapBuffers` presents and may
  leave the old contents undefined, so a post-swap read is a blank frame. The
  gate line carries `capture=backbuffer` and the swap counter (`swaps=<n>`,
  counted after the read), which is what makes the order visible instead of
  assumed. The window stays **hidden** for the whole Win32 shot: no compositor,
  DWM repaint or activation can then touch the pixels, and `dev/win.sh` runs the
  same command twice and requires two byte-identical BMPs (measured: hidden and
  shown-non-activating runs are byte-identical too — 1250×875, 950 650 non-blank
  pixels). The CPU/GDI shot is the exception: GDI has no back buffer, so that
  path calls `showNoActivate()` and reads the retained DIB (§10).
- **Damage** (`mol/paint/damage.h`): up to 8 disjoint rects, touching or
  overlapping rects unite. A rect that does not fit merges the stored pair whose
  bounding union adds the least area and bumps `overflow()`, so a deep edit storm
  stays local instead of collapsing into `bounds()`; every added rect remains
  covered. `ViewRoot` records damage on `invalidate()` and reports
  `drawnNodes()`/`skippedNodes()`; `rasterize(..., Damage)` and
  `Host::present(Canvas, Damage)` touch only damaged pixels; the GL path sets
  scissor per damage rect.
- Renderer identities in every log line: `cpu`, `sdl+gl`, `win32+gl` — so gate
  output is greppable.

## 10. Hosts

`Host` is window + events + `wait(deadline)` + `present(Canvas[, Damage])` + size
+ `dpiScale()` + GL hooks (`enableGl`, `glSurface`, `glReady`, `readGlPixels`,
`glSwapCount`). `wait` must block, never spin, and never request a frame.

| Host | Notes |
| --- | --- |
| `HeadlessHost` | scriptable events, in-memory presents, counters; drives every UI test without a display |
| `SDL3Host` | SDL3 window + `Sdl3GlSurface`; `SDL_VIDEODRIVER=offscreen` for headless GL; `HostConfig::gl` creates an `SDL_WINDOW_OPENGL` window (a real display refuses a GL context on a plain window); `pixelSize`/`videoDriver`/`readGlPixels`/`glSwapCount` for the live gate; compiles out under `__has_include`; installs the SDL clipboard backend; native builds only — on Windows it is the inert stub (see the UIA rule below) |
| `Win32Host` | `WM_SIZE`/`WM_DPICHANGED`/`WM_PAINT`/`WM_IME_*`, DPI from `GetDpiForWindow`, idle via `MsgWaitForMultipleObjectsEx`, DIB `BitBlt` present, WGL 3.3 core, GDI `captureClientArea`/`writeBmp`, UIA provider hooks (the only Windows host that answers `WM_GETOBJECT`), `CF_UNICODETEXT` clipboard backend |
| `EmbedHost` | platform-free: caller canvas, thread-safe event queue (queued text is copied per slot), composition helpers for toolkit IME bridges, damage present; the shape Qt/GTK adapters sit on |
| `Qt6Embed` | `QWidget` without `Q_OBJECT`/signals; `QImage::Format_RGBA8888` matches `Canvas`, so present is a copy; `QInputMethodEvent` → `Composition*` (Cursor attribute → `textCaret`, a QString index converted to bytes), `inputMethodQuery` from `setImeState()` |
| `Qt5Embed` | same shape as `Qt6Embed` for Qt 5.15: `QWidget` without `Q_OBJECT`/signals, `QImage::Format_RGBA8888` (byte-ordered, **not** premultiplied) present by copy, `QMouseEvent::localPos()`/`QWheelEvent::position()`/`QFlags` differences hidden in `qt5.cpp`; `QInputMethodEvent` → `Composition*` and `inputMethodQuery` from `setImeState()`; compiled and linked only into `.build/tst/test-qt5` |
| `Gtk4Embed` | `GtkDrawingArea` + five event controllers + one `GtkIMContext` (preedit/commit → `Composition*`, a character cursor converted to bytes, keys filtered through it); cairo `ARGB32` needs a premultiply + channel swap per damaged pixel |

Rule for embedding and a11y: a provider thread **queues**, the app loop
validates and **applies**. Nothing touches the live tree from a foreign thread.
The IME bridges obey the same rule: a toolkit thread queues preedit/commit bytes,
the `String` changes only when the app loop polls and routes them, and one
committed composition costs one frame.

**Rule — the UIA provider is Win32-host-only on Windows (B3).** SDL3 is not
part of the Windows target: `build.py` consults pkg-config only for the native
build, the nix mingw-clang 23 sysroot has no `<SDL3/SDL.h>` (probed directly:
the cross compiler reports the header missing; `pkg-config` finds the *native*
SDL3, which is a different ABI), and `dev/win.sh` links no SDL3 — so
`mol/host/sdl3.cpp` compiles to its inert stub and there is no SDL3 window to
wrap. `test.exe` asserts that (`HostSDL3::WindowsBuildHasNoSdl3Window`) and
`dev/win.sh` fails unless the printed line stays
`sdl3: windows compiled=0 uia=win32-only`, so a Windows build cannot silently
gain an SDL3 window that answers neither `WM_GETOBJECT` nor this rule.

If SDL3 ever ships in the Windows target, `SDL_SetWindowsMessageHook` is **not**
the answer: it runs before `TranslateMessage()` in SDL's own pump, while UIA
*sends* `WM_GETOBJECT` straight to the window procedure, so the hook never sees
it and cannot supply the `LRESULT`. SDL3 does not let the app own the wndproc;
the host must subclass it (`SetWindowLongPtrW(hwnd, GWLP_WNDPROC, …)`, keeping
and forwarding to the saved SDL proc) and answer `WM_GETOBJECT` there with
`UiaReturnRawElementProvider` around the same `Win32UiaProvider`, wrapping the
HWND from `SDL_PROP_WINDOW_WIN32_HWND_POINTER`. `WM_GETOBJECT` handling itself
is already factored into `win32UiaHandleGetObject`, so the subclass path and
`Win32Host` share it.

## 11. Tree language and codegen

```tree
$TodoView $TodoBase
    title @ \Todos
    <= Input $cx_string
        hint @ \What needs doing?
        submit? => add
    <= Items $todo_list
        rows? <=> Rows
```

- `$cx_*` maps to `cx::*`, other `$snake_case` to `UpperCamelCase`; `<= Name $Base`
  creates a child through the root's pool; indentation is nesting.
- `name? <=> Peer` binds `CX_PROP_MEM` to the owner's mem of the same name;
  type mismatch = generated C++ does not compile. `name? => peer` binds a
  `CX_PROP_ACTION` to a generated `virtual void peer()`.
- `@ \Text` → `.build/gen/loc.h` (`cx::tr`, sorted key table) + `loc.json`;
  `loc/<locale>.json` adds locales, and a catalog key no tree uses fails
  generation with `line:col`.
- Generation is one `gen` target in `build.py` (`python3 tools/molc/molc.py gen`),
  `.build/gen` is on the include path, and regenerating the same tree is
  byte-identical. No generator output is committed.
- Property macros require a `virtual void propChanged()` hook (a `View` maps it
  to `invalidate()`); setters are no-ops on equal values.

## 12. Accessibility

```
View tree ──dumpA11yTree──────────► deterministic text mirror (todo --a11y)
          └─buildA11ySnapshot─────► fixed-capacity snapshot (512 nodes,
                                    511 links, 16 KiB names, parent/child
                                    links, window-space bounds)
                     │
      diffA11ySnapshots(before, after) ──► A11yEventList (256, overflow flagged)
                     │
        ┌────────────┴─────────────┐
  AtspiProvider               Win32UiaProvider
  org.a11y.atspi.*            IRawElementProvider* + IInvoke/IValue
  libdbus, AC bus             COM, WM_GETOBJECT
```

- Channels: `a11yName` (stable: button label, page title, label, hint),
  `a11yValue` (mutable: an entry's text), `a11yEnabled`, `a11yIgnored`,
  `a11ySetValue`.
- Both providers publish a snapshot, diff it and emit events after swapping, so a
  client resolving an event path sees the new tree. The first publish is a
  baseline and emits nothing.
- `a11yIgnored()` keeps a subtree out of the mirror. A virtualized list parks its
  spare row slots outside the viewport (outside the clip, not hit-testable, not
  bound to a model row); those are not rendered objects, so `ListRow` ignores a
  `noRow` slot and a deleted row leaves the accessible tree (and the AT-SPI
  cache) instead of lingering with its last text. The dump and the snapshot use
  the same rule.
- **AT-SPI cache.** `publish()` builds the `org.a11y.atspi.Cache` item list from
  the same snapshot, on the app thread and in the same pass
  (`mol/a11y/atspi_cache`): item 0 is the synthetic application root, item i+1 is
  snapshot node i. `Cache.GetItems` then serializes that fixed list under the
  snapshot mutex — no tree walk, no snapshot rebuild, no allocation — and
  `Cache.AddAccessible`/`RemoveAccessible` are emitted after the swap, from
  `diffAtspiCaches`. Paths are pre-order indices, so an insertion/removal shifts
  every later path: the diff compares object identity per path and, for a path
  whose occupant changed, emits a remove followed by an add, which is what a
  path-keyed cache needs. The first publish is the baseline, like the events.
- **Granular accessible edits.** `EditableText.InsertText(offset, text, length)`,
  `EditableText.DeleteText(start, end)`, `Text.SetCaretOffset` and the five
  selection methods answer true now: the provider validates the view, converts
  AT-SPI character offsets (code points) to UTF-8 byte offsets at the queue
  boundary and queues one typed `A11yTextEdit`; the app loop applies it through
  `View::a11y*` and publishes. Edits clamp to editing clusters (insert and caret
  round down, delete/selection grow to whole clusters), refuse when the node is
  disabled — B21's single `a11yEnabled()` source — and cost one frame.
  `TextChanged` carries the minimal changed span (common prefix/suffix, the
  atk-adaptor `(start, length)` shape) plus the edited text, and `TextCaretMoved`
  and `TextSelectionChanged` are new event kinds; the snapshot carries `caret`,
  `selectionStart` and `selectionEnd` in bytes, which the cache items read too.
- Registration (AT-SPI): `org.a11y.Bus.GetAddress`, private connection,
  `Socket.Embed` against the registry root; registryd calls back into the new
  object before the reply, so the embed wait loop keeps dispatching.
- **UIA text.** The text field implements `ITextProvider`/`ITextRangeProvider`:
  `DocumentRange`, `GetSelection` (the caret is an empty range), `GetText`,
  `GetBoundingRectangles`, `CompareEndpoints`, `Move`/`MoveEndpointByUnit`
  (`Character`, `Document`), `ExpandToEnclosingUnit`, and selection writes that
  queue through `Win32Host::takeUiaSelection`. UIA has no InsertText/DeleteText
  (only `IValueProvider.SetValue`), so granular edits stay AT-SPI-only, and it has
  no caret event, so `TextCaretMoved` maps onto
  `UIA_Text_TextSelectionChangedEventId` — a client cannot tell caret from
  selection.
- The snapshot is taken on the app thread; provider calls never walk the live
  tree. Bounds are already scroll-translated, exactly like `paintTree`.
- Cross-process verification is a gate of its own (`./dev/uia.sh`):
  `todo --uia-provider` publishes the tree and waits, `app/uia_client` is a
  separate `.exe` (Windows SDK only, no cxmol code) that finds the window by
  pid, walks the automation tree, subscribes to focus/Name/Value/Enabled/
  Structure/Text events and writes the edit value through `IValueProvider`. The
  gate fails unless both pids differ and every channel fired, so an in-process
  shortcut cannot look green. The same split exists on Linux as
  `todo --atspi` + `dev/atspi.sh`.
- UIA text events (B22): `TextInserted`/`TextDeleted` from the snapshot diff
  become `UIA_Text_TextChangedEventId`, which has no dedicated handler
  interface, so the provider raises it with `UiaRaiseAutomationEvent` and a
  client must subscribe with `AddAutomationEventHandler`. Both clients do:
  `test.exe` asserts the delta after the `IValueProvider::SetValue` write and
  reaches `text=2` in-process, `app/uia_client` requires `text≥1`
  out-of-process (UIA coalesces the pair there, so the count is not fixed).
- Structure events (B22, measured): the provider passes a **null** runtime id
  to `UiaRaiseStructureChangedEvent` because every non-empty form drops the
  event (B19), but that is a provider-side constraint, not what the client sees:
  UIA hands the dedicated in-process handler its own empty `SAFEARRAY`
  (`structure_rid_len=0`), and an out-of-process client only gets the generic
  `UIA_StructureChangedEventId` route. The gate line records the length so a
  shape change is visible; both the dedicated and generic raises stay, and the
  in-process test asserts the event plus `StructureChangeType_ChildAdded`.

## 13. Build and gates

`build.py` discovers everything: `mol/*/*.cpp` → `libmol.a`, every `*_ut.cpp` →
`tst/test`, every `app/*/main.cpp` → a binary, plus the `gen` target (`.view.tree`
→ headers) and the `font` target (committed TTF → `.build/gen/DejaVuSans_ttf.cpp`,
compiled into libmol), and a root symlink for each artifact. No source lists by
hand, and no generator output is committed. `dev/build.sh` resolves stdwin's
`libstd.a` (`$CX_STDWIN_LIB`, a local `.build*`, the main worktree, or by building
stdwin) and fails on the first red test.

| Gate | Command | Proves |
| --- | --- | --- |
| native | `JOBS=8 ./dev/build.sh` | build + full suite, **565** tests, 0 ERR, plus `.build/tst/test-qt5` with the **21** Qt5 adapter tests when pkg-config finds Qt5Widgets (otherwise an honest SKIP line) |
| acceptance | `./dev/accept.sh` | M0/M1 gates; suite 3× byte-identical; the embedded font blob and SPIR-V generators produce the same source twice; `counter --headless`; `todo --headless`, `--bench` (1440p CPU), `--text=pango --bench`, `--compare`, `--compare --scale=1.25|1.5|2.0`, `--text=pango --compare --script-scene [--scale]`, `--compare --vk` (and `--scale=1.5`) — same tolerances, honest SKIP line when no ICD is visible in-process, plus `CX_VK_PATH=classic|dynamic --compare --vk --vk-dump=` compared with `cmp` and `--vk-identity` (classic and modern readbacks byte-identical) whenever the device selects the modern path, `--bench4k` (with the budget lines), `--gl-idle`; `dev/shot.sh --selftest`; AT-SPI line |
| windows | `JOBS=8 ./dev/win.sh` | nix mingw-clang 23 cross build with the platform-independent nixpkgs Vulkan headers, `test.exe` **514** tests run natively in WSL (the `mol/vk` suite included: the backend opens `vulkan-1.dll` at run time and runs on the vendor ICD, or reports SKIP), dwrite, `--compare`, `--compare --vk` plus `--vk-identity` (the classic and the modern readback must be byte-identical on the Windows driver too), `--bench4k`, `--win32-idle`/`--win32-shot` for stub, DirectWrite and GL; fails unless `sdl3: windows compiled=0 uia=win32-only` is still the honest B3 line |
| dzn | `./dev/accept.sh` (in-process step) | Mesa's Vulkan-over-D3D12 device, the only real **Vulkan 1.2** driver here: ICD at `/usr/local/share/vulkan/icd.d/dzn_icd.x86_64.json` (outside the loader's default search path) and `/dev/dxg` visible only through `wsl.exe`. Auto picks `vk_path=dynamic` (dzn advertises `VK_KHR_dynamic_rendering` + `VK_KHR_synchronization2` on 1.2), `CX_VK_PATH=classic` records the render pass path, and `--vk-identity` must report `diff=0`; honest SKIP when the ICD or `/dev/dxg` is absent |
| shot | `./todo --shot=<path>` | the portable screenshot: the same todo scene painted by the CPU rasterizer through the platform's text backend into a 1000x700 BMP (with `--scale` at a display density). No window, no display, no GPU, so Linux and Windows produce directly comparable images; `accept.sh` requires two runs to be byte-identical |
| visual | `./dev/shot.sh <bmp> [x,y,w,h ...]` | the human visual check (B17): BMP → PNG plus one PNG per crop under `.tmp/`, with python3 `zlib`/`struct` only (no ImageMagick CLI, no netpbm, no PIL/ffmpeg — none of them is a project requirement); one `shot:` line per image with `pixels`, `differing`, `nonblank_share` and `colors`. Exits non-zero on a missing, unreadable, truncated, empty or flat BMP, and `--selftest` (run by `accept.sh`) asserts exactly those failures |
| live | `./dev/live.sh` | one interactive session per platform on a real display: a visible Wayland SDL3 window through `GlRenderer` (frames, swaps, non-blank GL back buffer, BMP→PNG under `.tmp/`) plus idle CPU sampled from `/proc/<pid>/stat` (1 s settle, then 3 s; 0.00 % on WSLg/llvmpipe), and Win32+GL through WSL interop in the Console session (`--win32-idle --gl` counters, back-buffer `--win32-shot --gl` BMP→PNG); honestly SKIPs without a Wayland socket or interop |
| a11y | `./dev/atspi.sh` | private `dbus-run-session`, real registryd, libatspi client and event listener, plus a raw libdbus `Cache.GetItems`/`AddAccessible`/`RemoveAccessible` probe before/after a todo row add and delete |
| uia-xproc | `./dev/uia.sh` | two Windows processes: `todo --uia-provider` (pid/HWND printed) and the external `uia_client.exe`; the client walks the tree (10 nodes) and must receive focus/name/value/enabled/structure/text events, with `provider_pid != client_pid` and a value write the provider applied |
| codegen | `bash tools/molc/selftest.sh` | determinism, unknown property = compile error, `line:col` on malformed trees, locale catalogs |
| matrix | `./dev/matrix.sh` | the build/accept/win/atspi/codegen gates in one run: one log per step, extracted numbers and a PASS/FAIL verdict in `.tmp/matrix-<timestamp>/report.md`; `--quick` = native + acceptance + codegen, `--no-win`/`--no-atspi`/`--jobs N`/`--prune` (runs are kept by default); warns when the 1-minute load is above nproc/2. The live gate stays separate: it needs a real display and a quiet CPU sample. |
| embed IME | `./.build/tst/test EmbedIme` and `./.build/tst/test-qt5 EmbedIme` | Qt6/Qt5 `QInputMethodEvent` and the GTK IM bridge → `Composition*` → focused `String` (preview, preedit cursor, commit, cancel), exactly **1** frame per commit, `inputMethodQuery` from the published caret; the wheel/mouse/key fields B25 left ungated run in `HostQt6`/`HostQt5` |

Budgets live in one place — `mol/gl/budget.h` (`p95Budget60fpsUs`,
`p95BudgetSoftwareGlUs`, `p95BudgetUs(renderer, vendor)`). `todo --bench4k`
prints one `budget: renderer=<...> p95_limit_us=<...>` line per renderer, and
`dev/accept.sh` asserts each result against the limit the app reported, so the
shell has no hard-coded 16 600 and no llvmpipe special case.

| Gate | p95 limit | Chosen by |
| --- | --- | --- |
| CPU scroll, 1440p | 4 500 µs | fixed (`TodoBenchConfig::budgetUs`) |
| 4K, CPU rasterizer | 16 600 µs | fixed (`p95Budget60fpsUs`, 60 fps) |
| 4K, hardware GL | 16 600 µs | `GL_RENDERER`/`GL_VENDOR` names no software rasterizer |
| 4K, software GL | 25 000 µs | `GL_RENDERER`/`GL_VENDOR` contains `llvmpipe`, `softpipe` or `software` (ASCII case-insensitive) |
| CPU vs GL pixels | `mean_abs_diff ≤ 4/255`, `diff_fraction(>32) ≤ 3 %` | at unit scale and at `--compare --scale=1.25/1.5/2.0` |
| CPU vs Vulkan pixels | the same tolerance | the comparison body is shared: at 800×600 on lavapipe `mean_abs_diff=0.717`, `diff_fraction=0.0200` (GL: 0.723 / 0.0200), and `0.620 / 0.0187` at scale 1.5 (GL: 0.552 / 0.0167); the classic and the modern path agree with each other byte for byte (`diff=0`) |

The limit follows the renderer that actually answered, not the platform: the same
`todo --bench4k` picks 25 000 µs under llvmpipe on WSLg and under a software
Windows driver, and 16 600 µs on a real GPU. Only those three tokens count — a
driver that falls back to the CPU without naming it (e.g. "Microsoft Basic
Render Driver") is honestly gated at 16 600 µs. `mol/gl/budget_ut.cpp` covers
both branches of the selection.

The visual recipe itself is the release checklist in [README](../README.md)
("Release checklist"): BMP from `dev/live.sh` or `todo --win32-shot`, PNG plus
crops from `dev/shot.sh` under `.tmp/`, then a human look. The script proves
"not a flat frame"; only the eye checks the layout.

## 14. Invariants and how they are enforced

1. **No golden files.** Expectations are inline; images and fixture directories
   are banned, not even temporarily.
2. **Display-list determinism.** The same scene painted twice produces
   byte-identical `DrawList::toText()`; the suite is run 3× and diffed.
3. **Idle is zero.** After the last present, an idle wait runs 0 frames and 0
   actions; pytest-style counters, not a profiler.
4. **≤ 2 frames per interaction.** Every scripted click/key is counted;
   `click_frames=1..1` is the steady state.
5. **No per-frame allocation.** Pool allocation delta is 0 and the `DrawList`
   command count/capacity do not change across a click frame.
6. **Virtualization.** 10k rows create visible+2 row views, content height is
   exact, scrolling allocates nothing.
7. **Cross-renderer agreement.** Identical display lists everywhere, pixel
   comparison only at AA edges.
8. **Nothing is claimed without a gate run by someone else.** A green track
   report is re-run before merge; a wave-5 a11y bug (focus event missing because
   the test did not republish) existed behind a "green" report.

## 15. Traps that cost real time

Environment facts and failure modes worth knowing before touching this code:

- **Toolchains do not mix.** The native build is apt `clang-22` + apt SDL3; nix
  glibc with apt SDL3 segfaults at runtime (dlopen/dbus). The Windows cross build
  is nix mingw-clang 23 end to end and must link `-static` (otherwise
  `libc++.dll` is missing at launch).
- **Windows sees a different filesystem.** A `.exe` started from WSL only
  receives variables named in `WSLENV`, and every path it gets must be a Windows
  path. The worktree is reachable as `\\wsl.localhost\<distro>\…` (both that and
  `\\wsl$\` work; `wslpath -w` picks the right server) and a native process can
  read it through `CreateFileW`, which is what the staged DirectWrite font and
  the UIA gate rely on. `/mnt/c` may be read-only under the file sandbox, so
  `dev/win.sh` stages inside `.tmp/win-stage` and only reads `/mnt/c`; the BMP
  outputs stay in `%TEMP%` because the `.exe` writes them and the shell only
  reads them back. `cmd.exe` started from a UNC working directory prints a
  banner and falls back to `C:\Windows`, so every interop call goes through
  `win_cmd`, which runs from `C:\`.
- **DirectWrite's own font loader rejects the WSL UNC path**
  (`DWRITE_E_FILENOTFOUND`, `0x88985003`) although `CreateFileW` reads it, hence
  the custom `IDWriteFontFileLoader` over bytes the backend reads itself.
  `CreateFontFileReference` + `files_number = 0` fails `E_INVALIDARG`; pass 1.
  A `IDWriteTextLayout` silently substitutes a system font when the family does
  not resolve — validate `GetFontCollection(0)` or the line metrics are wrong.
  `DWRITE_TEXTURE_ALIASED_1x1` is one byte per pixel, and the texture type must
  match the analysis mode (a mismatch returns `S_OK` with an empty `RECT`).
- **`dbus_connection_flush()` on the app thread can block for seconds** with a
  same-process client: queue signals with `send()` and let the dispatcher write.
  Never emit an AT-SPI event while holding the snapshot mutex.
- **AT-SPI Cache shape is its own contract:** `GetItems` returns
  `a((so)(so)(so)iiassusau)` (ref, application, parent, index in parent, child
  count, interfaces, name, role, description, states) and `AddAccessible` carries
  the same struct; the old 2015-era form Qt still emits is
  `a((so)(so)(so)a(so)assusau)` (child refs instead of the two ints), and
  libatspi parses either. `AddAccessible`'s signature must be the struct itself,
  `RemoveAccessible`'s must be exactly `(so)` — wrapping the reference in another
  struct yields `((so))`, which libatspi rejects with "unknown signature" (and a
  remove that never lands). Also: `GetItems` alone does not make libatspi *use*
  the cache — it serves cached fields only while its own main loop runs or after
  `atspi_accessible_set_cache_mask()` (the API the gate uses); otherwise it keeps
  making per-property calls. The cached root's parent is the registry socket ref,
  not a null reference (the null ref confuses Orca; atk-adaptor and GTK4 send the
  socket ref too).
- **AT-SPI wire shape is unforgiving:** `GetState` returns exactly two `u32`
  words (one word → empty state set in libatspi); `GetExtents` is a `(iiii)`
  struct; `open_container` wants a NULL contained signature for structs and dict
  entries; event signals are `siiv(so)` with lowercase details
  (`focused`, `accessible-name`, `insert`, `add`) and members named
  `PropertyChange`, not `PropertyChanged`.
- **UIA:** answer `IID_IRawElementProviderFragmentRoot` and return
  `UiaHostProviderFromHwnd` from `get_HostRawElementProvider` or UIA quietly
  serves the default HWND provider; expose patterns via `GetPatternProvider`
  **and** `QueryInterface`; implement `IRawElementProviderAdviseEvents` (UIA
  calls `AdviseEventAdded` for every subscription of an out-of-process client);
  raise events outside the snapshot lock; `SetFocus` calls arrive asynchronously,
  so the focus slot is latest-wins. `UiaRaiseStructureChangedEvent` accepts only
  a **null** runtime id from this provider: with the child's or the parent's
  runtime id the dedicated structure-changed handler is never called, in-process
  or out-of-process. That handler is also never called for an out-of-process
  client at all (checked with `Subtree`, `Children` and a desktop-root
  subscription), so the provider additionally raises `UIA_StructureChangedEventId`
  through `UiaRaiseAutomationEvent`, which the external client subscribes to with
  `AddAutomationEventHandler`; `test.exe` keeps asserting the dedicated path.
  The null is the *provider's* argument: the in-process handler still receives
  UIA's own empty `SAFEARRAY` (length 0), so do not assert a null pointer there
  (measured; `structure_rid_len` in the gate line). Text changes take the same
  generic route — `UIA_Text_TextChangedEventId` has no dedicated handler, so
  subscribing to it is mandatory; no subscription means no counter and a silent
  "pass" of everything else (B22).
- **An in-process UIA client proves nothing about events.** UIA delivers to a
  same-process handler without the subtree/scope matching an out-of-process
  client goes through, which is how a "green" event test can coexist with a
  provider that never delivers a name or structure event to a real client.
  `dev/uia.sh` is the gate for that, and it ignores events whose sender pid is
  not the provider (the focus handler is desktop-wide: a human moving the mouse
  during a run is otherwise a false positive).
- **Qt5 and Qt6 cannot share a process.** They export the same C++ symbol names
  (differing only in ELF symbol versions, `Qt_5` vs `Qt_6`) and install the same
  `<QtCore/...>` header names, so one binary with both binds half the undefined
  references to the wrong ABI — a probe linking a Qt5 `QString` and a Qt6
  `QString` segfaults in `QString::arg` (Qt6 inline called into libQt5Core).
  `mol/host/qt5` and its `_ut` are therefore the only sources of the separate
  `.build/tst/test-qt5` program, built with Qt5 flags only and run by
  `dev/build.sh` after the main suite; the main suite compiles `qt5_ut.cpp`
  against the stubs (map tests + the honest skip line). Qt5's `QFlags` has no
  `toInt()` (Qt6 added it) and `QMouseEvent` spells the local position
  `localPos()`; `QImage::Format_RGBA8888` is already the non-premultiplied
  Canvas layout in both.
- **GTK4** has no offscreen backend and no public `GdkEvent` constructors, so the
  adapters expose `dispatch*` entry points and `paintToCairo` for testing;
  `CAIRO_FORMAT_ARGB32` is premultiplied BGRA, not RGBA. Qt allows one
  `QApplication` per process.
- **SDL3 reports one keystroke twice**: `SDL_EVENT_KEY_DOWN` (which maps to a
  logical `Key` and types) and `SDL_EVENT_TEXT_INPUT` (which commits at the
  caret). `SDL3Host` drops the text event when it is exactly the single ASCII
  byte of the printable key it just delivered; composed/multi-byte input has no
  matching printable key and still commits.
- **Windows virtual keys overlap ASCII**: `VK_DELETE` is `0x2E` (`'.'`) and
  `VK_RIGHT` is `0x27` (`'\''`), so `Win32Host::keyFromVirtualKey` resolves the
  named keys first and only then falls back to the printable table.
  `QApplication` per process. A `GtkIMContext` needs a display too, so the IME
  bridge runs through `dispatchImePreedit`/`dispatchImeCommit` (the exact calls
  the `preedit-changed`/`commit` handlers make) and the `GtkIMContext` signal
  glue is compile-checked only; preedit attributes (underline segments) are not
  bridged because `cx::Event` carries plain UTF-8. On the Qt side
  `WA_InputMethodEnabled` + `ImEnabled` are what make Qt deliver
  `inputMethodEvent`, and `ImCursorPosition` is a `QString` (UTF-16) index while
  cx carries UTF-8 bytes (`qt6::utf16Position` converts); the preedit `Cursor`
  attribute is the same QString index (`qt6::utf8Offset` converts back). GTK
  counts its preedit cursor in *characters* — a third unit next to Qt's UTF-16
  and cx's bytes (`gtk4::utf8OffsetFromChars`). SDL3 and Win32 report no preedit
  cursor, so their preview caret stays at the end (`noTextCaret`). The
  `GdkEvent` field reads in the GTK controllers remain unexercised (B25).
- **`stl::Buffer::grow()` keeps `used()`, not `length()`** — raw storage must be
  bounded by `capacity()`, or presents silently do nothing.
- **`u8` is `char8_t`**: casts to `BYTE*`/`char*` are explicit.
- **The 1440p gate is load-sensitive.** Run `--bench` on an unloaded machine;
  under parallel builds p95 drifts to 4.6–5.0 ms against a 4.5 ms gate.
- **Vulkan on WSL:** the dozen driver only activates when the app is launched via
  `wsl.exe … \path\app.exe` from Windows, not directly from a Linux shell. The
  GPU is `/dev/dxg` (there is no `/dev/dri`), and `dzn` is present in
  `vulkaninfo` only for a process started through `wsl.exe`. In this image
  `/dev/dxg` does not even exist for a plain shell while `wsl.exe -e ls -l
  /dev/dxg` shows it — so a Linux binary *can* be gated on the real GPU:
  `wsl.exe -e sh -c 'cd <worktree> && VK_ICD_FILENAMES=<dzn.json>
  ./.build/tst/test'` runs the same binary in the same WSL instance with the
  device visible. What it does **not** do is make the GPU appear in-process for
  the ordinary shell.
- **dzn is installed outside the loader's default path, and 1.2 is not
  classic-only.** Mesa's Dozen ICD sits in
  `/usr/local/share/vulkan/icd.d/dzn_icd.x86_64.json`, so a probe that only lists
  `/usr/share/vulkan/icd.d` concludes "no Vulkan 1.2 device" and reports the
  fallback branch as untested; `/dev/dxg` is additionally hidden from a process
  launched by the harness and only appears through `wsl.exe`. On this image dzn
  reports `1.2.359` *and* advertises `VK_KHR_dynamic_rendering` +
  `VK_KHR_synchronization2`, so `auto` legitimately takes the modern path there,
  and only `CX_VK_PATH=classic` exercises the render pass recorder on 1.2.
  `dev/accept.sh` runs all three (auto, forced classic, `--vk-identity`) through
  `wsl.exe` and skips honestly when either piece is missing.
- **The mingw cross build has no Vulkan headers, and does not need to.** nixpkgs'
  `vulkan-headers` is platform independent, so `dev/win.sh` resolves it
  (`nix-build '<nixpkgs>' -A vulkan-headers --no-out-link`, or an inherited
  `CX_VK_INCLUDE`) and passes the include dir to `build.py`; nothing links
  `libvulkan` either way, the module opens `vulkan-1.dll` at run time. With the
  headers the Windows binary stops compiling `mol/vk` out and runs on the
  vendor's ICD: `todo.exe --compare --vk` reaches the Intel Iris Xe and measures
  `mean_abs_diff=0.427`, `diff_fraction=0.0041` — better than lavapipe's
  0.717/0.0200 on Linux. `dev/win.sh` asserts that comparison and treats a
  machine without an ICD as an honest SKIP.
- **The GPU does not reach OpenGL on WSL.** In a process launched through
  `wsl.exe`, `/dev/dxg` exists and Vulkan enumerates the real card
  (`Microsoft Direct3D12 (Intel(R) Iris(R) Xe Graphics)`,
  `DRIVER_ID_MESA_DOZEN`), but Mesa's GL stack on this image cannot use it:
  `MESA_LOADER_DRIVER_OVERRIDE=d3d12` and `zink` both fail with
  `MESA-EGL: egl: failed to create dri2 screen` (`DRI3 error: Could not get DRI3
  device` on X11), so `GL_RENDERER` stays `llvmpipe (LLVM 19.1.7, 256 bits)` on
  the surfaceless and on the Wayland platform alike. The Linux 4K GL gate
  therefore always runs on the software rasterizer and its 25 000 µs budget
  (§13); the hardware 16 600 µs branch is proven by `win32+gl` on the same GPU
  (`gl_renderer="Intel(R) Iris(R) Xe Graphics"`, B14) and by
  `mol/gl/budget_ut.cpp`, not by a Linux GL run.
- **`VK_ICD_FILENAMES` wants the JSON, not the `.so`.** Pointing it at
  `libvulkan_dzn.so` makes `vkCreateInstance` fail with
  `VK_ERROR_INCOMPATIBLE_DRIVER` (-9) and the loader prints the DXCore error —
  the same -9 as "no driver at all", so the line is easy to misread. A
  hand-written `{"ICD": {"api_version": …, "library_path": …}}` JSON works.
- **dzn is Vulkan 1.2, not 1.3.** Core `vkCmdBeginRendering` (dynamic rendering)
  therefore does not exist on the GPU WSL interop exposes, even though lavapipe
  reports 1.4 and the Windows Intel driver reports 1.4 — which is exactly why
  the path is chosen from `VkPhysicalDeviceProperties::apiVersion` and the
  feature bits, not from the platform or from "it works here". dzn keeps the
  classic render pass + framebuffer, which is 1.0-era and runs everywhere; that
  render pass also does the layout transition into `TRANSFER_SRC_OPTIMAL`, so
  its readback copy needs no barrier of its own (the modern path states the same
  transition explicitly).
- **Dynamic rendering has no implicit layout transitions.** A render pass does
  them (`initialLayout`/`finalLayout`, subpass dependencies); with
  `vkCmdBeginRendering` the image is wherever the last barrier left it. The
  modern path therefore records `vkCmdPipelineBarrier2` itself: `UNDEFINED`→
  `ATTACHMENT_OPTIMAL` before the pass (the attachment's `loadOp = CLEAR` does
  the clear) and `ATTACHMENT_OPTIMAL`→`TRANSFER_SRC_OPTIMAL` with a
  colour-write→transfer-read dependency after it. Forgetting the second one
  reads a stale image, forgetting the first renders into an undefined layout —
  both show up as a classic-vs-modern byte diff, which is why the gate compares
  bytes and not mean error.
- **A promoted Vulkan entry point resolves on a 1.4 loader even when the device
  is not allowed to call it.** `vkGetInstanceProcAddr(instance,
  "vkCmdPushDescriptorSetKHR")` returns a non-null trampoline on every 1.4
  loader; the trampoline jumps through the device dispatch slot, which is null
  unless `VK_KHR_push_descriptor` (or the 1.4 core `pushDescriptor` feature) is
  enabled — the crash is a jump to address 0, not a clean error. Resolve the
  spelling that matches what the device-create call actually enabled, and null
  the other one. The same trap exists for any promoted function.
- **`vkEnumerateDeviceExtensionProperties` answers `VK_INCOMPLETE`** when the
  device has more extensions than the caller's array. Treating only
  `VK_SUCCESS` as success makes every extension look absent (lavapipe reports
  185; a 64-entry window returns `VK_INCOMPLETE`). Accept it, and treat an
  extension outside the window as absent — the caller then falls back.
- **`VkPhysicalDeviceVulkan13Features` has to be in the device-create `pNext`
  chain**, with `dynamicRendering` and `synchronization2` set to `VK_TRUE`, or
  the core commands are invalid usage even though they resolve. Query it with
  `vkGetPhysicalDeviceFeatures2` first and enable only what it reports; a 1.2
  device takes `VkPhysicalDeviceDynamicRenderingFeaturesKHR` +
  `VkPhysicalDeviceSynchronization2FeaturesKHR` instead, and only when the two
  extensions are advertised (a feature struct whose extension is unsupported is
  invalid usage). The 1.4 struct must not be chained to a 1.3 device.
- **The instance's `apiVersion` bounds what the application may use.** Requesting
  1.1 at `vkCreateInstance` and then calling `vkCmdBeginRendering` is invalid
  even on a 1.4 device, so the instance now asks for the newest version both the
  loader and the headers know. The *device* stays what the ICD reports (dzn:
  1.2), and that is what the path decision reads.
- **A Vulkan SDK older than 1.3 compiles `mol/vk` out.** The modern path's
  structures are the only source of truth for their layout, so the module
  requires the 1.3 headers (`CX_VK_COMPILED_IN` checks `VK_VERSION_1_3`) and
  otherwise reports the same honest SKIP as a host with no headers at all —
  a hand-declared 1.3 copy would be the ABI bug this file exists to avoid.
- **lavapipe works in-process with no display.** `VK_ICD_FILENAMES=<lvp_icd.json>`
  (or the default ICD list) gives "llvmpipe (LLVM 19.1.7, 256 bits)" headless, so
  the Vulkan half of the gate is runnable everywhere; the default list also loads
  the dzn ICD, whose failure prints `MESA: error: Failed to create DXCore adapter
  factory` on stderr — harmless, but it shows up in the accept log.
- **`vulkaninfo` is not a probe here.** It blocks (it enumerates surfaces, and
  WSLg advertises `DISPLAY=:0` with no `/tmp/.X11-unix`). A ~40-line program that
  creates an instance and enumerates physical devices answers the question in
  under a second; that is what the `MolVk` tests' device report is for.
- **WSLg has no X11.** `DISPLAY=:0` is advertised without `/tmp/.X11-unix` and no
  Xwayland runs, so every X11 client (SDL's x11 driver, `xdpyinfo`, Vulkan X11
  surfaces) blocks in connect. Pin `SDL_VIDEODRIVER=wayland`,
  `XDG_RUNTIME_DIR=/mnt/wslg/runtime-dir` (the socket is
  `/mnt/wslg/runtime-dir/wayland-0`; the inherited `XDG_RUNTIME_DIR` points at
  `/run/user/<uid>`, where it is missing) and `WAYLAND_DISPLAY=wayland-0`. A real
  Windows window — DWM, UIA, a console session — comes from running the `.exe`
  through `wsl.exe` interop.
- **A real display is not the offscreen driver.** SDL refuses
  `SDL_GL_CreateContext` on a window created without `SDL_WINDOW_OPENGL`; the
  offscreen driver accepts it, so every headless GL gate stayed green while an
  interactive GL window could not exist. `HostConfig::gl` requests the flag at
  construction time (it cannot be added later).
- **Never link GTK4 (or Qt6) into app binaries.** SDL's Wayland backend loads
  `libdecor-gtk`, which dlopens GTK3 for client-side decorations; a process that
  already has GTK4 in `DT_NEEDED` deadlocks in GType registration before the
  first window is mapped (`cannot register existing type 'GtkWidget'`, then a
  futex). The toolkit libraries link into `test` only (`gtk4_ut`/`qt6_ut` need
  them); `build.py` keeps just their cflags global.
- **The app ignores `SIGTERM`** in its event loop, so `timeout` alone leaks it;
  use `timeout -s KILL`.
- **A visible window receives input.** WSLg forwards real pointer motion, so an
  idle sample can see `MouseMove` events and hover frames; `dev/live.sh` treats a
  quiet window as "zero frames" and the CPU verdict comes from `/proc/<pid>/stat`.
- **`--win32-shot` captures a stretched logical canvas.** The window-capture path
  arranges the scene before the window is shown, so the host's cached
  `pixelSize()` is still the logical size and `presentCpu` takes its 100% branch:
  measured, the 1250x875 capture is 99.1% identical to a nearest-neighbour
  upscale of the 1000x700 render. `--shot` is the artifact to compare platforms
  with (same scene, same 1000x700, real text backends), the window capture proves
  the window path paints and captures at all.
- **A logical canvas is stretched, not resampled.** `Win32Host::present` BitBlts
  when the canvas matches the client rect and `StretchBlt`s with `COLORONCOLOR`
  (nearest neighbour) otherwise. Measuring a live window showed
  `scale=1.25 logical=1000x700 pixels=1250x875`, so a CPU path that painted the
  logical size and let the host stretch turned every stroke into a 1.25 px block:
  the pixels were visible, and the cause was not antialiasing. `presentCpu` now
  scales the display list and rasterizes through `ScaledTextBackend` into a
  canvas of exactly `Host::pixelSize()` (the base `Host` defaults it to `size()`,
  `Win32Host`/`SDL3Host` override it), so present is a 1:1 BitBlt.
  `--win32-idle` prints `scale= logical= pixels= canvas=`, and `dev/win.sh` fails
  unless `canvas == pixels` whenever `scale != 1.00`.
- **DirectWrite grid fitting reads as chunky.** `DWRITE_RENDERING_MODE_NATURAL`
  with the default grid-fit mode snaps stems to the pixel grid; at UI sizes that
  looks blocky next to the FreeType/Pango ink of the other backends even though
  the mask is grayscale. The backend now asks for
  `DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC` with
  `DWRITE_GRID_FIT_MODE_DISABLED` and falls back to the hinted call when a face
  rejects it. The mingw 14 headers spell the enum
  `DEFAULT`/`DISABLED`/`ENABLED` — there is no `NONE` or `NO_GRID_FIT`.
- **Windows gate lines end in CRLF** when the cross-built `.exe` writes to a WSL
  pipe: strip `\r` before parsing `key=value` fields.
- **`clang-format` 19 in this image does not reproduce the repository
  formatting** (the config wants `BinPackLongBracedList`, which this version
  dropped), so a plain `clang-format -i` rewrites unrelated tables and split
  labels. Format only your own lines (`clang-format --lines`) or by hand.
- **Worktrees:** create with `dev/wt.sh` (submodules come from the local gitdir,
  offline) and read files inside the worktree, never in the main checkout.
  Never commit `AGENTS.md`; scratch lives in `.tmp/`.

## 16. Ownership: arenas, fibers, no exceptions

cxmol is written against stdwin's arena-first vocabulary. The rules below are
mechanical, not stylistic, and the suite enforces most of them.

**Pools own.** Every stateful object — host, surface, renderer, text backend,
scene builder, a11y provider, the app's own model — is created by the pool that
owns it (`pool->make<T>`, or `pool->allocate` plus placement new when the object
borrows the caller's stack storage). An interface in a header plus a
`create`-factory is the polymorphic form: `createHost`, `createTextBackend`,
`CoroExecutor::create`, `HttpRequest::create`. A concrete class that is not
chosen by platform takes `stl::ObjPool*` in its constructor and keeps a
`stl::ObjPool::Ref` when it may outlive the caller's frame.

**Destruction order stays with the platform.** Where a resource must die while
its context is alive (a GL surface before the context, a `QWidget` before the
`QApplication`, a GTK area before its parent, a FreeType face before the library),
the destructor calls `stl::destruct(impl_)` and the memory stays in the arena:
allocation is the pool's business, order is the platform's.

**No `new`/`delete`.** There is none in `mol/` or in the apps. What remains is
placement new into arena storage, which is how an arena is used. `mem`'s
quarantine list keeps its nodes in an arena of its own, because it holds the refs
that keep dead pools alive.

**No `std::` containers, no `shared_ptr`.** `stl::Vector`, `IntMap`,
`SymbolMap`, `ObjList` and intrusive lists instead; `ObjPool::Ref`
(`IntrusivePtr`) for shared lifetime.

**Text is a view.** `CX_PROP_TEXT` stores a `cx::StringView`; the widget owns no
bytes. Text built during a frame is interned into the tree's pool
(`ViewRoot::intern`), which also keeps the previous string readable while a label
compares itself against the new one. Text the widget itself edits (`TextArea`,
`String`) keeps inline storage, and a message that grows while it streams grows in
the arena (`ArenaText`), so a view taken earlier still reads the previous
contents instead of freed memory.

**Coroutines are stackful fibers.** `stl::CoroExecutor` runs `Runable`s on its own
threads; parking (`io()->sleep`, reactor `recv`, `parkWith`) suspends the fiber,
not the thread. `co_await` is never used: there are no coroutine frames, no
promise types, no state machines in callers. The UI thread ticks fibers with
`stl::MainExecutor::pollOnce` between frames, so a blocking-looking request keeps
the window painting.

**No exceptions.** Both trees compile with `-fno-exceptions`; failures are return
values, out-parameters or a status field, and a broken invariant is `STD_INSIST`
or `stl::panic`. Nothing is thrown, so nothing can escape a fiber or a `noexcept`
destructor.

**Two process-wide resources stay static, deliberately.** They cannot be owned by
any pool: the quarantine registry (`mol/mem/mem.cpp`) exists precisely to outlive
the pools it holds, and the Vulkan instance/device (`mol/vk/vk_api.cpp`) is one
per process so the classic-vs-modern gate records both paths on the same device.
Both carry a comment at the declaration; presentation state (theme, text backend,
clipboard) is owned by each `ViewRoot`'s context, and everything else is either
loop state or immutable constant data.
