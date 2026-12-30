#pragma once

#include <std/str/view.h>
#include <std/sys/types.h>

#include <mol/paint/geom.h>

namespace stl {
    class ObjPool;
}

namespace cx {
    // Bytes of a font the application carries: non-owning static storage with
    // the lifetime of the process. Backends copy or reference these bytes for
    // the lifetime of the backend; a font that lives in an arena must outlive
    // that arena, which is why the embedded blobs are static arrays.
    struct FontBlob {
        const u8* data;
        size_t size;
    };

    // Which face family a style asks for. A chain prefers a face registered
    // for that family and falls back to any covering face for the code points
    // the family does not have (a math font rarely carries the whole UI set).
    // Icon is for a dedicated symbol face (Codicons or another icon font) whose
    // glyphs are picked by code point, not by script. FileIcon is the same idea
    // for the file-type icon face, kept separate so both faces stay active in
    // one chain.
    enum class FontFamily : u8 {
        Default = 0,
        Mono = 1,
        Math = 2,
        Icon = 3,
        FileIcon = 4,
    };

    // A typed text style. The size is the nominal em; the weight, slant and
    // family are preferences a face chain resolves against the faces it has.
    // A single-face backend may ignore them, exactly as it may ignore size; the
    // deterministic stub ignores all of them on purpose.
    struct TextStyle {
        f32 size;
        f32 weight = 400.0f;
        bool italic = false;
        FontFamily family = FontFamily::Default;
        // Request an A8 grayscale coverage mask even when the backend can
        // produce RGB subpixel coverage. Terminals use this because
        // xterm.js/Chromium paints terminal glyphs with grayscale AA, unlike
        // workbench/editor text which uses ClearType-style subpixel masks.
        bool grayscale = false;
    };

    constexpr TextStyle defaultTextStyle() noexcept {
        return TextStyle{16.0f};
    }

    // Typographic metrics in pixels. The baseline is at origin.y + ascent, the
    // line box is ascent + descent high and baselines of consecutive lines are
    // lineHeight apart.
    struct TextMetrics {
        f32 advance;
        f32 ascent;
        f32 descent;
        f32 lineHeight;
    };

    // The stub's fixed metrics, part of the contract: 8 px advance per
    // character, ascent 10, descent 4, line height 16. They never scale with
    // TextStyle::size and never depend on the host or the environment.
    inline constexpr TextMetrics stubTextMetrics{8.0f, 10.0f, 4.0f, 16.0f};

    // Base direction of a paragraph, derived from its first strong character
    // (the UAX#9 P2/P3 rule without the full bidi algorithm): a strong L
    // character gives Ltr, a strong R/AL character gives Rtl, and text whose
    // characters are all neutral (digits, punctuation, spaces, symbols) or
    // empty is Neutral. The backend uses it for paragraph/itemization
    // direction; views use it for paragraph alignment and caret movement.
    // The classification is script-block based and deliberately small: full
    // Unicode Bidi_Class tables are out of scope.
    enum class TextDirection : u8 {
        Neutral,
        Ltr,
        Rtl,
    };

    TextDirection textDirection(stl::StringView text) noexcept;

    // Paragraph-relative horizontal alignment of a text run inside a box.
    //
    // `Start` is the paragraph's reading start: the left edge for an LTR (or
    // neutral) paragraph and the right edge for an RTL one. `End` is the
    // opposite edge, so on an RTL paragraph `End` is the left edge. `Center` is
    // direction independent. The value is a brick property (Label, Button,
    // Page, String) and the brick resolves it with the direction of its own
    // text, so an RTL label with the default `Start` paints at the right edge.
    enum class TextAlign : u8 {
        Start = 0,
        End,
        Center,
    };

    // Horizontal offset of a run of `runWidth` inside a `boxWidth` box for
    // `align` and a paragraph of `direction`; add the box's left edge to get
    // the run origin. `Neutral` reads like LTR. The offset may be negative when
    // the run is wider than the box (the caller clips, exactly as before).
    f32 textAlignOffset(TextAlign align, TextDirection direction, f32 boxWidth, f32 runWidth) noexcept;

