#include <mol/text/sdl_ttf/embedded_font.h>
#include <mol/text/sdl_ttf/ttf.h>

#include <stdio.h>

#include <std/tst/ut.h>

using namespace stl;

namespace {
    bool haveRealBackend() {
        return cx::SdlTtfBackend::available();
    }

    // One shared font-backed instance for the read-only metric/shape tests. A
    // fresh instance per test would reload the font file for no benefit; tests
    // that need an independent atlas create their own backend.
    cx::SdlTtfBackend& sharedBackend() {
        static cx::SdlTtfBackend backend;

        return backend;
    }

    void fillBytes(u8* data, size_t size, u8 value) {
        for (size_t i = 0; i < size; ++i) {
            data[i] = value;
        }
    }

    size_t countNotEqual(const u8* data, size_t size, u8 value) {
        size_t count = 0;

        for (size_t i = 0; i < size; ++i) {
            if (data[i] != value) {
                ++count;
            }
        }

        return count;
    }

    size_t countEqual(const u8* data, size_t size, u8 value) {
        size_t count = 0;

        for (size_t i = 0; i < size; ++i) {
            if (data[i] == value) {
                ++count;
            }
        }

        return count;
    }

    bool sameBytes(const u8* left, const u8* right, size_t size) {
        for (size_t i = 0; i < size; ++i) {
            if (left[i] != right[i]) {
                return false;
            }
        }

        return true;
    }

    // True when every inked column of `text` lies left of `maxWidth`: the run is
    // shaped and rasterized into a mask wider than the run, so coverage that
    // crosses the limit is visible instead of clipped away. Exact advances keep
    // the ink inside the line box; a nominal advance does not.
    bool inkFitsWithin(const cx::TextBackend& backend, StringView text, cx::TextStyle style, cx::f32 maxWidth) {
        cx::Glyph glyphs[64];
        const cx::ShapedText shaped = backend.shape(text, style, glyphs, 64);

        if (shaped.count == 0 || shaped.truncated) {
            return false;
        }

        const cx::Size extent = cx::coverageSize(shaped);
        const i32 width = static_cast<i32>(extent.w);
        const i32 height = static_cast<i32>(extent.h);

        if (width <= 0 || height <= 0 || width > 1024 || height > 64) {
            return false;
        }

        static u8 mask[1024 * 64];

        fillBytes(mask, sizeof(mask), static_cast<u8>(0));

        if (!backend.rasterize(shaped, cx::Point{0.0f, 0.0f}, mask, width, height, width)) {
            return false;
        }

        i32 limit = static_cast<i32>(maxWidth);

        if (static_cast<cx::f32>(limit) < maxWidth) {
            ++limit;
        }

        for (i32 y = 0; y < height; ++y) {
            const u8* row = mask + static_cast<size_t>(y) * static_cast<size_t>(width);

            for (i32 x = limit; x < width; ++x) {
                if (row[x] != 0) {
                    return false;
                }
            }
        }

        return true;
    }

    // FNV-1a 32 over a byte range: the identity the backend and the generated
    // blob use, recomputed here so a wrong embed cannot agree with itself.
    u32 fnv1a32(const u8* data, size_t size) {
        u32 hash = 2166136261u;

        for (size_t i = 0; i < size; ++i) {
            hash = (hash ^ static_cast<u32>(data[i])) * 16777619u;
        }

        return hash;
    }

    // A StringView is not NUL-terminated in general; fopen wants a C string.
    bool makePath(const StringView view, char* out, size_t capacity) {
        if (view.length() + 1 > capacity) {
            return false;
        }

        for (size_t i = 0; i < view.length(); ++i) {
            out[i] = static_cast<char>(view[i]);
        }

        out[view.length()] = '\0';
        return true;
    }

    enum class FileCompare {
        Unreadable,
        Same,
        Differs,
    };

    // Streams a file against the blob in 4 KiB chunks: byte equality without a
    // second copy of the font in the test binary's heap and without a fixture.
    FileCompare compareFile(const StringView path, const cx::FontBlob& blob) {
        char name[1024];

        if (!makePath(path, name, sizeof(name))) {
            return FileCompare::Unreadable;
        }

        FILE* file = fopen(name, "rb");

        if (file == nullptr) {
            return FileCompare::Unreadable;
        }

        u8 chunk[4096];
        size_t offset = 0;
        FileCompare result = FileCompare::Same;

        while (true) {
            const size_t read = fread(chunk, 1, sizeof(chunk), file);

            if (read == 0) {
                break;
            }
            if (offset + read > blob.size || !sameBytes(blob.data + offset, chunk, read)) {
                result = FileCompare::Differs;
                break;
            }

            offset += read;
        }

        if (result == FileCompare::Same) {
            if (offset != blob.size || !feof(file)) {
                result = FileCompare::Differs;
            }
        }

        fclose(file);
        return result;
    }

