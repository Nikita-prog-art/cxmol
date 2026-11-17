# M5c — RTL text (direction model, shaping, caret/editing)

Owner: RTL/bidi track (`wt-5d-rtl`). Base: master `224e3a4`. Scope:
`mol/text/pango/**`, additive additions to `mol/text/text.h` +
`mol/text/text.cpp`, `mol/bricks/string.*`, RTL tests, this document, and a
bounded extension of the M4c Pango shape-cache key. `mol/text/text.h`'s
existing types and the `TextBackend`/`Glyph` contract are unchanged.

The goal is real RTL support where the toolkit actually renders and edits text:
Pango paragraph/itemization direction, visual-order glyph runs with correct byte
mapping, cluster-aware caret/editing in `String`, paragraph alignment in the
editable brick, and deterministic invariants — without changing LTR output.

## 1. Direction model

`mol/text/text.h` gains an additive helper and enum:

```cpp
enum class TextDirection : u8 { Neutral, Ltr, Rtl };
TextDirection textDirection(stl::StringView text) noexcept;
```

This is the UAX#9 P2/P3 rule only: scan code points, skip neutral ones, and the
first strong character decides. `R`/`AL` scripts (Hebrew, Arabic in all its
blocks, Syriac, Thaana, NKo, Samaritan, Mandaic and the RTL historical blocks)
give `Rtl`; the LTR letter/ideograph blocks (Latin, Greek, Cyrillic, Armenian,
Georgian, Indic, Thai/Lao, CJK, Kana, Hangul, Ethiopic, …) give `Ltr`; digits,
punctuation, spaces, symbols/emoji, combining marks and empty text are neutral,
so they are skipped. `U+200E`/`U+200F` are explicit LTR/RTL strong marks.

* The scan is block based, not a full `Bidi_Class` table. Unknown scripts fall
  through to `Neutral` (skipped) rather than being claimed as LTR. Arabic-block
  punctuation is claimed as RTL because it shares the block. This is documented
  as an approximation; it decides a paragraph direction, not per-character
  bidi levels.
* `Neutral` means "no opinion": every consumer keeps the historical LTR default.
  That is what makes the change additive for existing LTR/neutral UI text.

Consumers:

| consumer | use |
| --- | --- |
| `PangoTextBackend::shape` | paragraph direction for `pango_context_set_base_dir` before itemization |
| `String::onKeyDown` | visual direction of Left/Right caret movement |
| `String::paint` | paragraph alignment (RTL value starts at the inner right edge) and caret side |

`HSL`, `LTR` and `RTL` script itemization per run remains Pango's job: the helper
only sets the paragraph level; Pango's bidi pass assigns the per-item levels.

## 2. Editing clusters

Caret and deletion work on *editing clusters*, not bytes and not bare code
points:

```cpp
u32 nextClusterBoundary(stl::StringView text, u32 offset) noexcept;
u32 prevClusterBoundary(stl::StringView text, u32 offset) noexcept;
```

A cluster is one decoded code point plus any following extending code points:
combining marks (Latin/Greek/Cyrillic/Hebrew/Arabic mark blocks), ZWJ/ZWNJ,
variation selectors and emoji modifiers. Malformed UTF-8 keeps the `mol/text`
policy: every bad byte is its own one-byte code point. Both functions are
monotone and clamped; `prevClusterBoundary` returns the last boundary at or
before `offset`, so a caller can never land on a UTF-8 continuation byte of a
well-formed sequence. Full UAX#29 grapheme segmentation (Indic conjuncts, emoji
ZWJ sequences, flags) is out of scope; the approximation is deterministic and
covers the RTL scripts the toolkit shapes.

`String` keeps a `caret_` byte offset that is always a cluster boundary:

* `setValue` puts the caret at the end of the new value; keys still insert
  ASCII at the caret, so the default caret-at-end behavior is unchanged.
* Left/Right move by cluster in **visual** order. In LTR text `Right` is the next
  logical cluster and `Left` the previous; in RTL text `Right` is the previous
  logical cluster and `Left` the next, because the text reads right to left.
  Neutral text edits left to right like before.
* Backspace removes the whole cluster before the caret (`[prev(caret), caret)`),
  so a 2-byte Hebrew/Arabic letter or a base + combining mark disappears as one
  unit and UTF-8 is never left half-deleted.
* Typing and IME composition commit insert at the caret. The composition commit
  is the host's paste-like path: arbitrary UTF-8 (including RTL) is inserted at
  the caret and the caret lands after it. At the capacity edge a partial
  trailing cluster is dropped instead of storing continuation bytes.
* There is no selection, clipboard, Home/End or Delete key; nothing else in the
  field changed.

## 3. Pango shaping

`shape()` now does three things the old LTR-only path did not:

