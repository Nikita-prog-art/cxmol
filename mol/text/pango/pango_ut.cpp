#include <mol/text/pango/pango.h>

#include <mol/text/sdl_ttf/ttf.h>
#include <mol/text/text.h>

#include <std/lib/buffer.h>
#include <std/str/fmt.h>
#include <std/tst/ut.h>

#include <cstring>

using namespace stl;

#if CX_PANGO_COMPILED_IN
namespace {
    const cx::TextStyle style16{16.0f};
    const cx::TextStyle style24{24.0f};

    bool near(float a, float b, float tolerance) {
        const float diff = a > b ? a - b : b - a;

        return diff <= tolerance;
    }

    // A value copy of a shaped run: the cache must reproduce every field and
    // every glyph byte, so the tests compare snapshots, never live pointers.
    constexpr size_t snapshotGlyphs = 256;

    struct ShapeSnapshot {
        size_t count = 0;
        float width = 0.0f;
        float ascent = 0.0f;
        float descent = 0.0f;
        size_t clusters = 0;
        bool truncated = false;
        cx::Glyph glyphs[snapshotGlyphs] = {};
    };

    ShapeSnapshot snapshot(const cx::ShapedText& shaped) {
        ShapeSnapshot result;

        result.count = shaped.count;
        result.width = shaped.width;
        result.ascent = shaped.ascent;
        result.descent = shaped.descent;
        result.clusters = shaped.clusters;
        result.truncated = shaped.truncated;

        const size_t copied = shaped.count < snapshotGlyphs ? shaped.count : snapshotGlyphs;

        if (shaped.glyphs != nullptr) {
            for (size_t i = 0; i < copied; ++i) {
                result.glyphs[i] = shaped.glyphs[i];
            }
        }

        return result;
    }

    bool sameShape(const ShapeSnapshot& left, const ShapeSnapshot& right) {
        if (left.count != right.count || left.width != right.width || left.ascent != right.ascent || left.descent != right.descent || left.clusters != right.clusters || left.truncated != right.truncated) {
            return false;
        }

        return std::memcmp(left.glyphs, right.glyphs, left.count * sizeof(cx::Glyph)) == 0;
    }

    // FreeType blends through Pango's A8 glyph mask, so a curved glyph has
    // intermediate coverage levels; a 1-bit raster would have distinct <= 2.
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

    // 200 bytes: above the key bound, so this exercises the documented
    // uncached path and proves a bypass still returns the same result.
    StringView longText() {
        static u8 bytes[200];
        static bool filled = false;

        if (!filled) {
            for (size_t i = 0; i < sizeof(bytes); ++i) {
                bytes[i] = u8'a';
            }

            filled = true;
        }

        return StringView(bytes, sizeof(bytes));
    }

    // Malformed UTF-8, the same policy as mol/text/text.cpp: each bad byte is
    // one code point of its own.
    StringView malformedText() {
        static const u8 bytes[] = {static_cast<u8>(0xC3), static_cast<u8>(0x28), static_cast<u8>(0xFF)};

        return StringView(bytes, sizeof(bytes));
    }

    const StringView shapeCorpus[] = {
        u8"",
        u8" ",
        u8"   ",
        u8"Hello, world!",
        u8"éß漢",
        u8"item 4242",
        u8"undo",
        malformedText(),
        longText(),
    };
}