    // ---- UAX#9 bidi for one line -------------------------------------------
    //
    // mol/text implements the line part of the Unicode bidirectional algorithm
    // that mixed Hebrew/Arabic/Latin UI text needs: P2/P3 (paragraph level from
    // the first strong character, `textDirection`), W1-W7 (weak types, numbers
    // and the AL/L rule), N1/N2 (neutral resolution, with EN/AN acting as R),
    // I1/I2 (implicit levels) and L1/L2 (line levels and visual reordering).
    // Explicit embedding/override/isolate controls (LRE/RLE/PDF/LRI/RLI/FSI/
    // PDI) and the N0 bracket-pair rule are not applied: formatting controls
    // are treated as boundary neutrals and brackets resolve through N1/N2,
    // which is what Pango/FriBidi do for the bracket cases this toolkit paints.
    // Bidi_Mirroring is applied separately as L4 by the backends without their
    // own shaper (see bidiGlyphs).
    //
    // Every function is deterministic, allocation-free and takes caller-owned
    // storage. Levels are UAX#9 embedding levels; an odd level is RTL.

    // The UAX#9 bidirectional class of a code point. The table is compact and
    // range-based, like the direction tables; it covers the strong scripts,
    // European/Arabic numbers, separators, combining marks, whitespace and the
    // boundary neutrals, which is the subset the rules above consume. It is not
    // the complete Unicode Bidi_Class table: unlisted letter blocks fall back to
    // directionOf()'s LTR/RTL block classification and everything else is ON.
    enum class BidiClass : u8 {
        L = 0,
        R,
        AL,
        EN,
        ES,
        ET,
        AN,
        CS,
        NSM,
        BN,
        B,
        S,
        WS,
        ON,
    };

    BidiClass bidiClass(u32 codepoint) noexcept;

    // P2/P3 as an embedding level: 1 for an RTL paragraph (a strong R/AL
    // character first), 0 otherwise. Neutral text (digits, punctuation, spaces)
    // gets the historical LTR default, like textDirection().
    u8 bidiParagraphLevel(stl::StringView text) noexcept;

    // Resolves one level per code point of `text` in logical order and writes
    // them to `levels[0..count)`. `baseLevel` is 0 or 1 (bidiParagraphLevel()).
    // Returns the number of code points; returns 0 and writes nothing when
    // `levels` is null or `capacity` is smaller than the code point count.
    // `levels` doubles as the rule scratch, so no other storage is needed.
    size_t bidiLevels(stl::StringView text, u8 baseLevel, u8* levels, size_t capacity) noexcept;

    // A logical byte span with one embedding level: the unit of L2. Pango
    // itemizes a line into such runs (its PangoItem offsets and levels), and a
    // caller with per-code-point levels can build one run per code point.
    struct BidiRun {
        u32 begin;
        u32 end;
        u8 level;
    };

    // L2 over per-unit levels: `order[visual] = logical index` for the `count`
    // units, reversing level runs from the highest level down to the lowest odd
    // level. `order` is caller-owned; returns `count`, or 0 when the arguments
    // are invalid or `capacity < count`. Deterministic and allocation-free.
    size_t lineVisualOrder(const u8* levels, size_t count, u32* order, size_t capacity) noexcept;

    // L2 over logical runs: reorders `runs[0..count)` in place into visual
    // order using each run's level. Deterministic and allocation-free. Returns
    // `count` (0 for an empty or null array).
    size_t reorderLine(BidiRun* runs, size_t count) noexcept;

    // L4: the Unicode Bidi_Mirroring_Glyph of `codepoint`, or `codepoint`
    // itself when the character has no mirror. The table is the compact common
    // punctuation subset (brackets, quotes and the frequent math signs), not
    // the whole BidiMirroring.txt.
    u32 mirroredCodepoint(u32 codepoint) noexcept;

    // Byte offset of the editing cluster boundary after `offset`: one decoded
    // code point plus any following extending code points (combining marks,
    // ZWJ, variation selectors), because a caret must never split a grapheme
    // or a UTF-8 sequence. Clamped to text.length(); malformed bytes count as
    // one-byte clusters, like every decoder in mol/text.
    u32 nextClusterBoundary(stl::StringView text, u32 offset) noexcept;

    // The code point at `offset` and the byte length of its UTF-8 sequence.
    // Malformed or truncated input advances one byte and reports that byte, the
    // same rule the shapers use, so iteration always terminates. Returns 0 past
    // the end.
    size_t utf8Decode(stl::StringView text, size_t offset, u32& codepoint) noexcept;

    // Byte offset of the editing cluster boundary before `offset`. When
    // `offset` is not itself a boundary the result is the last boundary at or
    // before it, so the caller can never cut a code point in half.
    u32 prevClusterBoundary(stl::StringView text, u32 offset) noexcept;

    // "No shaped glyph id": the value a backend without a shaper leaves in
    // Glyph::glyph, and the value rasterize() reads as "use the code point".
    // Pango uses the same bit pattern for PANGO_GLYPH_INVALID_INPUT, which means
    // the same thing for ink: there is no glyph for this entry.
    inline constexpr u32 noGlyphId = 0xFFFFFFFFu;

