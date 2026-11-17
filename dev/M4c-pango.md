# M4c — Pango shaping cache (performance track)

Owner: Pango performance track (`wt-4c-pango-cache`). Scope: `mol/text/pango`
only, plus its unit test and a dedicated acceptance gate. `mol/text/text.h`
(the `TextBackend` virtual interface) and every other backend are untouched.

## 1. Problem

The native Pango backend shaped from scratch on every call: a fresh
`PangoFontDescription`, `pango_context_get_metrics`, `pango_itemize`, a
`PangoGlyphString` per run, and (for `metrics()`) a fresh `PangoLayout`. The
10k-row todo frame measures a label for every visible row, then shapes and
rasterizes it again during paint, so the same short strings were itemized
hundreds of times per frame.

Measured before (2560x1440, 10k rows, 240 steps, `./todo --text=pango --bench`,
three runs):

| run | p50 us | p95 us | max us | arrange p50 | paint p50 | raster p50 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 5550 | 8542 | 12784 | 1423 | 1795 | 1928 |
| 2 | 4983 | 7611 | 9969 | 1378 | 1695 | 1882 |
| 3 | 5101 | 7326 | 10015 | 1379 | 1706 | 2004 |

p95 7.3–8.5 ms, well above the 4.5 ms scroll gate. The time was almost all
shaping: the same frame on the SDL_ttf backend was p95 ≈ 3.0 ms with
arrange/paint ≈ 0.4 ms.

### Contract bug found on the way

`PangoTextBackend::shape(text, style)` (measure-only, no glyph buffer) returned
`count = total glyphs` and `truncated = false`. `mol/text/text.h` says `count`
is "the number of glyphs actually stored" and `truncated` says whether the
buffer was too small; the stub and SDL_ttf backends both return `count = 0`,
`truncated = total > 0` for that call.

The raster module (`mol/raster/raster.cpp:drawText`) grows its shared glyph
scratch from `truncated` and bails out when `shaped.count > scratch.capacity()`.
At process start that capacity is 0, so Pango's answer made it return before
growing anything: **Pango rasterized zero text ink**. A probe drawing "Hello"
through `cx::rasterize` showed `pango ink bytes=0` versus `ttf ink bytes=924`;
after the fix both report 924 (same committed DejaVu face at 16 px).

Fixing this is part of the track: without it the benchmark never rasterizes
Pango glyphs and a "pango bench" gate would be vacuous. The fix is in `shape()`
only (no virtual interface change) and is locked by
`TextPango::MeasureOnlyShapeFollowsTheBackendContract`.

## 2. Design

### Per-instance, fixed-size caches

Everything lives in `PangoTextBackend::Impl`, so two backend instances in one
process never share entries (the unit test `CacheIsPerBackendInstance` proves
it) and there is no global state. `Impl` is allocated once by the constructor;
the caches themselves are plain member arrays, so a cache hit does no
allocation at all. There is no thread safety requirement (single-threaded
renderer) and no reentrancy hazard: the hit path calls nothing that can call
back into `shape()`/`metrics()`.

Sizes (`mol/text/pango/pango.cpp`, anonymous namespace):

| constant | value | meaning |
| --- | ---: | --- |
| `shapeCacheCapacity` | 64 | shape entries |
| `shapeKeyBytes` | 512 | longest text key that is cached (bytes) |
| `shapeGlyphSlots` | 512 | glyph slots per entry, `>= shapeKeyBytes` (static_assert) so any cacheable key can hold all its glyphs |
| `metricsCacheCapacity` | 8 | distinct `TextStyle::size` values |

Footprint: `64 * 10800 + 8 * 32 = 691 456` bytes (≈675 KiB), fixed and reported
as `CacheStats::bytes`. It does not grow with the number of distinct strings.

M5c (RTL track) raised the key from 128 to 512 bytes so longer RTL/CJK lines
stay cached and lowered the entry count from 128 to 64 to keep the fixed
footprint bounded; see `dev/M5c-rtl.md`. The hit path is still allocation-free
and the eviction/corpus tests still compare cached and uncached results exactly.

### Shape key and value

Key: the exact UTF-8 text bytes + the exact `f32` bits of `TextStyle::size`.
Font family ("DejaVu Sans"), font-map resolution (96 dpi) and the face file are
fixed per backend instance, so they are part of the instance, not the key. The
stored 64-bit FNV hash is only a pre-filter: a hit also compares the key length
and `memcmp`s all key bytes, so a hash collision can never serve a wrong shape.

Value: `width`, `ascent`, `descent`, `clusters`, the whole-run glyph count, and
the glyph array when the entry owns the run. Serving a hit copies the requested
glyph prefix into the caller's buffer (`min(capacity, glyphCount)`) and reports
`truncated` exactly like the uncached path; the glyph structs are copied
byte-for-byte, so cached and uncached results are identical (corpus test with
empty, spaces, UTF-8, malformed bytes, punctuation, and a 200-byte string).