1. **Paragraph direction.** `pango_context_set_base_dir` is set from
   `textDirection(text)` before `pango_itemize`, so an RTL line gets an RTL
   paragraph level and mixed text is split/levelled the way it reads.
2. **Visual item order.** `pango_itemize` returns items in logical order;
   `pango_reorder_items` (which takes ownership of the list) turns them into
   visual order using Pango's levels, and the backend then lays the items left to
   right with a growing pen. Within an RTL item `pango_shape` already emits
   glyphs in visual order, so the concatenation is a correct visual run for any
   mix of runs. Without the reorder only a single pure-RTL item happened to come
   out right.
3. **Cluster count.** `ShapedText::clusters` is now the whole-run glyph count,
   the same meaning as `StubTextBackend` and `SdlTtfBackend`. Previously it was
   the last item's `offset + length`, i.e. the byte length of the text, and after
   reordering the "last" item is often the leftmost LTR run, so that value was
   simply wrong. This is an internal consistency fix; `Glyph` and the
   `TextBackend` interface are untouched.

The `Glyph` contract still holds, and is now defined explicitly for RTL: glyphs
are stored in **visual** order (left to right, `x` non-decreasing), while
`byteOffset`/`cluster` remain **logical** byte offsets into the UTF-8 source
(the first byte of the glyph's cluster) and `codepoint` is the decoded source
code point at that cluster. For a pure RTL run the last logical cluster
therefore maps to the leftmost `x`. `advance` is the shaped pen advance, so
`width == sum(advance)` and `measure() == shape().width` (`measure` is literally
`shape()` without a glyph buffer). Shaping is exactly repeatable: a cache hit
copies the same structs byte for byte.

## 4. Layout and wrapping

* `String` is the only brick with an editable, direction-relevant text position:
  an RTL value is right-aligned inside the field (starts at the inner right
  edge), an LTR/neutral value at the left edge exactly as before. The caret is at
  `origin + width(prefix)` for LTR and `origin + width(run) - width(prefix)` for
  RTL; while composing, the preview replaces the value and the caret sits at its
  reading end.
* `Label`, `Button` and `Page` paint their text from the left edge of their box.
  They have no alignment property in M1/M3, so aligning their text to an RTL
  paragraph direction is deliberately **out of scope** for this track (it would
  need a new property in bricks this track does not own). Their content is not
  reordered by anything added here.
* Line breaking is unchanged and direction-independent: `TextBackend::breakLines`
  is still the greedy ASCII-space algorithm with code-point split boundaries for
  an over-long word. RTL text wraps on the same ASCII spaces (Arabic/Hebrew
  spaces are ASCII spaces) and a span boundary never lands inside a UTF-8
  sequence; the test `BreakLinesKeepsRtlCodePointsWhole` pins the spans. Full
  UAX#14 line breaking and cluster-aware word splitting (keeping a combining
  mark with its base when a line splits) are out of scope.

## 5. Cache key extension (bonus)

`mol/text/pango`'s per-instance shape cache kept its fixed, preallocated shape
but the key grew from 128 to 512 bytes so a long RTL/CJK line stays cached:

| constant | M4c | M5c |
| --- | ---: | ---: |
| `shapeCacheCapacity` | 128 | 64 |
| `shapeKeyBytes` | 128 | 512 |
| `shapeGlyphSlots` | 128 | 512 |
| fixed footprint (`CacheStats::bytes`) | 350 464 B | 691 456 B |

The entry count was halved to keep the fixed footprint bounded (≈675 KiB, +333
KiB); it still holds the benchmark's live set (≈31 visible rows plus chrome) and
the cache is per instance, LRU, and allocation-free on a hit: a hit makes no
Pango/GLib call at all and `ShapeCacheHitPathDoesNotAllocate` still proves
`hits == 1000`, `allocations == 0` with byte-identical results. Text longer than
512 bytes still takes the documented uncached path (exact results, metrics cache
only) and is covered by `RtlTextLongerThanTheOldKeyBoundStaysCached` for the
extended bound. `dev/M4c-pango.md` was updated with the new sizes and bounds.

`rasterize()` is unchanged: it still loads the glyph for `Glyph::codepoint`
through `FT_Load_Char`. Shaping corrects advances/positions and ligature
collapse, but the ink of an Arabic presentation form/ligature comes from the
nominal code point's cmap glyph (usually the isolated form). Plumbing the shaped
glyph id would require a new `Glyph` field or a per-run side channel, both
outside the frozen contract, so this is a documented limitation, not a crash:
RTL text renders with Pango's metrics and DejaVu's isolated-form ink.

## 6. What is tested

All tests are inline-expectation tests (no golden files, no images).

`mol/text/text_ut.cpp` — `TextDirection` suite:

* `EmptyAndNeutralTextIsNeutral` — empty, digits, punctuation, guillemets, emoji.
* `FirstStrongCharacterDecidesTheBaseDirection` — Latin, Latin-1, Greek,
  Cyrillic, CJK, Hebrew, Arabic, Hebrew with niqqud, leading punctuation/digits,
  explicit LRM/RLM, first-strong-wins in mixed strings.
* `AsciiAndUtf8ClusterBoundaries` — ASCII and `éß漢` (including an offset inside
  a sequence); clamped forward/backward walks.
* `CombiningMarksStayInTheirBaseCluster` — `e` + U+0301, Hebrew shin + qamats.
* `BoundariesNeverSplitMalformedUtf8` — 0xC3 0x28.
* `BreakLinesKeepsRtlCodePointsWhole` — exact RTL spans, no span boundary inside
  a UTF-8 sequence, repeatability; LTR wrapping tests are untouched.

`mol/text/pango/pango_ut.cpp` — new RTL tests (Pango compiled in only; the RTL
strings were also added to the existing cached-vs-uncached corpus):

* `HebrewRunIsShapedInVisualOrder` — 4 glyphs, non-decreasing x, first glyph is
  the last logical cluster (mem), last glyph is shin, byte offsets/codepoints
  map to the source, `width == sum(advance)`, `measure == width`, exact repeat.
* `ArabicJoiningCollapsesGlyphs` — "سلام" is 3 glyphs for 4 code points (8
  bytes); lam-alef is one glyph (`count < codepoints`, `count < bytes`), width is
  the ligature advance.
* `CombiningSequenceComposesIntoOneCluster` — `e` + U+0301 is one glyph in one
  cluster, `width == advance`.
* `HebrewWithNiqqudKeepsByteAccurateClusters` — marks are zero-advance glyphs,
  every cluster is a code point start, first logical letter is rightmost, exact
  repeat.
* `MixedLtrBaseKeepsLatinOrderAndReversesTheHebrewRun` — base LTR: Latin stays
  ascending, the Hebrew clusters are strictly decreasing, width == sum.
* `RtlParagraphMovesLtrRunsToTheLeft` — base RTL (`שלום abc`): "abc" is the
  leftmost run, the first logical Hebrew letter is the rightmost glyph. This is
  the test that fails without `pango_reorder_items`.
* `LtrTextKeepsAscendingClustersAndPositions` — LTR is not reordered.
* `RtlTextLongerThanTheOldKeyBoundStaysCached` — a 300-byte Hebrew line is a
  single cold miss, then a warm hit with `allocations == 0` and identical glyphs.
* Existing `ShapeCacheEvictsBeyondCapacityAndStaysBounded` now pins 64 entries
  and `bytes <= 1 MiB`; the cache corpus gained Hebrew/Arabic/combining/mixed
  strings so cold/warm equality covers RTL.

`mol/bricks/string_rtl_ut.cpp` — `BricksStringRtl` suite (drives real key and
composition events):

* `LtrCaretMovesByClusterNotByte` — `café`: 5 → 3 → 2 → 3 → 5, clamped.
* `RtlCaretMovesByClusterInVisualOrder` — `שלום`: 8 → 6 → 4 → 6 → 8, clamped,
  value unchanged, every caret offset a code point start.
* `RtlBackspaceDeletesWholeCluster` — deleting lamed removes both bytes; the
  remaining value is checked byte for byte; Backspace at the logical start is a
  no-op.
* `RtlTypingInsertsAtTheCaret` — typing between two Hebrew letters inserts at
  the caret, not at the end.
* `DeletingRtlTextNeverSplitsUtf8` — delete a Hebrew + Arabic value cluster by
  cluster until empty; every intermediate value is structurally valid UTF-8 and
  the caret tracks the new end.
* `CompositionCommitActsLikePasteAtTheCaret` — IME composition of RTL text
  committed in the middle of `ab` produces `a` + `שלום` + `b` with caret 9 (the
  paste-like path into the todo input).
* `RtlValuePaintsRightAlignedWithTheCaretAtTheReadingEnd` — RTL value origin is
  the inner right edge minus its width, caret at the run's left edge, and moving
  the caret one cluster moves it one advance to the right.
* `LtrValueStillPaintsLeftAligned` — LTR origin and caret are unchanged.

The stub backend stays LTR by design (it is the deterministic fallback: one 8 px
box per code point, no bidi), but it does not crash on RTL and the `String`
tests use it, which proves the caret/editing model is independent of the shaping
backend. SDL_ttf is untouched and stays LTR.

## 7. Out of scope and gotchas

* **Full UAX#9 reordering beyond Pango.** We rely on Pango's bidi levels and
  item reorder for runs; there is no custom bidi implementation, no line-level
  reordering of independently shaped spans, and no per-character bidi levels
  exposed to the layout.