    // One shaped glyph. The stub has one glyph per decoded code point, hence one
    // entry per code point and `cluster == index` for LTR text. Byte offsets are
    // u32, so a single run must stay below 4 GiB.
    //
    // `glyph` is the shaped identity: the font's own glyph index, which is what a
    // shaping engine produces for a joined form, a ligature or a composed mark.
    // `codepoint` is the source code point of the cluster and cannot express any
    // of those, so ink drawn from it is the isolated form (B4). The id is
    // face-relative: only the backend and face that shaped the run may rasterize
    // it. A backend without a shaper leaves `noGlyphId` and rasterize() falls
    // back to the code point, which keeps the stub and sdl_ttf behaviour exactly
    // as it was.
    //
    // `glyph` and `level` are last and defaulted so a pre-B4 five-field
    // aggregate initializer (`Glyph{codepoint, byteOffset, cluster, x, advance}`)
    // keeps its meaning and gets `noGlyphId` and level 0 for free; a shaper must
    // stamp the id explicitly.
    struct Glyph {
        u32 codepoint;         // decoded code point; a malformed byte maps to itself
        u32 byteOffset;        // offset of the glyph's first byte in the shaped text
        u32 cluster;           // cluster index; equal indices belong to one cluster
        f32 x;                 // glyph origin relative to the run origin, px
        f32 advance;           // pen advance, px (8 in the stub)
        u32 glyph = noGlyphId; // shaped glyph id, or noGlyphId (see above)
        // UAX#9 embedding level this glyph was shaped at (B6). Odd is RTL. The
        // shaped run is in visual order, so the level is what caret placement
        // and mirroring tests read: it is the shaper's own item level for Pango
        // and the resolved level for the backends without a shaper. Zero for a
        // backend that does not run bidi (DirectWrite today).
        u32 level = 0;
    };

    // A shaped run. Non-owning: `glyphs` points into the caller's storage passed
    // to TextBackend::shape; this struct never allocates or frees. Width, ascent,
    // descent and clusters always describe the whole text even when the caller's
    // glyph buffer was too small (then `truncated` is true and `glyphs` holds a
    // prefix).
    struct ShapedText {
        const Glyph* glyphs;
        size_t count;
        f32 width;
        f32 ascent;
        f32 descent;
        size_t clusters;
        bool truncated;
        // How many of `glyphs` come from a face with color glyphs (COLR/CPAL,
        // CBDT/CBLC, sbix). The raster module reads it to decide between the A8
        // path and rasterizeColor(). A single-face backend sets it when its face
        // is a color font; the font chain counts the glyphs of color faces.
        size_t colorGlyphs = 0;
    };

    // Applies the line algorithm and L4 to a logical run in place: `glyphs`
    // holds one entry per code point in logical order (`codepoint`,
    // `byteOffset`, `cluster` already set), `baseLevel` comes from
    // bidiParagraphLevel(). On return every glyph carries its resolved
    // `level`, the array is in visual order, `x` is the cumulative pen position
    // in that order, and a codepoint at an odd level with a mirror is replaced
    // by its mirrored codepoint. Clusters (equal `cluster`) keep their internal
    // logical order, so a base and its marks stay together. Used by the
    // backends without a shaper (stub, sdl_ttf); Pango takes its levels from
    // itemize and only needs lineVisualOrder/reorderLine. Allocation-free.
    void bidiGlyphs(Glyph* glyphs, size_t count, u8 baseLevel) noexcept;

    // A laid-out line as byte offsets into the source text: [begin, end).
    // Delimiter spaces at a line break belong to neither line; spaces inside a
    // line are part of the span.
    struct LineSpan {
        u32 begin;
        u32 end;
    };

    // Result of TextBackend::breakLines. `count` and `height` describe the whole
    // text; `stored` spans were written into the caller's buffer.
    struct LineLayout {
        size_t count;
        size_t stored;
        f32 height;
        bool truncated;
    };

    // Whole-pixel extent of the A8/RGB coverage mask for `shaped`:
    // ceil(width) x ceil(ascent + descent). Both dimensions are integral, so
    // they can be cast to i32 for TextBackend::rasterize(); rounding the height
    // up matters at fractional DPI scales, where flooring the line box cuts the
    // bottom row of a descender.
    inline Size coverageSize(const ShapedText& shaped) noexcept {
        f32 width = static_cast<f32>(static_cast<i32>(shaped.width));

        if (width < shaped.width) {
            width += 1.0f;
        }

        f32 height = static_cast<f32>(static_cast<i32>(shaped.ascent + shaped.descent));

        if (height < shaped.ascent + shaped.descent) {
            height += 1.0f;
        }

        return Size{width, height};
    }