A text longer than `shapeKeyBytes` (512 bytes since M5c) is not shape-cached
(it would need a variable-size key). It still takes the normal uncached path and still gets the
metrics cache; the corpus test covers that bypass and asserts identical output.
`hasGlyphs` is per entry: an entry cached while the caller's buffer was too
small keeps only metrics and answers measure-only requests; the next call with
enough capacity recomputes once and upgrades the entry in place. Because
`shapeGlyphSlots >= shapeKeyBytes`, a cacheable text can always be upgraded to
a full-glyph entry, and the steady state of the raster path is all hits.

### LRU eviction

Each entry has a monotonic `lastUse` stamp (`u64 useClock`, per instance). A
hit bumps the stamp. On a miss, `reserveShape()` scans the 128 entries, takes a
free slot if there is one, otherwise the entry with the smallest stamp; an
occupied victim increments `evictions`. Insertion order therefore never leaks
into output, and eviction is deterministic: same call sequence → same entries,
same results. 64 entries comfortably hold the todo benchmark's live set (≈31
visible rows plus the field/button labels), so the measured frame does not
thrash; the eviction test deliberately inserts `capacity + 1` distinct strings
and checks one eviction, full occupancy, and an unchanged byte bound.

### Metrics cache

`metrics(style)` is called several times per frame (page/list line height,
label measure, string field) and used to allocate a `PangoFontDescription`, a
`PangoFontMetrics` and a `PangoLayout` per call. A fixed 8-entry cache keyed by
the exact `f32` size bits now stores the whole `TextMetrics` (ascent, descent,
lineHeight, advance of "M"). Same LRU policy; misses are counted separately.

### Counters

`PangoTextBackend::cacheStats()` returns `CacheStats` (never allocates):

| field | meaning |
| --- | --- |
| `hits` / `misses` | shape calls served from the cache / recomputed through Pango |
| `evictions` | used shape entries replaced by LRU |
| `allocations` | Pango/GLib objects the backend itself created on the miss path (`PangoFontDescription`, `PangoFontMetrics`, item list, `PangoGlyphString`, `PangoLayout`); 4 for a single-run cold shape |
| `entries` / `capacity` | live shape entries / fixed bound |
| `bytes` | fixed preallocated footprint of both caches |
| `metricsHits` / `metricsMisses` / `metricsEvictions` / `metricsEntries` / `metricsCapacity` | same for the metrics cache |

`clearCache()` drops entries but keeps counters; `resetCacheStats()` zeroes
counters but keeps entries warm. Both exist for tests and diagnostics.

The miss path also stopped leaking `PangoFontMetrics` (`pango_context_get_metrics`
returns a reference that must be unreffed; both `shape()` and `metrics()` now
do). Output is unchanged.

## 3. Allocation proof

`mol/text/pango/pango_ut.cpp`:

- `ShapeCacheHitPathDoesNotAllocate` — warms one key, resets the counters, runs
  1000 shapes of the same text with a glyph buffer, and asserts `hits == 1000`,
  `misses == 0`, `evictions == 0`, `allocations == 0`, and that every warm
  snapshot is byte-identical to the cold one. The cold call is asserted to have
  `misses == 1` and `allocations > 0`, so the counter is demonstrably live
  (probe: cold = 4 Pango objects, warm = 0 for 1000 calls).
- `MetricsCacheHitPathDoesNotAllocate` — same for 1000 `metrics(style16)`
  calls: `metricsHits == 1000`, `metricsMisses == 0`, `allocations == 0`,
  identical metrics.
- `ShapeCacheEvictsBeyondCapacityAndStaysBounded` — `capacity + 1` distinct
  strings: `misses == capacity + 1`, `evictions >= 1`, `entries == capacity`,
  `bytes` unchanged, `bytes <= 512 KiB`.
- `CachedShapeMatchesTheUncachedResult` / `...WhenTruncated` — for the corpus
  (empty, one space, spaces only, ASCII, UTF-8 `éß漢`, malformed UTF-8, 200-byte
  text): cold vs warm snapshots compare every field and all glyph bytes, for
  full capacity, truncating capacities 0/1/4, and the measure-only form;
  metrics-only entries are also checked through their in-place upgrade.
- `CacheDoesNotChangeResultsAcrossInstances` — a warm instance returns the same
  snapshot as a cold one.
- `CacheIsPerBackendInstance` — a second instance starts with zero entries and
  zero hits.

"Allocation" is the backend's own Pango/GLib object count, as the project has no
process-wide malloc counter that Pango obeys; on a hit no Pango call is made at
all, so this is the strongest observable statement about the frame path. The
`stl::Vector`/`stl::Buffer` scratch used by the raster module is separate and
unchanged.

## 4. Before / after

`JOBS=4 ./dev/build.sh`, `./todo --text=pango --bench` (2560x1440, 10k rows,
240 measured steps). "After" numbers are five consecutive runs on the same
machine, load included:

