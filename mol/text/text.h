#pragma once

#include <std/str/view.h>
#include <std/sys/types.h>

#include <mol/paint/geom.h>

namespace cx {
    // A typed text style. M0 has no CSS-like string maps, no font files and no
    // locale: the style carries only the nominal em size. The deterministic stub
    // ignores it on purpose, so its output is identical on every host.
    struct TextStyle {
        f32 size;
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

    // Byte offset of the editing cluster boundary after `offset`: one decoded
    // code point plus any following extending code points (combining marks,
    // ZWJ, variation selectors), because a caret must never split a grapheme
    // or a UTF-8 sequence. Clamped to text.length(); malformed bytes count as
    // one-byte clusters, like every decoder in mol/text.
    u32 nextClusterBoundary(stl::StringView text, u32 offset) noexcept;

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
    // cluster per glyph and `cluster == index`. Byte offsets are u32, so a single
    // run must stay below 4 GiB.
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
    // The field is last and defaulted so a pre-B4 five-field aggregate
    // initializer (`Glyph{codepoint, byteOffset, cluster, x, advance}`) keeps its
    // meaning and gets `noGlyphId` for free; a shaper must stamp the id
    // explicitly.
    struct Glyph {
        u32 codepoint;         // decoded code point; a malformed byte maps to itself
        u32 byteOffset;        // offset of the glyph's first byte in the shaped text
        u32 cluster;           // cluster index; equal indices belong to one cluster
        f32 x;                 // glyph origin relative to the run origin, px
        f32 advance;           // pen advance, px (8 in the stub)
        u32 glyph = noGlyphId; // shaped glyph id, or noGlyphId (see above)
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
    };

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

    // Whole-pixel extent of the A8 coverage mask for `shaped`:
    // ceil(width) x (ascent + descent). The values are integral, so they can be
    // cast to i32 for TextBackend::rasterize.
    inline Size coverageSize(const ShapedText& shaped) noexcept {
        f32 width = static_cast<f32>(static_cast<i32>(shaped.width));

        if (width < shaped.width) {
            width += 1.0f;
        }

        return Size{width, shaped.ascent + shaped.descent};
    }

    // A text backend: font matching, shaping, rasterization and metrics.
    //
    // All methods are deterministic and allocation-free. A backend neither owns
    // the text nor the output buffers; every array it fills is caller-provided.
    class TextBackend {
    public:
        virtual ~TextBackend() noexcept;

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
        // an RTL run and a ligature keep their source offsets. A ligature, a
        // joined lam-alef pair or a composed mark yields fewer glyphs than code
        // points at the same width; `clusters` remains the whole-run glyph slot
        // count a caller may need.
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

        // Fixed metrics for a style. The stub returns stubTextMetrics for every
        // style.
        virtual TextMetrics metrics(TextStyle style) const noexcept = 0;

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
}