    // A text backend: font matching, shaping, rasterization and metrics.
    //
    // All methods are deterministic and allocation-free. A backend neither owns
    // the text nor the output buffers; every array it fills is caller-provided.
    class TextBackend {
    public:
        virtual ~TextBackend() noexcept;

        // False when the platform face could not be opened (missing font, no
        // display, library not compiled in). A chain skips such a backend, and
        // lastErrorStep says which step failed.
        virtual bool valid() const noexcept {
            return true;
        }

        virtual stl::StringView lastErrorStep() const noexcept {
            return stl::StringView();
        }

        // True when this backend can serve `family`. An empty family means "the
        // default family"; a fallback backend may claim every name.
        virtual bool match(stl::StringView family) const noexcept = 0;

        // Shapes `text` into `glyphs[0..capacity)`. The returned run always
        // carries the width, ascent, descent and cluster count of the whole text;
        // `count` is the number of glyphs actually stored and `truncated` says
        // whether the buffer was too small. Calling shape(text, style) without a
        // glyph buffer is the measure-only form: the caller reads width and the
        // vertical metrics and ignores `truncated`.
        //
        // A backend with a shaper stamps Glyph::glyph with the font's glyph id;
        // glyphs stay in visual order and `byteOffset`/`cluster` stay logical, so
        // an RTL run and a ligature keep their source offsets. Glyph::level is
        // the UAX#9 embedding level of the glyph: Pango takes it from its item
        // levels, and the backends without a shaper resolve it with bidiGlyphs()
        // (which also reorders and mirrors them). A backend that does not run
        // bidi leaves 0. A ligature, a joined lam-alef pair or a composed mark
        // yields fewer glyphs than code points at the same width; `clusters`
        // remains the whole-run glyph slot count a caller may need.
        virtual ShapedText shape(stl::StringView text, TextStyle style, Glyph* glyphs = nullptr, size_t capacity = 0) const noexcept = 0;

        // Writes an A8 coverage mask for `shaped` at `origin`: one byte per
        // pixel, `width * height` pixels, `stride` bytes per row (stride may
        // exceed width; padding bytes are never written). 0 means no ink and 255
        // full ink. The backend fills every pixel of the mask, so the caller does
        // not have to clear it first, and it never reads the previous contents.
        // The mask is caller-owned; nothing is allocated or retained.
        //
        // Ink comes from `shaped.glyphs[i].glyph` when that id is set, and from
        // `codepoint` only when it is `noGlyphId` (or when the backend cannot
        // load the id). Joined forms and ligatures therefore paint their shaped
        // outlines; the fallback keeps runs shaped by a backend without a shaper
        // exactly as they were. A run is only meaningful to the backend that
        // shaped it: glyph ids belong to that face.
        //
        // Returns false and writes nothing when the mask is null, the extent is
        // non-positive, stride < width, or the run has no glyphs.
        virtual bool rasterize(const ShapedText& shaped, Point origin, u8* mask, i32 width, i32 height, i32 stride) const noexcept = 0;

        // Optional RGB subpixel coverage mask: three bytes per pixel (red,
        // green, blue channel coverage, each 0..255) with `stride` bytes per
        // row. `stride` may exceed width * 3 and padding bytes are never
        // written. The raster module prefers this over rasterize() when the
        // backend returns true, so a platform with ClearType-style rendering
        // keeps the color fringes that make the same palette look as saturated
        // as native editors. The default returns false and writes nothing, so
        // grayscale backends need no change.
        //
        // Returns false and writes nothing when the mask is null, the extent is
        // non-positive, stride < width * 3, the run has no glyphs, or the
        // backend has no subpixel renderer.
        virtual bool rasterizeSubpixel(const ShapedText& shaped, Point origin, u8* mask, i32 width, i32 height, i32 stride) const noexcept;

        // Fixed metrics for a style. The stub returns stubTextMetrics for every
        // style.
        virtual TextMetrics metrics(TextStyle style) const noexcept = 0;

        // True when the face behind this backend has a glyph for `codepoint`.
        // The stub claims everything it is asked for; a real face answers from
        // its cmap (FT_Get_Char_Index, IDWriteFontFace::GetGlyphIndices). The
        // font chain uses it to pick the face for each cluster; a single-face
        // app can ignore it.
        virtual bool covers(u32 codepoint) const noexcept;

        // True when the face carries color glyphs. A backend that reports true
        // must implement rasterizeColor().
        virtual bool hasColor() const noexcept;