| after run | p50 us | p95 us | max us | arrange p50 | paint p50 | raster p50 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 1969 | 2939 | 4462 | 9 | 7 | 1952 |
| 2 | 1968 | 2544 | 3100 | 8 | 7 | 1951 |
| 3 | 1944 | 2482 | 3363 | 8 | 7 | 1928 |
| 4 | 1895 | 2528 | 3113 | 8 | 6 | 1880 |
| 5 | 1946 | 2596 | 3579 | 8 | 7 | 1925 |

- p50: 4983–5550 us → 1895–1969 us (≈2.6x).
- p95: 7326–8542 us → 2482–2939 us (≈3x, median 2544 us), 45% of the 4500 us
  limit.
- max: 9969–12784 us → 3100–4462 us.
- arrange p50: ≈1400 us → ≈8 us; paint p50: ≈1700–1800 us → ≈7 us, i.e. the
  shaping cache removed essentially all measure/metrics cost from the frame.
  Raster p50 (≈1900 us, p95 ≈2450–2910 us) is now the real glyph rasterization
  plus canvas blending: before the contract fix no Pango ink was drawn at all,
  so the old raster number was shaping cost, not raster cost.

Doing the same run after the fix but before the cache is not meaningful (the
backend was both buggy and slow); the honest comparison is: the pre-change
backend failed at p95 7.3–8.5 ms while drawing no glyphs, the post-change
backend passes at p95 2.5–2.9 ms while drawing the same ink as SDL_ttf.

SDL_ttf and stub paths are untouched and still green; the existing ttf bench
stays in the 2.4–3.1 ms p95 range on this machine (run-to-run load noise, gate
unchanged at 4500 us), and `--bench4k` (16.6 ms) is unchanged.

## 5. Gate

`dev/accept.sh` gains a dedicated Pango line, after the existing ttf bench:

```
todo pango bench (2560x1440, shaping cache, p95 <= 4.5 ms)
ok: renderer=cpu canvas=2560x1440 rows=10000 steps=240 frames=240 p50_us=... p95_us=...
```

It runs `./todo --text=pango --bench` (the app selects Pango before `runBench`,
so no `app/todo/main.cpp` change was needed), requires exit 0, and re-checks the
reported `p95_us <= 4500` plus the virtualization invariants
(`rows_painted`/`rows_created <= rows_visible + 2`). The 4500 us limit is the
same `TodoBenchConfig` default the app already enforces; it is documented here
as the Pango limit and is not a weakening of the ttf (4500 us) or 4K (16600 us)
gates.

The app's own budget line (`todo_bench.h`) is unchanged; no `BenchLimits` /
`benchPangoLimitUs` option was added because the existing
`--text=pango --bench` path already fails non-zero above 4500 us and accept.sh
parses the exact number.

## 6. Deviations and gotchas

- **Measure-only `shape()` semantics changed** (count 0, truncated = total > 0)
  to match `mol/text/text.h`, the stub and SDL_ttf. This is a real behavior fix:
  Pango now paints text through `mol/raster` at all. Everything else about the
  interface is unchanged.
- Text longer than 128 bytes was not shape-cached in M4c (documented bypass,
  exact results, still benefits from the metrics cache). M5c raised the bound to
  512 bytes with a smaller entry count; see `dev/M5c-rtl.md`.
- A cache entry owns glyphs only once a call had `capacity >= glyphCount`; the
  raster module's first measure-only pass therefore caches metrics, and the
  first full-buffer pass upgrades the entry. Steady state is all hits.
- A hit still calls `FT_Set_Pixel_Sizes` when the style size changed, because
  `rasterize()` carries no style and must use the size of the last `shape()`.
  This is the same pairing rule as `SdlTtfBackend`; the cache does not skip it.
- The cache is per instance and single-threaded by design; it is not a global.
  Two backends in one process (tests, embedders) are independent.
- Glyph rasterization (`FT_Load_Char` per glyph per draw) is still uncached.
  With the shaping cache the whole Pango frame is at p95 ≈2.5 ms, comfortably
  inside 4500 us, so no glyph atlas was added; if a future workload rasterizes
  much more text per frame, the SDL_ttf `GlyphAtlas` approach is the next step.
- `allocations` counts the backend's own Pango/GLib objects, not Pango's
  internal allocations; the proof is that a warm hit makes no Pango call.
- Windows/cross build: `CX_PANGO_COMPILED_IN == 0` keeps the backend and the
  new test code inert; `dev/win.sh` must stay green.

## 7. Files

- `mol/text/pango/pango.h` — `CacheStats`, `cacheStats()`, `clearCache()`,
  `resetCacheStats()`; `TextBackend` untouched.
- `mol/text/pango/pango.cpp` — per-instance shape/metrics cache, LRU, counters,
  contract-conforming measure-only result, `PangoFontMetrics` unref.
- `mol/text/pango/pango_ut.cpp` — allocation proof, eviction, determinism,
  cached-vs-uncached corpus (8 new tests).
- `dev/accept.sh` — dedicated `--text=pango --bench` gate (p95 <= 4500 us).
- `dev/M4c-pango.md` — this document.
