# M4f — DirectWrite grayscale antialiasing (Windows)

Track: font antialiasing (`mol/text/dwrite`, `mol/text/sdl_ttf/ttf_ut.cpp`,
`mol/text/pango/pango_ut.cpp`). Base `224e3a4`. Gates: `JOBS=4
./dev/build.sh` green (0 ERR, every Linux test), `./dev/accept.sh` → `M0
ACCEPTED` / `M1 ACCEPTED` with three byte-identical suite runs, `JOBS=4
./dev/win.sh` green (build, `test.exe`, `counter.exe`, `todo.exe`, DirectWrite
headless, `--compare`, `--bench4k`, `--win32-idle`, `--win32-shot`, both
backends). `app/todo/main.cpp`, `build.py`, `dev/accept.sh`, `mol/host/**`,
`mol/a11y/**`, `README.md`, `PLAN.md`, `AGENTS.md` untouched.

## Symptom and fix

The Windows backend asked DirectWrite for `DWRITE_RENDERING_MODE_ALIASED` and
`DWRITE_TEXTURE_ALIASED_1x1`: one bit of coverage per pixel, so every output
value was 0 or 255 and curved glyphs had hard, stair-stepped edges. SDL_ttf
(FreeType `FT_LOAD_RENDER`, blended A8) and Pango (`FT_LOAD_RENDER |
FT_TARGET_NORMAL`) already produced 256-level masks, and `mol/raster` blends
them by coverage, so Windows text was the only jagged path (and GL text inherited
it through the atlas).

`rasterize()` now asks DirectWrite for grayscale antialiasing and writes real
A8 coverage into the same caller mask. The public contract is unchanged: every
mask pixel is written, stride padding is not, clipping and `max()` merging still
apply, pen positions are `origin + glyph.x`, and the same size stamped by
`shape()` is used.

## Chosen API path

`IDWriteFactory2::CreateGlyphRunAnalysis` (Windows 8.1+) with:

```cpp
factory2->CreateGlyphRunAnalysis(
    &run,                       // one glyph: face, em size, advance, offset
    nullptr,                    // no transform
    DWRITE_RENDERING_MODE_NATURAL,
    DWRITE_MEASURING_MODE_NATURAL,
    DWRITE_GRID_FIT_MODE_DEFAULT,
    DWRITE_TEXT_ANTIALIAS_MODE_GRAYSCALE,
    origin.x + glyph.x,         // pen x in DIPs
    origin.y + shaped.ascent,   // baseline in DIPs
    &analysis);
```

then `GetAlphaTextureBounds(DWRITE_TEXTURE_ALIASED_1x1)` +
`CreateAlphaTexture(DWRITE_TEXTURE_ALIASED_1x1, …)`. Despite its name,
`DWRITE_TEXTURE_ALIASED_1x1` is **one byte per pixel**, not one bit, and with
the GRAYSCALE antialias mode those bytes are 0…255 coverage. This is the
cleanest path: no subpixel fringes, no RGB averaging, same 1 byte/pixel scratch
the backend already had.

The `IDWriteFactory2` pointer is a non-fatal `QueryInterface` in `Impl::init`
(one COM call per backend, no per-frame cost). If the QI fails (Windows 7, or a
DirectWrite without the interface) the backend still starts.

## Fallbacks (documented, in order)

1. **ClearType 3x1 averaged.** If the Factory2 grayscale analysis cannot be
   created, `IDWriteFactory::CreateGlyphRunAnalysis` with
   `DWRITE_RENDERING_MODE_NATURAL` + `DWRITE_MEASURING_MODE_NATURAL` yields a
   `DWRITE_TEXTURE_CLEARTYPE_3x1` texture: three subpixel coverage bytes per
   pixel. `averageClearType()` averages each RGB triple to one A8 byte *in
   place* (a write at index `i` always lands before the next unread source triple,
   so the existing scratch buffer is reused and no second buffer is allocated).