    // FreeType renders a blended A8 mask, so a round glyph must have partially
    // covered edge pixels: a 1-bit raster would have distinct <= 2 and mid == 0.
    struct CoverageCounts {
        size_t zero = 0;
        size_t mid = 0;
        size_t full = 0;
        size_t distinct = 0;
        u8 highest = 0;
    };

    CoverageCounts coverageCounts(const u8* mask, size_t pixels) {
        CoverageCounts counts;
        bool seen[256] = {};

        for (size_t i = 0; i < pixels; ++i) {
            const u8 value = mask[i];

            if (value == 0) {
                ++counts.zero;
            } else if (value == 255) {
                ++counts.full;
            } else {
                ++counts.mid;
            }

            if (!seen[value]) {
                seen[value] = true;
                ++counts.distinct;
            }

            if (value > counts.highest) {
                counts.highest = value;
            }
        }

        return counts;
    }
}

STD_TEST_SUITE(TextSdlTtf) {
    STD_TEST(AvailableMatchesCompileGuard) {
        STD_INSIST(cx::SdlTtfBackend::available() == cx::sdlTtfCompiledIn);
        STD_INSIST(!cx::SdlTtfBackend::defaultFontPath().empty());

        if (haveRealBackend()) {
            STD_INSIST(sharedBackend().valid());
        } else {
            STD_INSIST(!sharedBackend().valid());
        }
    }

    STD_TEST(MatchClaimsDefaultAndSansFamilies) {
        if (!haveRealBackend()) {
            STD_INSIST(!sharedBackend().match(u8""));
            return;
        }

        STD_INSIST(sharedBackend().match(u8""));
        STD_INSIST(sharedBackend().match(u8"DejaVu Sans"));
        STD_INSIST(sharedBackend().match(u8"dejavu sans"));
        STD_INSIST(sharedBackend().match(u8"DejaVuSans"));
        STD_INSIST(sharedBackend().match(u8"sans-serif"));
        STD_INSIST(sharedBackend().match(u8"sans"));
        STD_INSIST(sharedBackend().match(u8"default"));
        STD_INSIST(!sharedBackend().match(u8"DejaVu Serif"));
        STD_INSIST(!sharedBackend().match(u8"Comic Sans MS"));
    }

    STD_TEST(MetricsArePositiveAndMonotonicInPixelSize) {
        if (!haveRealBackend()) {
            return;
        }

        const cx::TextMetrics small = sharedBackend().metrics(cx::TextStyle{8.0f});
        const cx::TextMetrics medium = sharedBackend().metrics(cx::TextStyle{16.0f});
        const cx::TextMetrics large = sharedBackend().metrics(cx::TextStyle{32.0f});

        STD_INSIST(small.advance > 0.0f);
        STD_INSIST(medium.advance > 0.0f);
        STD_INSIST(large.advance > 0.0f);

        STD_INSIST(small.ascent > 0.0f);
        STD_INSIST(small.descent > 0.0f);
        STD_INSIST(small.lineHeight > 0.0f);

        // Sane proportions for any normal sans face: the ascent covers roughly
        // two thirds of the em, the descent stays within it, and the line box is
        // at least ascent + descent.
        STD_INSIST(medium.ascent > 8.0f);
        STD_INSIST(medium.ascent < 40.0f);
        STD_INSIST(medium.descent > 0.0f);
        STD_INSIST(medium.descent <= 16.0f);
        STD_INSIST(medium.ascent > medium.descent);
        STD_INSIST(medium.lineHeight + 0.01f >= medium.ascent + medium.descent);

        STD_INSIST(small.ascent < medium.ascent);
        STD_INSIST(medium.ascent < large.ascent);
        STD_INSIST(small.descent < medium.descent);
        STD_INSIST(medium.descent < large.descent);
        STD_INSIST(small.lineHeight < medium.lineHeight);
        STD_INSIST(medium.lineHeight < large.lineHeight);
        STD_INSIST(small.advance < medium.advance);
        STD_INSIST(medium.advance < large.advance);
    }

    STD_TEST(ShapeAdvanceMatchesMeasure) {
        if (!haveRealBackend()) {
            return;
        }

        const u8 text[] = u8"Hello, world";
        const cx::TextStyle style{16.0f};
        cx::Glyph glyphs[32];
        const cx::ShapedText shaped = sharedBackend().shape(text, style, glyphs, 32);

        STD_INSIST(shaped.glyphs == glyphs);
        STD_INSIST(shaped.count == 12);
        STD_INSIST(shaped.clusters == 12);
        STD_INSIST(!shaped.truncated);
        STD_INSIST(shaped.width > 0.0f);
        STD_INSIST(shaped.ascent > 0.0f);
        STD_INSIST(shaped.descent > 0.0f);
        STD_INSIST(shaped.width == sharedBackend().measure(text, style));

        STD_INSIST(glyphs[0].x == 0.0f);
        STD_INSIST(glyphs[0].byteOffset == 0);

        for (size_t i = 0; i < shaped.count; ++i) {
            STD_INSIST(glyphs[i].cluster == i);
            STD_INSIST(glyphs[i].advance > 0.0f);
            STD_INSIST(glyphs[i].x >= 0.0f);
        }

        // The last pen position is the run width: advancing every glyph lands
        // exactly on the width that measure() reports.
        const cx::Glyph& last = glyphs[shaped.count - 1];
        STD_INSIST(last.x + last.advance == shaped.width);

        cx::ShapedText cut = sharedBackend().shape(text, style, glyphs, 4);
        STD_INSIST(cut.glyphs == glyphs);
        STD_INSIST(cut.count == 4);
        STD_INSIST(cut.truncated);
        STD_INSIST(cut.clusters == 12);
        STD_INSIST(cut.width == shaped.width);

        // Malformed bytes shape as one glyph per byte, exactly like the stub, so
        // arbitrary input can never crash or loop.
        const u8 malformed[1] = {static_cast<u8>(0xF0)};
        cx::Glyph badGlyph[2];
        const cx::ShapedText bad = sharedBackend().shape(StringView(malformed, 1), style, badGlyph, 2);

        STD_INSIST(bad.count == 1);
        STD_INSIST(bad.clusters == 1);
        STD_INSIST(badGlyph[0].codepoint == 0xF0);
    }

    STD_TEST(RasterizeIsByteIdenticalAcrossCalls) {
        if (!haveRealBackend()) {
            return;
        }

        const u8 text[] = u8"Hello, 世界";
        cx::Glyph glyphs[32];
        const cx::ShapedText shaped = sharedBackend().shape(text, cx::TextStyle{18.0f}, glyphs, 32);
        const cx::Size extent = cx::coverageSize(shaped);
        const i32 width = static_cast<i32>(extent.w);
        const i32 height = static_cast<i32>(extent.h);

        STD_INSIST(width > 0);
        STD_INSIST(height > 0);
        STD_INSIST(width <= 192);
        STD_INSIST(height <= 64);

        const i32 stride = width + 8;
        u8 first[192 * 64];
        u8 second[192 * 64];
        const u8 sentinel = static_cast<u8>(0xCD);

        fillBytes(first, sizeof(first), sentinel);
        fillBytes(second, sizeof(second), sentinel);

        STD_INSIST(sharedBackend().rasterize(shaped, cx::Point{0.0f, 0.0f}, first, width, height, stride));
        STD_INSIST(sharedBackend().rasterize(shaped, cx::Point{0.0f, 0.0f}, second, width, height, stride));

        STD_INSIST(sameBytes(first, second, static_cast<size_t>(stride) * static_cast<size_t>(height)));

        // Padding after every row keeps the caller's bytes: only [0, width) is
        // written by the backend.
        for (i32 y = 0; y < height; ++y) {
            for (i32 x = width; x < stride; ++x) {
                STD_INSIST(first[static_cast<size_t>(y) * static_cast<size_t>(stride) + static_cast<size_t>(x)] == sentinel);
            }
        }

        // The glyphs are not empty: a normal string at a normal size inks some
        // pixels, and the mask was cleared everywhere else.
        STD_INSIST(countNotEqual(first, static_cast<size_t>(width) * static_cast<size_t>(height), static_cast<u8>(0)) > 0);
    }

    // The antialiasing property shared with the DirectWrite suite: SDL_ttf hands
    // FreeType's blended A8 coverage through unchanged, so a curved glyph has
    // intermediate levels, not just 0/255.
    STD_TEST(RasterizeHasGrayscaleCoverage) {
        if (!haveRealBackend()) {
            return;
        }

        const u8* texts[3] = {u8"o", u8"e", u8"S"};

        for (size_t which = 0; which < 3; ++which) {
            cx::Glyph glyphs[8];
            const cx::ShapedText shaped = sharedBackend().shape(StringView(texts[which], 1), cx::TextStyle{20.0f}, glyphs, 8);
            const cx::Size extent = cx::coverageSize(shaped);
            const i32 width = static_cast<i32>(extent.w);
            const i32 height = static_cast<i32>(extent.h);

            STD_INSIST(shaped.count == 1);
            STD_INSIST(width > 0 && height > 0);
            STD_INSIST(width <= 192);
            STD_INSIST(height <= 64);

            u8 mask[192 * 64];
            fillBytes(mask, sizeof(mask), static_cast<u8>(0xCD));
            STD_INSIST(sharedBackend().rasterize(shaped, cx::Point{0.0f, 0.0f}, mask, width, height, width));

            const CoverageCounts counts = coverageCounts(mask, static_cast<size_t>(width) * static_cast<size_t>(height));
            STD_INSIST(counts.mid > 0);
            STD_INSIST(counts.zero > 0);
            STD_INSIST(counts.full > 0);
            STD_INSIST(counts.distinct >= 3);
            STD_INSIST(counts.highest >= 250);
        }
    }

    STD_TEST(RasterizeFillsEveryMaskPixel) {
        if (!haveRealBackend()) {
            return;
        }

        // Spaces have glyphs but no ink, so a correct rasterize leaves zeros in
        // every pixel it owns (and the sentinel nowhere).
        cx::Glyph glyphs[8];
        const cx::ShapedText shaped = sharedBackend().shape(u8"   ", cx::TextStyle{16.0f}, glyphs, 8);
        STD_INSIST(shaped.count == 3);

        const cx::Size extent = cx::coverageSize(shaped);
        const i32 width = static_cast<i32>(extent.w);
        const i32 height = static_cast<i32>(extent.h);

        STD_INSIST(width > 0);
        STD_INSIST(height > 0);
        STD_INSIST(width <= 192);
        STD_INSIST(height <= 64);

        u8 mask[192 * 64];
        const u8 sentinel = static_cast<u8>(0xFF);

        fillBytes(mask, sizeof(mask), sentinel);
        STD_INSIST(sharedBackend().rasterize(shaped, cx::Point{0.0f, 0.0f}, mask, width, height, width));
        STD_INSIST(countEqual(mask, static_cast<size_t>(width) * static_cast<size_t>(height), static_cast<u8>(0)) == static_cast<size_t>(width) * static_cast<size_t>(height));
    }

    STD_TEST(RasterizeClipsAtMaskEdges) {
        if (!haveRealBackend()) {
            return;
        }

        constexpr i32 width = 96;
        constexpr i32 height = 64;
        constexpr i32 stride = 104;
        constexpr size_t offset = 256;
        constexpr size_t total = 8192;

        u8 buffer[total];
        const u8 sentinel = static_cast<u8>(0xC3);

        cx::Glyph glyphs[4];
        const cx::ShapedText shaped = sharedBackend().shape(u8"W", cx::TextStyle{32.0f}, glyphs, 4);
        STD_INSIST(shaped.count == 1);

        // Entirely outside the mask: nothing in the owned region may change.
        fillBytes(buffer, total, sentinel);
        STD_INSIST(sharedBackend().rasterize(shaped, cx::Point{-1000.0f, -1000.0f}, buffer + offset, width, height, stride));
        STD_INSIST(countEqual(buffer, offset, sentinel) == offset);
        STD_INSIST(countEqual(buffer + offset + static_cast<size_t>(stride) * height, total - offset - static_cast<size_t>(stride) * height, sentinel) == total - offset - static_cast<size_t>(stride) * height);

        size_t ink = 0;

        for (i32 y = 0; y < height; ++y) {
            ink += countNotEqual(buffer + offset + static_cast<size_t>(y) * static_cast<size_t>(stride), static_cast<size_t>(width), static_cast<u8>(0));
        }

        STD_INSIST(ink == 0);

        // Partially outside: ink is clipped to the mask, the guard bytes around
        // the mask and the row padding stay untouched.
        fillBytes(buffer, total, sentinel);
        STD_INSIST(sharedBackend().rasterize(shaped, cx::Point{-6.0f, -4.0f}, buffer + offset, width, height, stride));
        STD_INSIST(countEqual(buffer, offset, sentinel) == offset);
        STD_INSIST(countEqual(buffer + offset + static_cast<size_t>(stride) * height, total - offset - static_cast<size_t>(stride) * height, sentinel) == total - offset - static_cast<size_t>(stride) * height);

        for (i32 y = 0; y < height; ++y) {
            const u8* row = buffer + offset + static_cast<size_t>(y) * static_cast<size_t>(stride);

            for (i32 x = width; x < stride; ++x) {
                STD_INSIST(row[x] == sentinel);
            }
        }

        ink = 0;

        for (i32 y = 0; y < height; ++y) {
            ink += countNotEqual(buffer + offset + static_cast<size_t>(y) * static_cast<size_t>(stride), static_cast<size_t>(width), static_cast<u8>(0));
        }

        STD_INSIST(ink > 0);
    }

    STD_TEST(RasterizeRejectsInvalidInput) {
        if (!haveRealBackend()) {
            return;
        }

        cx::Glyph glyphs[8];
        const cx::ShapedText shaped = sharedBackend().shape(u8"W", cx::TextStyle{16.0f}, glyphs, 8);
        const cx::ShapedText empty = sharedBackend().shape(u8"W", cx::TextStyle{16.0f});

        u8 mask[64 * 32];
        const u8 sentinel = static_cast<u8>(0x5A);
        const cx::Point origin{0.0f, 0.0f};

        fillBytes(mask, sizeof(mask), sentinel);
        STD_INSIST(!sharedBackend().rasterize(shaped, origin, nullptr, 64, 32, 64));
        STD_INSIST(!sharedBackend().rasterize(shaped, origin, mask, 0, 32, 64));
        STD_INSIST(!sharedBackend().rasterize(shaped, origin, mask, 64, -1, 64));
        STD_INSIST(!sharedBackend().rasterize(shaped, origin, mask, 64, 32, 63));
        STD_INSIST(!sharedBackend().rasterize(empty, origin, mask, 64, 32, 64));
        STD_INSIST(countEqual(mask, sizeof(mask), sentinel) == sizeof(mask));
    }

    STD_TEST(MissingAndMalformedFontDegradeGracefully) {
        cx::SdlTtfBackend missing(u8"/nonexistent/cxmol/no-such-font.ttf", 16.0f);
        STD_INSIST(!missing.valid());
        STD_INSIST(!missing.match(u8""));
        STD_INSIST(!missing.match(u8"DejaVu Sans"));

        cx::Glyph glyphs[8];
        const cx::ShapedText shaped = missing.shape(u8"abc", cx::TextStyle{16.0f}, glyphs, 8);

        STD_INSIST(shaped.glyphs == glyphs);
        STD_INSIST(shaped.count == 0);
        STD_INSIST(shaped.clusters == 0);
        STD_INSIST(shaped.width == 0.0f);

        u8 mask[16 * 16];
        const u8 sentinel = static_cast<u8>(0xC7);

        fillBytes(mask, sizeof(mask), sentinel);
        STD_INSIST(!missing.rasterize(shaped, cx::Point{0.0f, 0.0f}, mask, 16, 16, 16));
        STD_INSIST(countEqual(mask, sizeof(mask), sentinel) == sizeof(mask));

        const cx::TextMetrics metrics = missing.metrics(cx::TextStyle{16.0f});
        STD_INSIST(metrics.advance == 0.0f);
        STD_INSIST(metrics.ascent == 0.0f);
        STD_INSIST(metrics.descent == 0.0f);
        STD_INSIST(metrics.lineHeight == 0.0f);

        // A file that exists but is not a font takes the same inert path. The
        // build script is always present when the suite runs from the root.
        cx::SdlTtfBackend malformed(u8"build.py", 16.0f);
        STD_INSIST(!malformed.valid());
        STD_INSIST(!malformed.match(u8"DejaVu Sans"));
        STD_INSIST(!malformed.rasterize(shaped, cx::Point{0.0f, 0.0f}, mask, 16, 16, 16));
    }

    // The inherited breakLines() measures a word as `metrics().advance` times its
    // code point count. On this proportional face the nominal advance is 'M'
    // (14 px at 16 px), so twelve 'i' (48 px of real text) were wrapped into
    // four lines at a 60 px limit. With exact advances the same text is one
    // line whose shaped width, and whose ink, stay inside the limit.
    STD_TEST(BreakLinesFitsNarrowTextOnOneLine) {
        if (!haveRealBackend()) {
            return;
        }

        const cx::TextStyle style{16.0f};
        const StringView narrow = u8"iiiiiiiiiiii";
        const cx::f32 narrowWidth = sharedBackend().measure(narrow, style);
        const cx::f32 nominal = sharedBackend().metrics(style).advance * 12.0f;
        const cx::f32 maxWidth = narrowWidth + 0.5f;

        // The face really is proportional: the nominal advance overstates this
        // text by more than 3x, which is what made the old breaking wrong.
        STD_INSIST(nominal > narrowWidth * 3.0f);

        cx::LineSpan spans[8]{};
        const cx::LineLayout layout = sharedBackend().breakLines(narrow, style, maxWidth, spans, 8);

        STD_INSIST(layout.count == 1);
        STD_INSIST(layout.stored == 1);
        STD_INSIST(spans[0].begin == 0);
        STD_INSIST(spans[0].end == 12);
        STD_INSIST(sharedBackend().measure(narrow, style) <= maxWidth);
        STD_INSIST(inkFitsWithin(sharedBackend(), narrow, style, maxWidth));

        // Same text with the line box exactly as wide as the shaped width fits
        // too; the boxes are not one-off lucky rounding.
        const cx::LineLayout exact = sharedBackend().breakLines(narrow, style, narrowWidth, spans, 8);
        STD_INSIST(exact.count == 1);
    }

    // A wide glyph is the other failure direction: the nominal 'M' advance is
    // *narrower* than 'W', so the inherited breaking put eight 16 px 'W' (128 px
    // of ink) on a 112 px line. Exact advances split at seven.
    STD_TEST(BreakLinesSplitsWideTextInsideMaxWidth) {
        if (!haveRealBackend()) {
            return;
        }

        const cx::TextStyle style{16.0f};
        const StringView wide = u8"WWWWWWWWWW";
        const StringView seven = u8"WWWWWWW";
        const cx::f32 maxWidth = sharedBackend().measure(seven, style);
        const cx::f32 nominal = sharedBackend().metrics(style).advance;

        STD_INSIST(sharedBackend().measure(u8"W", style) > nominal);

        cx::LineSpan spans[8]{};
        const cx::LineLayout layout = sharedBackend().breakLines(wide, style, maxWidth, spans, 8);

        STD_INSIST(layout.count == 2);
        STD_INSIST(layout.stored == 2);
        STD_INSIST(spans[0].begin == 0);
        STD_INSIST(spans[0].end == 7);
        STD_INSIST(spans[1].begin == 7);
        STD_INSIST(spans[1].end == 10);

        // Every stored line is inside the limit both by shaped width and by ink.
        for (size_t i = 0; i < layout.stored; ++i) {
            const StringView line = StringView(wide.data() + spans[i].begin, spans[i].end - spans[i].begin);

            STD_INSIST(sharedBackend().measure(line, style) <= maxWidth);
            STD_INSIST(inkFitsWithin(sharedBackend(), line, style, maxWidth));
        }
    }

    // The breaking width is not a parallel estimate: it is the shaped width,
    // accumulated from the same FreeType queries in the same order, so it is
    // exactly what measure() reports (kerning pairs included).
    STD_TEST(LineAdvanceMatchesTheShapedWidth) {
        if (!haveRealBackend()) {
            return;
        }

        const cx::TextStyle style{16.0f};
        const StringView samples[] = {u8"", u8" ", u8"   ", u8"AV", u8"To", u8"AVAWA", u8"Hello, world", u8"iiii", u8"WWWW", StringView(u8"Тест"), StringView(u8"iii WWW")};

        for (const StringView& sample : samples) {
            STD_INSIST(sharedBackend().lineAdvance(sample, style) == sharedBackend().measure(sample, style));
        }

        // The cache is keyed by the 26.6 size: the same text at another size is
        // its own entry and still exact.
        const cx::TextStyle small{9.0f};
        STD_INSIST(sharedBackend().lineAdvance(u8"AV To", small) == sharedBackend().measure(u8"AV To", small));
        STD_INSIST(sharedBackend().lineAdvance(u8"AV To", small) != sharedBackend().lineAdvance(u8"AV To", style));

        // A repeat after the first pass answers from the cache with the same
        // value, and does not grow the glyph atlas (lineAdvance never rasterizes).
        const u32 atlasBefore = sharedBackend().atlasGlyphs();
        STD_INSIST(sharedBackend().lineAdvance(u8"Hello, world", style) == sharedBackend().measure(u8"Hello, world", style));
        STD_INSIST(sharedBackend().atlasGlyphs() == atlasBefore);
    }

    // lineAdvance() changes the face size under the hood. It must not disturb the
    // shape()/rasterize() pairing rule: rasterize still draws the size that the
    // paired shape() stamped, not the size a later lineAdvance() asked for.
    STD_TEST(LineAdvanceKeepsTheShapeRasterizePairing) {
        if (!haveRealBackend()) {
            return;
        }

        cx::SdlTtfBackend backend;
        STD_INSIST(backend.valid());

        cx::Glyph glyphs[4];
        const cx::ShapedText shaped = backend.shape(u8"W", cx::TextStyle{20.0f}, glyphs, 4);
        const cx::Size extent = cx::coverageSize(shaped);
        const i32 width = static_cast<i32>(extent.w);
        const i32 height = static_cast<i32>(extent.h);

        STD_INSIST(width > 0 && height > 0 && width <= 192 && height <= 64);

        u8 first[192 * 64];
        u8 second[192 * 64];

        fillBytes(first, sizeof(first), static_cast<u8>(0));
        fillBytes(second, sizeof(second), static_cast<u8>(0));

        STD_INSIST(backend.rasterize(shaped, cx::Point{0.0f, 0.0f}, first, width, height, width));

        // A different size between shape() and rasterize().
        STD_INSIST(backend.lineAdvance(u8"W", cx::TextStyle{7.0f}) > 0.0f);

        STD_INSIST(backend.rasterize(shaped, cx::Point{0.0f, 0.0f}, second, width, height, width));
        STD_INSIST(sameBytes(first, second, static_cast<size_t>(width) * static_cast<size_t>(height)));
        STD_INSIST(countNotEqual(first, static_cast<size_t>(width) * static_cast<size_t>(height), static_cast<u8>(0)) > 0);
    }

    // The blob linked into libmol is the committed font, byte for byte. The hash
    // is pinned inline so a stale or truncated embed fails on every host, even
    // where the file itself is not readable (a Windows process cannot open a WSL
    // source path); the file comparison is the stronger check where it can run.
    STD_TEST(EmbeddedBlobIsTheCommittedFont) {
        const cx::FontBlob blob = cx::embeddedDejaVuSans();

        STD_INSIST(blob.data != nullptr);
        STD_INSIST(blob.size == 759720u);
        STD_INSIST(cx::embeddedDejaVuSansHash() == 0x4e78cd30u);
        STD_INSIST(fnv1a32(blob.data, blob.size) == cx::embeddedDejaVuSansHash());

        // The committed asset is a path, never a second copy of the bytes.
        STD_INSIST(!cx::SdlTtfBackend::defaultFontPath().empty());

        if (!cx::SdlTtfBackend::overrideFontPath().empty()) {
            return;
        }

        const FileCompare compared = compareFile(cx::SdlTtfBackend::defaultFontPath(), blob);

        STD_INSIST(compared != FileCompare::Differs);
#if !defined(_WIN32)
        STD_INSIST(compared == FileCompare::Same);
#endif
    }

    // An explicitly empty path selects the embedded bytes: no font file is opened
    // at all, yet the backend is valid and paints. Before the blob existed this
    // constructor was inert (FT_New_Face on an empty path fails).
    STD_TEST(EmptyFontPathLoadsTheEmbeddedBlob) {
        if (!haveRealBackend()) {
            return;
        }

        cx::SdlTtfBackend embedded{StringView()};

        STD_INSIST(embedded.valid());
        STD_INSIST(embedded.match(u8""));
        STD_INSIST(embedded.match(u8"DejaVu Sans"));

        const cx::TextStyle style{16.0f};
        const cx::TextMetrics tm = embedded.metrics(style);

        STD_INSIST(tm.lineHeight > 0.0f);
        STD_INSIST(tm.ascent > 0.0f);
        STD_INSIST(embedded.measure(u8"Hello", style) > 0.0f);

        cx::Glyph glyphs[4];
        const cx::ShapedText shaped = embedded.shape(u8"W", style, glyphs, 4);
        const cx::Size extent = cx::coverageSize(shaped);
        const i32 width = static_cast<i32>(extent.w);
        const i32 height = static_cast<i32>(extent.h);

        STD_INSIST(shaped.count == 1);
        STD_INSIST(width > 0 && height > 0 && width <= 64 && height <= 64);

        u8 mask[64 * 64];

        fillBytes(mask, sizeof(mask), static_cast<u8>(0));
        STD_INSIST(embedded.rasterize(shaped, cx::Point{0.0f, 0.0f}, mask, width, height, width));
        STD_INSIST(countNotEqual(mask, static_cast<size_t>(width) * static_cast<size_t>(height), static_cast<u8>(0)) > 0);
    }

    // The embedded bytes and the committed file are the same face, so the same
    // text shapes and rasterizes to the same A8 coverage — compared in memory,
    // never stored as an image.
    STD_TEST(EmbeddedRenderingMatchesTheFileRendering) {
        if (!haveRealBackend() || !cx::SdlTtfBackend::overrideFontPath().empty()) {
            return;
        }

        cx::SdlTtfBackend embedded{StringView()};

        STD_INSIST(embedded.valid());

        cx::SdlTtfBackend file(cx::SdlTtfBackend::defaultFontPath());

        if (!file.valid()) {
            // The committed file is not readable from this process (the Windows
            // cross run): the embedded blob is the only source there.
            return;
        }

        const StringView samples[] = {u8"Hello, world", u8"iiii WWWW", u8"AVATAR To", StringView(u8"Тест"), StringView(u8"Hello, 世界")};
        const cx::TextStyle styles[] = {cx::TextStyle{16.0f}, cx::TextStyle{24.0f}};
        static u8 embeddedMask[512 * 64];
        static u8 fileMask[512 * 64];

        for (const cx::TextStyle style : styles) {
            for (const StringView& sample : samples) {
                cx::Glyph embeddedGlyphs[64];
                cx::Glyph fileGlyphs[64];
                const cx::ShapedText a = embedded.shape(sample, style, embeddedGlyphs, 64);
                const cx::ShapedText b = file.shape(sample, style, fileGlyphs, 64);

                STD_INSIST(a.count > 0);
                STD_INSIST(a.count == b.count);
                STD_INSIST(!a.truncated && !b.truncated);
                STD_INSIST(a.width == b.width);
                STD_INSIST(a.ascent == b.ascent);
                STD_INSIST(a.descent == b.descent);

                const cx::Size extent = cx::coverageSize(a);
                const i32 width = static_cast<i32>(extent.w);
                const i32 height = static_cast<i32>(extent.h);

                STD_INSIST(width > 0 && height > 0 && width <= 512 && height <= 64);

                fillBytes(embeddedMask, sizeof(embeddedMask), static_cast<u8>(0));
                fillBytes(fileMask, sizeof(fileMask), static_cast<u8>(0));

                STD_INSIST(embedded.rasterize(a, cx::Point{0.0f, 0.0f}, embeddedMask, width, height, width));
                STD_INSIST(file.rasterize(b, cx::Point{0.0f, 0.0f}, fileMask, width, height, width));
                STD_INSIST(sameBytes(embeddedMask, fileMask, static_cast<size_t>(width) * static_cast<size_t>(height)));
                STD_INSIST(countNotEqual(embeddedMask, static_cast<size_t>(width) * static_cast<size_t>(height), static_cast<u8>(0)) > 0);
            }
        }
    }

    STD_TEST(AtlasIsBoundedAndReusesEntries) {
        if (!haveRealBackend()) {
            return;
        }

        cx::SdlTtfBackend backend;
        STD_INSIST(backend.valid());
        STD_INSIST(backend.atlasCapacity() >= 64);
        STD_INSIST(backend.atlasGlyphs() == 0);

        u8 mask[128 * 32];
        cx::Glyph glyphs[8];
        const cx::TextStyle style{16.0f};

        cx::ShapedText shaped = backend.shape(u8"abc", style, glyphs, 8);
        STD_INSIST(backend.rasterize(shaped, cx::Point{0.0f, 0.0f}, mask, 128, 32, 128));

        const u32 afterFirst = backend.atlasGlyphs();
        STD_INSIST(afterFirst == 3);

        shaped = backend.shape(u8"abc", style, glyphs, 8);
        STD_INSIST(backend.rasterize(shaped, cx::Point{0.0f, 0.0f}, mask, 128, 32, 128));
        STD_INSIST(backend.atlasGlyphs() == afterFirst);

        shaped = backend.shape(u8"xyz", style, glyphs, 8);
        STD_INSIST(backend.rasterize(shaped, cx::Point{0.0f, 0.0f}, mask, 128, 32, 128));

        const u32 afterOtherGlyphs = backend.atlasGlyphs();
        STD_INSIST(afterOtherGlyphs == afterFirst + 3);
        STD_INSIST(afterOtherGlyphs <= backend.atlasCapacity());

        // The key includes the pixel size, so the same text at another size gets
        // its own entries.
        shaped = backend.shape(u8"abc", cx::TextStyle{32.0f}, glyphs, 8);
        STD_INSIST(backend.rasterize(shaped, cx::Point{0.0f, 0.0f}, mask, 128, 32, 128));
        STD_INSIST(backend.atlasGlyphs() == afterOtherGlyphs + 3);
        STD_INSIST(backend.atlasGlyphs() <= backend.atlasCapacity());
    }
}