* **Mirroring punctuation.** Parentheses/brackets/angle quotes are not mirrored
  in RTL runs (the font cmap glyph is used as is).
* **Paragraph alignment for Label/Button/Page** (see §4). Only `String` aligns;
  an RTL label still paints from its box's left edge.
* **Line breaking** is still ASCII-space + code-point split: no UAX#14, no
  RTL-specific break opportunities, and a split can start a line with a
  combining mark (cluster-aware splitting is not implemented).
* **Glyph ink for shaped forms.** `rasterize()` loads the nominal code point, not
  Pango's shaped glyph id: Arabic joining forms/ligatures get the correct
  advances and positions but the isolated-form ink. Fixing it needs a `Glyph`
  change or a run side channel; the contract is frozen.
* **Caret precision in mixed runs.** The caret x is `measure(value[0, caret))`
  placed from the run's reading side. That prefix is shaped in isolation, so
  Arabic joining across the caret can differ from full-run shaping by up to one
  advance, and a caret inside a mixed bidi run uses the paragraph direction, not
  the local run's. Deterministic, but not a full bidi caret.
* **Direction approximation** (see §1): unlisted scripts are neutral and
  Arabic-block punctuation counts as RTL; a leading neutral never inherits the
  following letter's direction.
* **Metrics pin the committed face.** The RTL Pango tests assert exact glyph
  counts (4 Hebrew glyphs, 3 for Arabic "سلام", 1 for lam-alef) for the committed
  DejaVu Sans; `CX_FONT_PATH` pointing at a font without Arabic joining changes
  those numbers. Width/order/byte-mapping invariants are face independent.
* **Selection/clipboard/Home/End/Delete** do not exist in `String`, so no
  selection direction was added.
* **`setValue` keeps its byte truncation rule.** It stores at most
  `valueCapacity` bytes, so an over-long RTL value can be cut in the middle of a
  code point (pre-existing M1 behavior, no overflow allocation). The caret and
  cluster helpers then treat the truncated tail as one-byte malformed clusters,
  so editing stays safe, but the stored value is not valid UTF-8 in that case.
* The todo input is `cx::String`; the `BricksStringRtl` suite drives that brick's
  real key/composition events, which is the paste-like path into the todo input.
* `shape()` still mutates the Pango context's base direction and font
  description; the backend is single-threaded by contract (M4c), and the base
  direction is set on every shape call, so nothing leaks between strings.
* Windows/cross has no Pango: only the additive `text.h` helpers, `text.cpp`,
  `String` and the portable tests compile there. `dev/win.sh` must stay green.

## 8. Cost

* Cache footprint: 350 464 → 691 456 bytes (+340 992 B ≈ +333 KiB), fixed,
  per instance, reported by `CacheStats::bytes`; no per-frame allocation was
  added (`ShapeCacheHitPathDoesNotAllocate` still proves 1000 hits, 0 allocations).
* `todo --text=pango --bench` (2560x1440, 10k rows, 240 steps) p50 is unchanged:
  baseline 1920–2028 µs, after 1892–2097 µs (the 3 262 µs run is machine load:
  the same window shows p95 spikes in the baseline too). p95 stays in the same
  noisy band (typical 2.3–3.6 ms, occasional multi-ms load spikes); the smaller
  entry count did not introduce cache thrash. LTR shaping is unchanged.

## 9. Gates and files

Gates: `JOBS=4 ./dev/build.sh` (342 tests, 0 ERR), `./dev/accept.sh` M0/M1,
`CX_NO_TEST=1 JOBS=4 ./dev/win.sh` exit 0.

Files:

* `mol/text/text.h` — additive `TextDirection`, `textDirection`,
  `nextClusterBoundary`, `prevClusterBoundary`; no existing declaration changed.
* `mol/text/text.cpp` — direction/cluster implementation (block tables,
  extending-code-point table).
* `mol/text/pango/pango.cpp` — paragraph direction, visual item reorder, glyph
  count for `clusters`, 512-byte cache keys with 64 entries.
* `mol/text/pango/pango_ut.cpp` — RTL shaping/order/mapping/cache tests, RTL
  corpus entries, updated cache bounds.
* `mol/bricks/string.h/.cpp` — cluster caret, visual Left/Right, cluster
  Backspace, insertion at the caret, composition commit at the caret,
  direction-aligned painting.
* `mol/bricks/string_rtl_ut.cpp` — new RTL editing/painting suite.
* `mol/text/text_ut.cpp` — `TextDirection` suite.
* `dev/M4c-pango.md` — cache sizes/counters updated for the key extension.
* `dev/M5c-rtl.md` — this document.