2. **Historical ALIASED 1x1.** Only when neither AA analysis can be created:
   `DWRITE_RENDERING_MODE_ALIASED` + `DWRITE_MEASURING_MODE_GDI_CLASSIC` with
   `DWRITE_TEXTURE_ALIASED_1x1`. This is the old hard-edged path, kept solely so
   an old or broken DirectWrite degrades instead of failing. It is not the
   steady state on any supported gate host, and the new tests would catch it
   regressing: they require intermediate coverage, not just ink.

No owned heap is added to the steady state. The per-glyph analysis COM object
and its texture were already created per glyph before this change; the scratch
buffer grows to the largest glyph and is reused, and the QI happens once in
`init`.

The ClearType fallback was also built end to end (only the Factory2 blocks
compiled out, so `factory2` stays null): the same 151x18 run produced zero 1968
/ mid 656 / full 94 / distinct 19 and rasterized at 18.40 µs mean, p50
17.60 µs. It is slower than the GRAYSCALE path but still genuinely
antialiased, so the fallback is not a hidden 1-bit stub.

## Probe results (hand-built `.exe`, mingw-clang 23, WSL interop)

Probe font: a copy of the committed `DejaVuSans.ttf` at
`C:\Users\pc\AppData\Local\Temp\cxmol-probe.ttf`; glyph `'o'`, em 16, advance
9.789062, baseline y 20. All calls `S_OK` unless stated.

| call | result |
| --- | --- |
| `DWriteCreateFactory(IDWriteFactory)` | `S_OK` `0x00000000` |
| `QI(IDWriteFactory2)` | `S_OK` |
| `CreateFontFileReference` / `Analyze` | `S_OK`, supported=1, fileType=2, faceType=1 |
| `CreateFontFace` | `S_OK` |
| `GetGlyphIndices('o')` | `S_OK`, glyph 82 |
| `CreateGlyphRunAnalysis` ALIASED/GDI_CLASSIC | `S_OK` |
| `CreateGlyphRunAnalysis` NATURAL/NATURAL (base factory) | `S_OK` |
| Factory2 `CreateGlyphRunAnalysis` NATURAL/GRAYSCALE | `S_OK` |
| `GetAlphaTextureBounds(ALIASED_1x1)` on the GRAYSCALE analysis | `S_OK`, 9x9 |
| `CreateAlphaTexture(ALIASED_1x1)` | `S_OK`, 81 bytes |
| `GetAlphaTextureBounds(CLEARTYPE_3x1)` on the NATURAL analysis | `S_OK`, 9x9 |
| `CreateAlphaTexture(CLEARTYPE_3x1)` | `S_OK`, 243 bytes |

Bounds and sizes: the RECT is in **absolute device pixels** (the analysis origin
is included), so the existing blit `bounds.left - round(origin.x)` is correct.
The probe at `originX = 0, 0.4, 10, 10.4` returned `bounds.left = 0, 1, 10, 11`
(GRAYSCALE) and `1, 1, 11, 11` (ALIASED). The texture has no row padding: bytes
are exactly `w*h` for 1x1 and `3*w*h` for 3x1 (81 and 243 for 9x9). The
texture type must match the analysis mode: asking an ALIASED analysis for
`CLEARTYPE_3x1` returns `S_OK` with `w=0 h=0`, which would silently draw nothing.

Per-glyph coverage for `'o'` at 16 px, 9x9 texture, before/after:

| mode | zero | mid | full | distinct | bins `1-63 / 64-127 / 128-191 / 192-254` |
| --- | --- | --- | --- | --- | --- |
| ALIASED 1x1 (before) | 50 | 0 | 22 | 2 | 0 / 0 / 0 / 0 |
| ClearType 3x1 averaged (fallback) | 29 | 44 | 8 | 11 | 12 / 11 / 9 / 12 |
| Factory2 GRAYSCALE (chosen) | 36 | 27 | 18 | 8 | 5 / 11 / 11 / 0 |

