# M4a — DirectWrite text backend (Windows)

Track: DirectWrite (`mol/text/dwrite`, `app/todo --text=dwrite`,
`dev/win.sh`). Inherits `dev/M0.md` … `dev/M3c.md` §8, which penciled in the
backend. Gates: `./dev/build.sh` green, `./dev/accept.sh` → `M0 ACCEPTED` /
`M1 ACCEPTED`, `./dev/win.sh` green including the new `TextDWrite` suite,
`todo.exe --text=dwrite --headless` and the Win32 `--win32-idle`/`--win32-shot`
gates run again with `--text=dwrite` (real glyphs instead of stub tofu).
`mol/text/text.h` is untouched.

## What landed

- `mol/text/dwrite/dwrite.h` — `class DirectWriteTextBackend final :
  public TextBackend` behind the existing `_WIN32 && __has_include(<dwrite.h>)`
  guard. Off Windows the guard still exposes only
  `inline bool directWriteAvailable() { return false; }`: no class, no COM, the
  Linux suite asserts exactly that.
- `mol/text/dwrite/dwrite.cpp` — the backend: in-memory font file, shaping,
  line metrics, A8 rasterization, diagnostics.
- `mol/text/dwrite/dwrite_ut.cpp` — 10 Windows tests plus the Linux inert test.
- `app/todo/main.cpp` — `--text=dwrite` (usage string updated); on a build
  without the guard it exits 2 with "unavailable in this build".
