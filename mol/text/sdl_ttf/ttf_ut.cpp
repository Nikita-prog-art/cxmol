#include <mol/text/sdl_ttf/ttf.h>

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