STD_TEST_SUITE(TextPango) {
    STD_TEST(AvailableFollowsTheGuard) {
        cx::PangoTextBackend backend;

        STD_INSIST(backend.valid() == backend.available());
    }

    STD_TEST(MatchClaimsOnlyItsOwnFamilies) {
        cx::PangoTextBackend backend;

        if (!backend.valid()) {
            return;
        }

        STD_INSIST(backend.match(u8""));
        STD_INSIST(backend.match(u8"sans"));
        STD_INSIST(backend.match(u8"DejaVu Sans"));
        STD_INSIST(!backend.match(u8"monospace"));
        STD_INSIST(!backend.match(u8"Comic Sans"));
    }

    STD_TEST(MetricsGrowWithSize) {
        cx::PangoTextBackend backend;

        if (!backend.valid()) {
            return;
        }

        const cx::TextMetrics small = backend.metrics(style16);
        const cx::TextMetrics large = backend.metrics(style24);

        STD_INSIST(small.ascent > 0.0f && small.descent > 0.0f && small.advance > 0.0f);
        STD_INSIST(large.ascent > small.ascent);
        STD_INSIST(large.descent > small.descent);
        STD_INSIST(large.lineHeight > small.lineHeight);
        STD_INSIST(large.advance > small.advance);
    }

    STD_TEST(ShapeHiHasIncreasingPenPositions) {
        cx::PangoTextBackend backend;

        if (!backend.valid()) {
            return;
        }

        cx::Glyph glyphs[4];
        const cx::ShapedText shaped = backend.shape(u8"Hi", style16, glyphs, 4);

        STD_INSIST(shaped.count == 2);
        STD_INSIST(!shaped.truncated);
        STD_INSIST(glyphs[1].x > glyphs[0].x);
        STD_INSIST(near(shaped.width, glyphs[0].advance + glyphs[1].advance, 0.51f));
        STD_INSIST(shaped.ascent > 0.0f);
    }

    STD_TEST(ShapeUtf8KeepsByteOffsets) {
        cx::PangoTextBackend backend;

        if (!backend.valid()) {
            return;
        }

        cx::Glyph glyphs[8];
        const cx::ShapedText shaped = backend.shape(u8"éß漢", style16, glyphs, 8);

        STD_INSIST(shaped.count == 3);
        STD_INSIST(glyphs[0].byteOffset == 0);
        STD_INSIST(glyphs[1].byteOffset == 2);
        STD_INSIST(glyphs[2].byteOffset == 4);
        STD_INSIST(glyphs[0].codepoint == 0xE9u);
    }

    STD_TEST(RasterizeIsDeterministicAndHasInk) {
        cx::PangoTextBackend backend;

        if (!backend.valid()) {
            return;
        }

        cx::Glyph glyphs[4];
        const cx::ShapedText shaped = backend.shape(u8"A", style16, glyphs, 4);
        STD_INSIST(shaped.count == 1);

        const cx::Size size = cx::coverageSize(shaped);
        const i32 width = static_cast<i32>(size.w);
        const i32 height = static_cast<i32>(size.h);
        STD_INSIST(width > 0 && height > 0);

        Buffer first;
        Buffer second;
        first.grow(static_cast<size_t>(width) * static_cast<size_t>(height));
        second.grow(static_cast<size_t>(width) * static_cast<size_t>(height));

        STD_INSIST(backend.rasterize(shaped, cx::Point{0.0f, 0.0f}, static_cast<u8*>(first.mutData()), width, height, width));
        STD_INSIST(backend.rasterize(shaped, cx::Point{0.0f, 0.0f}, static_cast<u8*>(second.mutData()), width, height, width));
        const size_t bytes = static_cast<size_t>(width) * static_cast<size_t>(height);
        STD_INSIST(std::memcmp(first.data(), second.data(), bytes) == 0);

        size_t ink = 0;
        const u8* pixels = static_cast<const u8*>(first.data());

        for (size_t i = 0; i < bytes; ++i) {
            if (pixels[i] > 0) {
                ++ink;
            }
        }
        STD_INSIST(ink > 5);
    }

    // The antialiasing property shared with the DirectWrite suite: Pango hands
    // FreeType's blended A8 coverage through unchanged, so a curved glyph has
    // intermediate levels, not just 0/255.
    STD_TEST(RasterizeHasGrayscaleCoverage) {
        cx::PangoTextBackend backend;

        if (!backend.valid()) {
            return;
        }

        const u8* texts[3] = {u8"o", u8"e", u8"S"};

        for (size_t which = 0; which < 3; ++which) {
            cx::Glyph glyphs[8];
            const cx::ShapedText shaped = backend.shape(StringView(texts[which], 1), cx::TextStyle{20.0f}, glyphs, 8);
            const cx::Size size = cx::coverageSize(shaped);
            const i32 width = static_cast<i32>(size.w);
            const i32 height = static_cast<i32>(size.h);

            STD_INSIST(shaped.count == 1);
            STD_INSIST(width > 0 && height > 0);
            STD_INSIST(width <= 256);
            STD_INSIST(height <= 64);

            u8 mask[256 * 64];
            std::memset(mask, 0xCD, sizeof(mask));
            STD_INSIST(backend.rasterize(shaped, cx::Point{0.0f, 0.0f}, mask, width, height, width));

            const CoverageCounts counts = coverageCounts(mask, static_cast<size_t>(width) * static_cast<size_t>(height));
            STD_INSIST(counts.mid > 0);
            STD_INSIST(counts.zero > 0);
            STD_INSIST(counts.full > 0);
            STD_INSIST(counts.distinct >= 3);
            STD_INSIST(counts.highest >= 250);
        }
    }

    STD_TEST(EmptyTextShapesToNothing) {
        cx::PangoTextBackend backend;

        if (!backend.valid()) {
            return;
        }

        const cx::ShapedText shaped = backend.shape(u8"", style16);

        STD_INSIST(shaped.count == 0);
        STD_INSIST(shaped.width == 0.0f);
    }

    STD_TEST(PangoAndSdlTtfWidthsAgreeWithinTenPercent) {
        cx::PangoTextBackend pango;
        cx::SdlTtfBackend ttf;

        if (!pango.valid() || !ttf.valid()) {
            return;
        }

        const float a = ttf.measure(u8"Hello, world", style16);
        const float b = pango.measure(u8"Hello, world", style16);
        const float largest = a > b ? a : b;

        STD_INSIST(largest > 0.0f);
        STD_INSIST(near(a, b, largest * 0.10f));
    }

    STD_TEST(MeasureOnlyShapeFollowsTheBackendContract) {
        cx::PangoTextBackend backend;

        if (!backend.valid()) {
            return;
        }

        const cx::ShapedText shaped = backend.shape(u8"Hi", style16);

        // No glyph buffer: nothing was stored, so count is zero and truncated
        // says the buffer was too small. The whole-run metrics stay valid. The
        // raster module grows its scratch from `truncated`; reporting the glyph
        // count as stored here made Pango paint no text at all.
        STD_INSIST(shaped.count == 0);
        STD_INSIST(shaped.truncated);
        STD_INSIST(shaped.clusters == 2);
        STD_INSIST(shaped.width > 0.0f);
        STD_INSIST(shaped.ascent > 0.0f && shaped.descent > 0.0f);
    }

    STD_TEST(ShapeCacheHitPathDoesNotAllocate) {
        cx::PangoTextBackend backend;

        if (!backend.valid()) {
            return;
        }

        cx::Glyph glyphs[16];

        backend.clearCache();
        backend.resetCacheStats();

        const ShapeSnapshot cold = snapshot(backend.shape(u8"cache hit", style16, glyphs, 16));
        const cx::PangoTextBackend::CacheStats afterCold = backend.cacheStats();

        STD_INSIST(cold.count == 9);
        STD_INSIST(afterCold.hits == 0);
        STD_INSIST(afterCold.misses == 1);
        STD_INSIST(afterCold.allocations > 0);
        STD_INSIST(afterCold.entries == 1);

        backend.resetCacheStats();

        for (u32 step = 0; step < 1000; ++step) {
            const ShapeSnapshot warm = snapshot(backend.shape(u8"cache hit", style16, glyphs, 16));

            STD_INSIST(sameShape(cold, warm));
        }

        const cx::PangoTextBackend::CacheStats stats = backend.cacheStats();

        // The warm path bypasses Pango entirely: no miss, no Pango object, no
        // eviction, and the glyph bytes are identical.
        STD_INSIST(stats.hits == 1000);
        STD_INSIST(stats.misses == 0);
        STD_INSIST(stats.evictions == 0);
        STD_INSIST(stats.allocations == 0);
    }

    STD_TEST(MetricsCacheHitPathDoesNotAllocate) {
        cx::PangoTextBackend backend;

        if (!backend.valid()) {
            return;
        }

        backend.clearCache();
        backend.resetCacheStats();

        const cx::TextMetrics cold = backend.metrics(style16);
        const cx::PangoTextBackend::CacheStats afterCold = backend.cacheStats();

        STD_INSIST(cold.ascent > 0.0f && cold.descent > 0.0f && cold.advance > 0.0f);
        STD_INSIST(afterCold.metricsHits == 0);
        STD_INSIST(afterCold.metricsMisses == 1);
        STD_INSIST(afterCold.allocations > 0);

        backend.resetCacheStats();

        for (u32 step = 0; step < 1000; ++step) {
            const cx::TextMetrics warm = backend.metrics(style16);

            STD_INSIST(warm.ascent == cold.ascent);
            STD_INSIST(warm.descent == cold.descent);
            STD_INSIST(warm.lineHeight == cold.lineHeight);
            STD_INSIST(warm.advance == cold.advance);
        }

        const cx::PangoTextBackend::CacheStats stats = backend.cacheStats();

        STD_INSIST(stats.metricsHits == 1000);
        STD_INSIST(stats.metricsMisses == 0);
        STD_INSIST(stats.metricsEvictions == 0);
        STD_INSIST(stats.allocations == 0);
    }

    STD_TEST(ShapeCacheEvictsBeyondCapacityAndStaysBounded) {
        cx::PangoTextBackend backend;

        if (!backend.valid()) {
            return;
        }

        backend.clearCache();
        backend.resetCacheStats();

        const u64 bytes = backend.cacheStats().bytes;
        const u32 capacity = backend.cacheStats().capacity;

        STD_INSIST(capacity >= 128u);
        STD_INSIST(bytes > 0u && bytes <= 512u * 1024u);

        u8 text[24];

        text[0] = u8'w';

        for (u32 index = 0; index < capacity + 1; ++index) {
            u8* end = static_cast<u8*>(stl::formatU64Base10(index, text + 1));

            backend.measure(StringView(text, static_cast<size_t>(end - text)), style16);
        }

        const cx::PangoTextBackend::CacheStats stats = backend.cacheStats();

        STD_INSIST(stats.hits == 0);
        STD_INSIST(stats.misses == capacity + 1);
        STD_INSIST(stats.evictions >= 1);
        STD_INSIST(stats.entries == capacity);
        STD_INSIST(stats.capacity == capacity);
        STD_INSIST(stats.bytes == bytes);
    }

    STD_TEST(CacheIsPerBackendInstance) {
        cx::PangoTextBackend first;
        cx::PangoTextBackend second;

        if (!first.valid() || !second.valid()) {
            return;
        }

        first.measure(u8"instance", style16);
        first.measure(u8"instance", style16);

        const cx::PangoTextBackend::CacheStats firstStats = first.cacheStats();
        const cx::PangoTextBackend::CacheStats secondStats = second.cacheStats();

        STD_INSIST(firstStats.hits == 1);
        STD_INSIST(firstStats.misses == 1);
        STD_INSIST(secondStats.hits == 0);
        STD_INSIST(secondStats.misses == 0);
        STD_INSIST(secondStats.entries == 0);
    }

    STD_TEST(CachedShapeMatchesTheUncachedResult) {
        cx::PangoTextBackend backend;

        if (!backend.valid()) {
            return;
        }

        for (const StringView text : shapeCorpus) {
            cx::Glyph glyphs[256];

            // Cold (cache filling) call vs the next call for the same key.
            backend.clearCache();

            const ShapeSnapshot cold = snapshot(backend.shape(text, style16, glyphs, 256));
            const ShapeSnapshot warm = snapshot(backend.shape(text, style16, glyphs, 256));

            STD_INSIST(sameShape(cold, warm));

            // Measure-only form: same width, same zero count/truncated policy.
            backend.clearCache();

            const ShapeSnapshot coldMeasure = snapshot(backend.shape(text, style16));
            const ShapeSnapshot warmMeasure = snapshot(backend.shape(text, style16));

            STD_INSIST(sameShape(coldMeasure, warmMeasure));
            STD_INSIST(coldMeasure.width == cold.width);
            STD_INSIST(coldMeasure.count == 0);
            STD_INSIST(coldMeasure.clusters == cold.clusters);

            // A metrics-only entry (cached while the caller had no buffer) is
            // upgraded in place, and the upgraded hit stays identical.
            const ShapeSnapshot upgraded = snapshot(backend.shape(text, style16, glyphs, 256));
            const ShapeSnapshot upgradedHit = snapshot(backend.shape(text, style16, glyphs, 256));

            STD_INSIST(sameShape(upgraded, upgradedHit));
            STD_INSIST(sameShape(upgraded, cold));
        }
    }

    STD_TEST(CachedShapeMatchesTheUncachedResultWhenTruncated) {
        cx::PangoTextBackend backend;

        if (!backend.valid()) {
            return;
        }

        for (const StringView text : shapeCorpus) {
            cx::Glyph glyphs[4];

            const size_t capacities[3] = {0, 1, 4};

            for (const size_t capacity : capacities) {
                backend.clearCache();

                const ShapeSnapshot cold = snapshot(backend.shape(text, style16, glyphs, capacity));
                const ShapeSnapshot warm = snapshot(backend.shape(text, style16, glyphs, capacity));

                STD_INSIST(sameShape(cold, warm));
                STD_INSIST(cold.count <= capacity);

                const ShapeSnapshot coldMeasure = snapshot(backend.shape(text, style16, nullptr, capacity));
                const ShapeSnapshot warmMeasure = snapshot(backend.shape(text, style16, nullptr, capacity));

                STD_INSIST(sameShape(coldMeasure, warmMeasure));
                STD_INSIST(coldMeasure.count == 0);
            }
        }
    }

    STD_TEST(CacheDoesNotChangeResultsAcrossInstances) {
        cx::PangoTextBackend warmBackend;
        cx::PangoTextBackend coldBackend;

        if (!warmBackend.valid() || !coldBackend.valid()) {
            return;
        }

        for (const StringView text : shapeCorpus) {
            cx::Glyph warmGlyphs[256];
            cx::Glyph coldGlyphs[256];

            warmBackend.shape(text, style16, warmGlyphs, 256);

            const ShapeSnapshot cached = snapshot(warmBackend.shape(text, style16, warmGlyphs, 256));
            const ShapeSnapshot cold = snapshot(coldBackend.shape(text, style16, coldGlyphs, 256));

            STD_INSIST(sameShape(cached, cold));
        }
    }
}
#endif