Path (b), `IDWriteBitmapRenderTarget1`, was probed and rejected:
`GetGdiInterop` `S_OK`, `CreateBitmapRenderTarget` `S_OK`,
`QI(IDWriteBitmapRenderTarget1)` `S_OK`,
`SetTextAntialiasMode(GRAYSCALE)` `S_OK`, `GetTextAntialiasMode = 1`, the
memory bitmap is a 32bpp `DIBSECTION` with non-null bits, but `DrawGlyphRun`
returned **`E_INVALIDARG` `0x80070057`** with `blackBox = 0,0,0,0` and no ink
(checked the whole 64x32 DIB). The grayscale analysis path (a variant of
candidate (a)) was already `S_OK`, so the GDI path was not debugged further and
no memory DC is cached.

## Quality evidence (real backend, not the probe)

20 glyphs, 16 DIPs, text `"Hello, todo list 123"`, mask 151x18, 20 000
iterations, `QueryPerformanceCounter`, mingw-clang 23 `-O2`, native `.exe`
through WSL interop. The alias build is the same source with the two AA blocks
compiled out.

| mask | zero | mid | full | distinct | bins `1-63 / 64-127 / 128-191 / 192-254` |
| --- | --- | --- | --- | --- | --- |
| before (ALIASED) | 2384 | 0 | 334 | 2 | 0 / 0 / 0 / 0 |
| after (GRAYSCALE) | 2069 | 417 | 232 | 9 | 71 / 127 / 176 / 43 |

The inked-pixel count grows from 334/2718 (12.3 %, all 255) to 649/2718
(23.9 %, 232 full + 417 partial) because the AA rasterizer actually covers the
shape's edges instead of snapping them. Round-glyph masks at 20 px used by the
tests:

| glyph | before zero/mid/full/distinct | after zero/mid/full/distinct |
| --- | --- | --- |
| `'o'` | 247 / 0 / 52 / 2 | 225 / 34 / 40 / 8 |
| `'e'` | 235 / 0 / 64 / 2 | 223 / 27 / 49 / 8 |
| `'S'` | 234 / 0 / 65 / 2 | 218 / 31 / 50 / 9 |

Both rasterize calls are byte-identical across repeats, on the shared backend
and across a freshly constructed backend (`ShapeIsDeterministicAcrossBackends`
still passes).

Measured rasterize cost, same host, same run:

| build | mean | p50 | p95 | max |
| --- | --- | --- | --- | --- |
| ALIASED | 11.80 µs | 10.30 µs | 19.00 µs | 445.60 µs |
| GRAYSCALE AA | 14.20 µs | 13.00 µs | 18.10 µs | 580.80 µs |
| ClearType 3x1 averaged (fallback) | 18.40 µs | 17.60 µs | 19.80 µs | 428.90 µs |

AA costs **+2.40 µs mean (+20 %)** and **+2.70 µs p50** on this 20-glyph,
151x18 mask; p95 is noise-level (slightly lower in this sample). That is well
inside the M4a budget and does not threaten the 60 fps gates. (M4a measured
16.5 µs for the alias build on an earlier, busier run; the paired numbers above
are the meaningful comparison.)

Win32 capture with the backend installed (`todo.exe --text=dwrite
--win32-shot`, hidden no-activate window): `.tmp/win32-shot-dwrite.bmp`
(1250x875, nonblank 949929), converted to `.tmp/win32-shot-dwrite.png`. The
5x nearest-neighbor crop `.tmp/win32-shot-dwrite-zoom.png` shows gray edge
pixels, not stair steps; the text crop has 9 distinct gray levels and 7
intermediate levels, while the stub capture still paints tofu boxes.

## Tests added / updated

Windows suite (`test.exe`, `TextDWrite`):

- `RasterGlyphHasGrayscaleAntialiasing` — for `'o'`, `'e'`, `'S'` at 20 px:
  `mid > 0`, `zero > 0`, `full > 0`, `distinct >= 3`, lowest 0, highest ≥ 240,
  and byte-identical across repeated rasterizes. This fails on the old 1-bit
  output.
- `RasterAAHonorsStrideAndClipping` — rasterizes `'o'` at `{-3, -2}` with
  `stride = width + 7`, asserts every owned pixel is written, every padding
  byte keeps the sentinel, and ink remains.