        // Draws the whole run into a premultiplied RGBA8 buffer, for runs that
        // contain color glyphs: monochrome glyphs are tinted with textColor,
        // color glyphs keep their palette/bitmap colors. Every pixel of the
        // buffer is written (padding bytes are not). The default implementation
        // returns false: a monochrome backend has nothing to say here, and the
        // raster module only asks when ShapedText::colorGlyphs is non-zero.
        virtual bool rasterizeColor(const ShapedText& shaped, Point origin, Color textColor, u8* rgba, i32 width, i32 height, i32 stride) const noexcept;

        // Width of `text` as greedy line breaking sees it. The default is one
        // nominal advance (metrics(style).advance) per code point, which is exact
        // for the fixed-width stub and only an average for a proportional face.
        // A proportional backend overrides it with the real advances of the
        // glyphs it would shape, so breakLines() lands on the shaped width
        // instead of that average. It is allocation-free and deterministic, and
        // it is not part of the measure() == shape().width invariant.
        virtual f32 lineAdvance(stl::StringView text, TextStyle style) const noexcept;

        // Shaped width of the whole text, without storing glyphs.
        f32 measure(stl::StringView text, TextStyle style) const noexcept;

        // Deterministic greedy line breaking with the break opportunities of
        // UAX#14 that the widgets need:
        //
        //  - a break is allowed after a run of ASCII spaces (U+0020) and after a
        //    zero width space (U+200B), and after a hyphen or dash (U+002D,
        //    U+00AD, U+2010..U+2015, U+2E17), but never *before* a hyphen;
        //  - NBSP, the figure and narrow NBSP, the word joiner and U+FEFF glue
        //    their neighbours: no opportunity on either side;
        //  - opening punctuation (brackets, guillemets, opening quotes) is never
        //    left at the end of a line and closing punctuation (brackets,
        //    guillemets, quotes, comma, full stop, ellipsis, CJK stops) never
        //    starts one;
        //  - a base and its combining marks (Mn/Me), variation selectors and
        //    emoji modifiers are one cluster, as is a whole ZWJ sequence, so no
        //    line starts with an extending code point and no ZWJ sequence is cut;
        //  - glue characters do not break, but a word with no opportunity at all
        //    is still split when it is wider than the line (a line always takes
        //    at least one cluster, so even maxWidth <= 0 terminates with one
        //    cluster per line).
        //
        // A forced split cuts on a cluster boundary and keeps a closer or a
        // hyphen on the preceding line, so "base + marks" is never separated and
        // a line never starts with a closer. A delimiter space and the marks
        // that follow it belong to neither line: the next line starts at the
        // first cluster after the run. Tabs, newlines and all other bytes are
        // ordinary characters. There is no hyphenation, no dictionary and no
        // locale rule; the rules above are the pairwise subset of UAX#14, not
        // the full table (numbers, Indic and Thai dictionaries are out of scope).
        //
        // Empty or all-space text is one empty line {0, 0}. Spans are written in
        // order into `spans[0..capacity)`; the returned count and height always
        // cover the whole text. Widths are measured with TextMetrics::advance per
        // code point, so a backend that overrides lineAdvance() measures its
        // own advances (sdl_ttf does, bit-identical to measure()) and every
        // other backend still breaks approximately.
        LineLayout breakLines(stl::StringView text, TextStyle style, f32 maxWidth, LineSpan* spans = nullptr, size_t capacity = 0) const noexcept;

        // Total number of lines for the same layout, without a span buffer.
        size_t lineCount(stl::StringView text, TextStyle style, f32 maxWidth) const noexcept;

        // Total layout height of the same lines: lineCount * lineHeight.
        f32 textHeight(stl::StringView text, TextStyle style, f32 maxWidth) const noexcept;
    };

    // The deterministic M0 backend: every character is an 8 px box, no font
    // files, no hinting, no kerning, no locale. It matches every family so it can
    // terminate a backend chain as the final fallback.
    class StubTextBackend final: public TextBackend {
    public:
        bool match(stl::StringView family) const noexcept override;

        ShapedText shape(stl::StringView text, TextStyle style, Glyph* glyphs = nullptr, size_t capacity = 0) const noexcept override;

        bool rasterize(const ShapedText& shaped, Point origin, u8* mask, i32 width, i32 height, i32 stride) const noexcept override;

        TextMetrics metrics(TextStyle style) const noexcept override;
    };

    // The platform's own backend for one face: DirectWrite on Windows, the
    // fontconfig/SDL_ttf one elsewhere. Allocated from `pool`, which owns it. A
    // backend that could not open the face reports valid() == false.
    TextBackend* createTextBackend(stl::ObjPool* pool, stl::StringView fontPath);
}