- `dev/win.sh` — stages the committed TTF at a Windows-visible path, exports
  `CX_DWRITE_FONT` (and adds it to `WSLENV`), then requires the `TextDWrite`
  suite, runs `todo.exe --text=dwrite --headless`, and re-runs the Win32
  interactive gates with the real backend: `--text=dwrite --win32-idle` and
  `--text=dwrite --win32-shot=<%TEMP%>\todo-shot-dwrite.bmp`, whose capture is
  copied to `.tmp/win32-shot-dwrite.bmp` (real glyphs; the default cross-build
  capture in `.tmp/win32-shot.bmp` is the stub's tofu). The two BMPs must not be
  identical, so a silently ignored `--text` cannot pass.
- Rebased onto master `360028c` (Win32 interactive/capture + Pango cache) after
  the backend was green; the only conflict was the `todo` usage string, where
  both sides' flags are kept.
- `build.py` untouched: the Windows branch already linked `-ldwrite`, and the
  backend needs no other import library.

## API

```cpp
namespace cx {
    bool directWriteAvailable() noexcept;                  // factory probe, cached

    class DirectWriteTextBackend final: public TextBackend {
    public:
        static stl::StringView defaultFontPath() noexcept; // CX_DWRITE_FONT, CX_FONT_PATH, __FILE__
        static bool available() noexcept;                   // == directWriteAvailable()
        static constexpr f32 defaultFontSize = 16.0f;

        explicit DirectWriteTextBackend(stl::StringView fontPath = defaultFontPath(),
                                        f32 fontSize = defaultFontSize) noexcept;
        ~DirectWriteTextBackend() noexcept override;
        // non-copyable

        bool valid() const noexcept;                        // TTF read + face created
        bool match(stl::StringView family) const noexcept override;

        ShapedText shape(stl::StringView text, TextStyle style,
                         Glyph* glyphs = nullptr, size_t capacity = 0) const noexcept override;
        bool rasterize(const ShapedText& shaped, Point origin, u8* mask,
                       i32 width, i32 height, i32 stride) const noexcept override;
        TextMetrics metrics(TextStyle style) const noexcept override;

        stl::StringView lastErrorStep() const noexcept;     // diagnostics for tests/CLI
        i32 lastErrorHr() const noexcept;
    };
}
```

Same pairing rule as `SdlTtfBackend`: `rasterize` carries no style, so it uses
the em size stamped by the last `shape()` on that backend.

## Font path

1. `CX_DWRITE_FONT` — a **Windows** path (`C:\...\cxmol-dwrite\DejaVuSans.ttf`,
   or the worktree UNC path `\\wsl.localhost\...`).
2. `CX_FONT_PATH` — the same override the SDL_ttf/Pango backends read.
3. The compile-time default: `__FILE__`-derived `../sdl_ttf/DejaVuSans.ttf`, i.e.
   the committed asset, resolved from wherever the build passed the source path
   (checkout root or a linked worktree). Relative to the process working
   directory, so it is a convenience for a native Windows run, not the gate.

`dev/win.sh` copies `mol/text/sdl_ttf/DejaVuSans.ttf` into the Windows temp
directory (`cmd.exe /c 'echo %TEMP%'`, `wslpath -u`, `cp`), exports
`CX_DWRITE_FONT='C:\Users\...\Temp\cxmol-dwrite\DejaVuSans.ttf'` and adds the
name to `WSLENV` (WSL only forwards those to Windows processes). When the
Windows temp directory is not writable from the shell (a read-only `/mnt/c`
mount), the script falls back to the worktree's own UNC path — verified end to
end here — and says so. An inherited `CX_DWRITE_FONT` wins over both.

The backend reads the file itself (`CreateFileW` + `ReadFile`) and hands the
bytes to DirectWrite through an `IDWriteFontFileLoader` /
`IDWriteFontFileStream` pair (`CreateCustomFontFileReference`). This is
required, not cosmetic: `CreateFontFileReference` on the WSL UNC path succeeds
but its `Analyze` fails with `DWRITE_E_FILENOTFOUND` (0x88985003), while
`CreateFileW` on the very same path works.

## Shaping

`IDWriteTextAnalyzer`: `AnalyzeScript` (with a stack `IDWriteTextAnalysisSource`
and a sink that records script runs) → `GetGlyphs` per script run →
`GetGlyphPlacements`. `fontEmSize` is the style size in DIPs, so the advances
`GetGlyphPlacements` writes are DIPs — this is the earlier design-unit bug, and
no scaling happens on our side. For every glyph we fill
`Glyph {codepoint, byteOffset, cluster, x, advance}`:

- `byteOffset`/`cluster`: the UTF-8 byte offset of the cluster start, mapped
  from the run's `clusterMap` (UTF-16 index) through a per-unit table built
  while decoding the input.
- `codepoint`: the decoded code point at that cluster (malformed bytes map to
  themselves, like `mol/text/text.cpp`).
- `x`: running pen + `glyphOffsets[i].advanceOffset`; `advance`: the run advance.
- `width`: final pen; `ascent`/`descent`: from the cached line box (below).
- `clusters`: the glyph count — `mol/raster` sizes its glyph scratch from this
  field and one cluster may own several glyphs, so the glyph count is the safe
  bound. `truncated`/`count` follow `SdlTtfBackend`: `count` is what was stored,
  the width/metrics/cluster count always describe the whole text.

## Metrics

`metrics()` and `shape()` share one line box: 8-entry cache keyed by em size →
`{ascent, descent, lineHeight, advance}`. On a miss the backend creates an
`IDWriteTextFormat` over a custom one-font collection (built from
`IDWriteFactory3` + `IDWriteFontSetBuilder`, filled with a font-face reference
to our in-memory file) and an `IDWriteTextLayout` for `L"Hg"`, reads
`DWRITE_LINE_METRICS` (`ascent = baseline`, `descent = height - baseline`,
`lineHeight = height`) and releases both. It validates
`layout->GetFontCollection(0, …) == our collection` first: a layout whose family
does not resolve silently falls back to a system font (Segoe UI 16 gives 21.28
height, DejaVu 18.625), and the fallback numbers would be wrong.
`TextMetrics::advance` is the 'M' design advance scaled by
`size / designUnitsPerEm`.

When `<dwrite_3.h>` is absent or `IDWriteFactory3` is unavailable, the line box
comes from `DWRITE_FONT_METRICS` (`ascent + descent + lineGap`, scaled); for the
committed font that equals the layout result (14.8516 + 3.7734 = 18.625).

## Rasterization

Per glyph (not one analysis for the whole run — that keeps the union property
and the per-glyph merge explicit):

1. `IDWriteFontFace::GetGlyphIndices(&codepoint, 1, &index)` — the contract has
   no glyph-index field, so `rasterize` rediscovers it from the code point.
2. `IDWriteFactory::CreateGlyphRunAnalysis(single-glyph run, pixelsPerDip 1.0,
   transform null, DWRITE_RENDERING_MODE_ALIASED,
   DWRITE_MEASURING_MODE_GDI_CLASSIC, origin.x + glyph.x,
   origin.y + shaped.ascent)`.
3. `GetAlphaTextureBounds(DWRITE_TEXTURE_ALIASED_1x1)` →
   `CreateAlphaTexture(...)`; the aliased 1x1 texture is 1 byte per pixel and
   only 0 or 255.
4. Merge into the caller's mask with `max()`, clipped at the mask edges; every
   mask pixel is written (padding bytes never), the scratch texture buffer only
   grows.

`NATURAL` measuring is the mode that fails; `GDI_CLASSIC` works. The returned
`RECT` is in device pixels **relative to the origin passed in** — for `H` at
16 DIP with baseline 14.85 it is `{1, 3, 11, 15}`, not `{-11, 0}` — so the blit
position is `bounds - round(origin)`. The bounds snap around fractional origins
(pen 0.9 puts the ink at column 2), which is the grid fitting we want.

## Tests (`mol/text/dwrite/dwrite_ut.cpp`)

Windows (`TextDWrite`): availability/matching, `Hi`/`Hg` shape (positive width
and metrics, monotonic x, byte-offset clusters covering the text, codepoints,
`width == last pen`), line-box metrics and their scaling (`shape().ascent ==
metrics().ascent`), determinism across two independent backends and across
repeats, truncation with a 1-glyph buffer, raster ink + byte determinism +
0/255-only values, mask fill/clipping against an 0xAB-filled guard buffer,
whole-run raster == union of per-glyph masks where they do not overlap, invalid
arguments write nothing, and a direct factory/analyzer probe. Every assertion
goes through `step(cond, "name")`, which prints the failing step and the
backend's `lastErrorStep()`/`lastErrorHr()` (and `stepHr` for raw API calls), so
a red test names the DirectWrite call and its HRESULT instead of only the test
name. Linux (`TextDWriteInert`): `CX_DWRITE_COMPILED_IN == 0`,
`CX_DWRITE_AVAILABLE == 0`, `directWriteAvailable() == false`, and the class
does not exist.

Counts after the rebase: Windows suite `OK: 282` (10 `TextDWrite`), Linux
suite `OK: 290` (1 `TextDWriteInert`), deterministic across the three
`accept.sh` runs.

## Measured on the gate host

Native `.exe` through WSL interop, mingw-clang 23 `-O2`; 20 000 iterations,
per-call wall time (`QueryPerformanceCounter`), text `"Hello, todo list 123"`
(20 glyphs, 16 DIPs, mask 151x18):

| operation | mean | p50 | p95 | max |
| --- | --- | --- | --- | --- |
| `shape()` | 7.8 µs | 6.4 µs | 13.4 µs | 238 µs |
| `rasterize()` (20 glyphs) | 16.5 µs | 13.6 µs | 31.8 µs | 811 µs |
| `metrics()` size-cache hit | 0.029 µs | 0.000 µs | 0.10 µs | — |

Cold `metrics()` at a new size (text format + layout + line metrics): 110.8 µs,
paid once per distinct size (8 sizes cached). Raster is deterministic: two
calls are byte-identical, 334/2718 pixels (12.3 %) inked, values only 0/255.
`H` advance at 16 DIP is 12.0312 = 1540/2048 × 16; DejaVu line box at 16 DIP is
ascent 14.8516, descent 3.7734, height 18.625.

`todo.exe --text=dwrite --bench` (2560x1440, 10k rows, CPU raster):
p50 2536 µs / p95 3593 µs against the stub backend's 1175/1351 µs — the
difference is per-glyph glyph-run analysis in the paint path (~0.8 µs/glyph).
`--bench4k` (default backend) is unchanged, `--compare` still mean 0.428 /
fraction 0.0041.

Win32 capture of the real window with the backend installed
(`--text=dwrite --win32-shot`): 1250x875, nonblank 949743 (the stub capture is
1250x875, nonblank 950706, i.e. solid tofu boxes); the two images differ over the
whole text area.

## Deviations

- `ShapedText::clusters` is the glyph count, not the number of distinct
  clusters (see Shaping).
- `Glyph::cluster` is the UTF-8 byte offset of the cluster start (the Pango
  backend's choice), not a glyph ordinal (`SdlTtfBackend`'s).
- No bidi: `AnalyzeBidi` is not run and every run is shaped
  `isRightToLeft = FALSE`; positions are in logical order. Latin text is what
  the UI paints.
- `rasterize` maps `codepoint -> glyph index` again, so a shaping-time glyph id
  (ligature, mark) is not preserved through rasterization. The contract has no
  field for it; Latin text is one glyph per code point.
- No layout object is retained; the 8-entry metric cache keeps the steady state
  allocation-free (the brief said "cache the layout", this caches its numbers
  and rebuilds only on a new size).
- `pixelsPerDip = 1.0` and `GDI_CLASSIC`: 1 DIP = 1 pixel, aliased grid fit.
  The app's CPU raster is integer-pixel, so this matches; a HiDPI host would
  pass 1.25/1.5 and get snapped ink.
- Line metrics always come from the layout text `L"Hg"`; the line height does
  not depend on the string, only a non-empty line is required.

## Gotchas (with HRESULTs)

- `CreateFontFileReference(unc)` → `Analyze` = `0x88985003`
  (`DWRITE_E_FILENOTFOUND`) on `\\wsl.localhost\...`, although `CreateFileW` on
  the same path returns `err=0` and `ReadFile` reads all 759720 bytes. M3c's
  "`CreateFileW` on `\\wsl.localhost` returns error 3" is not what this host
  does; what fails is DirectWrite's own loader. Hence the in-memory stream.
- `CreateFontFace(facetype, files_number, font_files, index, …)`: passing `0`
  for `files_number` fails with `E_INVALIDARG` (0x80070057). Use `1` file and
  face `index` 0.
- WSL interop forwards only variables named in `WSLENV`. Without
  `WSLENV=CX_DWRITE_FONT` the `.exe` saw no `CX_DWRITE_FONT`, fell back to the
  relative `../sdl_ttf/DejaVuSans.ttf` and `CreateFileW` returned
  `E_PATH_NOT_FOUND` (0x80070003). `win.sh` now appends it to `WSLENV`.
- mingw-w64 14 declares `IDWriteFontSetBuilder1::AddFontFile(IDWriteFontFile*)`
  but the Windows API takes a `const WCHAR*` path; using it would pass an object
  pointer as a path. Build the collection with
  `IDWriteFactory3::CreateFontFaceReference(IDWriteFontFile*,…)`
  (`CreateFontFaceReference_` in mingw's `dwrite_3.h`) +
  `IDWriteFontSetBuilder::AddFontFaceReference` +
  `CreateFontCollectionFromFontSet` instead.
- mingw's `IDWriteFontCollection1::GetFontFamily` takes `IDWriteFontFamily1**`
  and hides the base method — call it through an `IDWriteFontCollection*`.
- `IDWriteFontFace` has neither `GetFamilyNames` (that is `IDWriteFont` /
  `IDWriteFontFace3`) nor `GetUnitsPerEm` (use
  `DWRITE_FONT_METRICS::designUnitsPerEm`).
- A text layout silently substitutes a system font when the family does not
  resolve in the given collection; without the `GetFontCollection(0)` pointer
  check the "line metrics" would be Segoe UI's 21.28 at 16 DIP instead of
  DejaVu's 18.625.
- `u8` is `char8_t` in this codebase, so `CreateAlphaTexture`'s `BYTE*` needs a
  `reinterpret_cast`.
- A hand-built probe linked without `-static` exits 53 with no output ("libc++
  dll not found"), exactly like the project's own `.exe` requirement; build
  probes the way `build.py`'s Windows branch links (`-static` plus the system
  libraries).
- `cmd.exe /c 'echo %TEMP%'` started from the worktree (a UNC cwd) prints a
  warning and the UNC path before the temp path; run it with cwd `/mnt/c` and
  take the last line.
- The Windows temp directory is a 9P mount (`C:\ on /mnt/c type 9p (ro,…)`)
  when this shell is sandboxed: `cp` there fails with "Read-only file system".
  The gate therefore has the UNC fallback; the copy branch is exercised on a
  normal (unsandboxed) run.
- Keep the suite output deterministic: the gate greps `OK:`/`ERR`, and
  `accept.sh` compares three runs byte for byte. The Windows tests print
  nothing on success; diagnostics go to stderr only when a step fails.