- `RasterGlyphHasInkAndIsDeterministic` — no longer requires 0/255; it now
  asserts only determinism and ink (the AA property has its own test).

Linux suite:

- `TextSdlTtf::RasterizeHasGrayscaleCoverage` and
  `TextPango::RasterizeHasGrayscaleCoverage` — the same property assertions for
  `'o'`, `'e'`, `'S'` at 20 px through FreeType's blended A8 masks.
- The deterministic 1-bit stub is intentionally unchanged and still tested as
  1-bit (`TextStub`). It is the stub, not a font backend.

Gate lines:

- `dev/build.sh`: `OK: 322`, `EXIT=0`, 0 `ERR`.
- `dev/accept.sh`: `accept: M0 ACCEPTED`, `accept: M1 ACCEPTED`, three
  byte-identical suite runs.
- `dev/win.sh`: `test.exe: OK: 306`, `todo.exe (dwrite): …`, both
  `--win32-idle`/`--win32-shot` gates, `win32-shot (dwrite): …`, and
  `dev/win.sh: Windows gate passed`.

## Deviations

- The chosen path is `IDWriteFactory2`'s GRAYSCALE overload, a third option
  that is a variant of candidate (a) (same `CreateGlyphRunAnalysis` API, newer
  factory interface). Candidate (a) proper (ClearType 3x1 averaged) is retained
  as the fallback, and candidate (b) was probed and rejected (`E_INVALIDARG`).
- The fallbacks live in the same function; the base-factory ALIASED path is now
  only the last resort. No public API changed.
- `dev/win.sh` needed no change: its existing `%TEMP%` staging already falls
  back to the worktree UNC path when `/mnt/c` is read-only, and the backend's
  own `CreateFileW`/`ReadFile` reads that path (only DirectWrite's own loader
  cannot — see M4a). The full gate was run in that fallback mode.
- The coverage helper is duplicated in each `*_ut.cpp` instead of a new shared
  header: ownership for this track is limited to those test files, and a local
  30-line helper is smaller than a new cross-module surface.
- `pixelsPerDip` stays `1.0` and the app's CPU raster is still integer-pixel;
  no HiDPI behavior changed.

## Gotchas

- `WSLENV=CX_DWRITE_FONT` is required: WSL interop only forwards variables
  named there. The value must be a Windows path (no `/p` translation flag).
- Hand-built probes need `-static` (and the project's Windows link set once
  `libstd.a` is involved: `-lws2_32 -liphlpapi -ldbghelp -lole32 -luuid`), or
  the `.exe` looks for MinGW runtime DLLs.
- `/mnt/c` can be read-only under the file sandbox, so Linux-side `mkdir`/`cp`
  into `%TEMP%` fails. Windows-side staging (`cmd.exe`/PowerShell) can still
  write it, and the full gate used the UNC fallback successfully; the backend
  reads the TTF bytes itself, which is why a `\\wsl.localhost\…` font path works
  even though DirectWrite's native loader returns `DWRITE_E_FILENOTFOUND`
  (`0x88985003`) for the same path.
- `u8` is `char8_t` in this project: `u8"…"` literals need `stl::StringView`
  construction, and `printf`/`char*` APIs need an explicit cast, never an
  implicit conversion.
- `DWRITE_TEXTURE_ALIASED_1x1` means one **byte** per pixel; the "aliased" in
  the name is about the texture layout, not the antialias quality.
- `IDWriteFactory2` ships with Windows 8.1+, and a QI failure is not fatal; the
  ClearType fallback keeps AA on older DirectWrite.
- `DWRITE_TEXTURE_TYPE` must match the analysis mode. Requesting the wrong type
  from `GetAlphaTextureBounds` returns `S_OK` with an empty `RECT`, not an
  error, so the code keeps the type next to the analysis call.
- The 3x1 average is in place and safe only because the destination index `i`
  is always smaller than the current source triple `3i…3i+2`; do not reorder
  that loop into a copy that reads ahead.
