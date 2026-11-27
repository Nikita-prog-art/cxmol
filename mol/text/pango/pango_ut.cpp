#include <mol/text/pango/pango.h>

#include <mol/paint/draw_list.h>
#include <mol/raster/raster.h>
#include <mol/text/sdl_ttf/ttf.h>
#include <mol/text/text.h>
#include <mol/time/clock.h>

#include <std/lib/buffer.h>
#include <std/str/fmt.h>
#include <std/tst/ut.h>

#include <cstdio>
#include <cstdlib>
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

    // 600 bytes: above the 512-byte key bound, so this exercises the documented
    // uncached path and proves a bypass still returns the same result.
    StringView longText() {
        static u8 bytes[600];
        static bool filled = false;

        if (!filled) {
            for (size_t i = 0; i < sizeof(bytes); ++i) {
                bytes[i] = u8'a';
            }

            filled = true;
        }

        return StringView(bytes, sizeof(bytes));
    }

    // 300 bytes of U+05E9: above the old 128-byte key bound and inside the
    // current 512-byte one, so the M5c cache extension is testable.
    StringView rtlLongText() {
        static u8 bytes[300];
        static bool filled = false;

        if (!filled) {
            for (size_t i = 0; i < sizeof(bytes); i += 2) {
                bytes[i] = static_cast<u8>(0xD7);
                bytes[i + 1] = static_cast<u8>(0xA9);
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

    // Hebrew "shalom" (U+05E9 U+05DC U+05D5 U+05DD): 8 bytes, 4 code points.
    const StringView hebrewShalom = u8"\u05E9\u05DC\u05D5\u05DD";
    // Arabic "salam" (U+0633 U+0644 U+0627 U+0645): 8 bytes, 4 code points.
    const StringView arabicSalam = u8"\u0633\u0644\u0627\u0645";
    // Arabic lam-alef (U+0644 U+0627): the joining pair the font ligates.
    const StringView arabicLamAlef = u8"\u0644\u0627";
    // Latin letter + combining acute: two code points that compose to one glyph.
    const StringView combiningAcute = u8"e\u0301";
    // Hebrew with niqqud (shin+qamats, lamed, vav+holam, mem): 12 bytes.
    const StringView hebrewNiqqud = u8"\u05E9\u05B8\u05DC\u05D5\u05B9\u05DD";
    // Mixed LTR base: "abc " + Hebrew + " def".
    const StringView mixedLatinFirst = u8"abc \u05E9\u05DC\u05D5\u05DD def";
    // Mixed RTL base: Hebrew + " abc", so the paragraph direction is RTL.
    const StringView mixedHebrewFirst = u8"\u05E9\u05DC\u05D5\u05DD abc";

    // Decodes the code point that starts at `offset`. A test-side copy, so the
    // glyph-mapping invariant is checked without calling production code.
    u32 codepointAt(StringView text, size_t offset) {
        const u8* bytes = text.data();
        const u8 first = bytes[offset];

        if (first < 0x80u) {
            return first;
        }
        if ((first & 0xE0u) == 0xC0u) {
            return ((first & 0x1Fu) << 6) | (bytes[offset + 1] & 0x3Fu);
        }
        if ((first & 0xF0u) == 0xE0u) {
            return ((first & 0x0Fu) << 12) | ((bytes[offset + 1] & 0x3Fu) << 6) | (bytes[offset + 2] & 0x3Fu);
        }

        return ((first & 0x07u) << 18) | ((bytes[offset + 1] & 0x3Fu) << 12) | ((bytes[offset + 2] & 0x3Fu) << 6) | (bytes[offset + 3] & 0x3Fu);
    }

    bool isCodePointStart(StringView text, size_t offset) {
        return offset < text.length() && (text[offset] & 0xC0u) != 0x80u;
    }

    // The shaped run describes visual order over the source: x never decreases,
    // every cluster is a code point start, the codepoint is the source code
    // point at that cluster, advances are positive and the width is their sum.
    void insistVisualOrder(const cx::ShapedText& shaped, StringView text) {
        cx::f32 sum = 0.0f;

        for (size_t i = 0; i < shaped.count; ++i) {
            const cx::Glyph& glyph = shaped.glyphs[i];

            STD_INSIST(isCodePointStart(text, glyph.byteOffset));
            STD_INSIST(glyph.cluster == glyph.byteOffset);
            STD_INSIST(glyph.codepoint == codepointAt(text, glyph.byteOffset));
            // Combining marks can carry a zero advance (they are positioned by
            // the font's mark anchors), so only the sign is bounded.
            STD_INSIST(glyph.advance >= 0.0f);

            if (i != 0) {
                STD_INSIST(glyph.x >= shaped.glyphs[i - 1].x);
            }

            sum += glyph.advance;
        }

        STD_INSIST(near(shaped.width, sum, 0.01f));
    }

    const cx::Glyph* glyphAtCluster(const cx::ShapedText& shaped, u32 cluster) {
        for (size_t i = 0; i < shaped.count; ++i) {
            if (shaped.glyphs[i].cluster == cluster) {
                return &shaped.glyphs[i];
            }
        }

        return nullptr;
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
        hebrewShalom,
        arabicSalam,
        combiningAcute,
        hebrewNiqqud,
        mixedLatinFirst,
        mixedHebrewFirst,
        rtlLongText(),
    };

    // ---- B4: shaped glyph ids and joined ink ------------------------------

    // Rasterizes `shaped` into a freshly grown buffer of exactly its
    // coverageSize(); `pixels` receives the A8 pixel count. Buffer::grow() keeps
    // `used()`, not `length()` (ARCH §15), so the mask length is not the extent.
    bool rasterizeInto(const cx::TextBackend& backend, const cx::ShapedText& shaped, Buffer& mask, size_t& pixels) {
        const cx::Size size = cx::coverageSize(shaped);
        const i32 width = static_cast<i32>(size.w);
        const i32 height = static_cast<i32>(size.h);

        if (width <= 0 || height <= 0) {
            return false;
        }

        pixels = static_cast<size_t>(width) * static_cast<size_t>(height);
        mask.grow(pixels);

        return backend.rasterize(shaped, cx::Point{0.0f, 0.0f}, static_cast<u8*>(mask.mutData()), width, height, width);
    }

    // Ink area of an A8 mask: touched pixels and summed coverage. A joined form
    // has a different outline from the isolated forms, so both totals move and
    // the masks differ pixel by pixel.
    struct InkTotals {
        size_t ink = 0;
        u64 coverage = 0;
    };

    InkTotals inkTotals(const Buffer& mask, size_t pixels) {
        InkTotals totals;
        const u8* bytes = static_cast<const u8*>(mask.data());

        for (size_t i = 0; i < pixels; ++i) {
            if (bytes[i] != 0) {
                ++totals.ink;
                totals.coverage += bytes[i];
            }
        }

        return totals;
    }

    // The same run with every shaped id stripped: the documented pre-B4
    // fallback, i.e. the isolated forms. `storage` must outlive the result.
    cx::ShapedText withoutGlyphIds(const cx::ShapedText& shaped, cx::Glyph* storage, size_t capacity) {
        const size_t copied = shaped.count < capacity ? shaped.count : capacity;

        for (size_t i = 0; i < copied; ++i) {
            storage[i] = shaped.glyphs[i];
            storage[i].glyph = cx::noGlyphId;
        }

        cx::ShapedText stripped = shaped;
        stripped.glyphs = storage;
        stripped.count = copied;

        return stripped;
    }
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

        // M5c: 64 entries of 512-byte keys (the RTL key extension) instead of
        // 128 entries of 128-byte keys; the fixed footprint stays bounded.
        STD_INSIST(capacity >= 64u);
        STD_INSIST(bytes > 0u && bytes <= 1024u * 1024u);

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

    // ---- M5c: RTL shaping invariants --------------------------------------

    STD_TEST(HebrewRunIsShapedInVisualOrder) {
        cx::PangoTextBackend backend;

        if (!backend.valid()) {
            return;
        }

        cx::Glyph glyphs[16];
        const cx::ShapedText shaped = backend.shape(hebrewShalom, style16, glyphs, 16);

        STD_INSIST(shaped.count == 4);
        STD_INSIST(!shaped.truncated);
        STD_INSIST(shaped.clusters == shaped.count);
        insistVisualOrder(shaped, hebrewShalom);
        STD_INSIST(glyphs[0].byteOffset == 6 && glyphs[0].codepoint == 0x05DDu);
        STD_INSIST(glyphs[3].byteOffset == 0 && glyphs[3].codepoint == 0x05E9u);
        STD_INSIST(glyphs[0].x == 0.0f);
        STD_INSIST(glyphs[1].x > 0.0f);

        // measure() is shape()'s width, exactly, and both forms repeat.
        STD_INSIST(backend.measure(hebrewShalom, style16) == shaped.width);

        cx::Glyph again[16];
        const cx::ShapedText repeat = backend.shape(hebrewShalom, style16, again, 16);

        STD_INSIST(repeat.count == shaped.count);
        STD_INSIST(repeat.width == shaped.width);
        STD_INSIST(repeat.clusters == shaped.clusters);
        STD_INSIST(std::memcmp(glyphs, again, shaped.count * sizeof(cx::Glyph)) == 0);
    }

    STD_TEST(ArabicJoiningCollapsesGlyphs) {
        cx::PangoTextBackend backend;

        if (!backend.valid()) {
            return;
        }

        cx::Glyph glyphs[16];
        const cx::ShapedText shaped = backend.shape(arabicSalam, style16, glyphs, 16);

        // Four code points (8 bytes); the committed DejaVu Sans joins the
        // lam-alef pair, so the run is three glyphs. The strict bound is the
        // contract: joining never produces more glyphs than code points.
        STD_INSIST(shaped.count == 3);
        STD_INSIST(shaped.count < 4);
        STD_INSIST(shaped.count < arabicSalam.length());
        STD_INSIST(shaped.clusters == shaped.count);
        insistVisualOrder(shaped, arabicSalam);

        cx::Glyph ligature[4];
        const cx::ShapedText lamAlef = backend.shape(arabicLamAlef, style16, ligature, 4);

        STD_INSIST(lamAlef.count == 1);
        STD_INSIST(lamAlef.clusters == 1);
        STD_INSIST(ligature[0].byteOffset == 0 && ligature[0].codepoint == 0x0644u);
        STD_INSIST(ligature[0].advance > 0.0f);
        STD_INSIST(lamAlef.width == ligature[0].advance);
        STD_INSIST(backend.measure(arabicLamAlef, style16) == lamAlef.width);
    }

    STD_TEST(CombiningSequenceComposesIntoOneCluster) {
        cx::PangoTextBackend backend;

        if (!backend.valid()) {
            return;
        }

        cx::Glyph glyphs[4];
        const cx::ShapedText shaped = backend.shape(combiningAcute, style16, glyphs, 4);

        // "e" + U+0301: two code points, three bytes, one glyph in one cluster.
        STD_INSIST(shaped.count == 1);
        STD_INSIST(shaped.clusters == 1);
        STD_INSIST(glyphs[0].byteOffset == 0);
        STD_INSIST(glyphs[0].codepoint == 0x0065u);
        STD_INSIST(shaped.width == glyphs[0].advance);
        insistVisualOrder(shaped, combiningAcute);
    }

    STD_TEST(HebrewWithNiqqudKeepsByteAccurateClusters) {
        cx::PangoTextBackend backend;

        if (!backend.valid()) {
            return;
        }

        cx::Glyph glyphs[16];
        const cx::ShapedText shaped = backend.shape(hebrewNiqqud, style16, glyphs, 16);

        // Combining marks are separate glyphs for this face, so the glyph count
        // is below the byte count but the code point count may be reached.
        STD_INSIST(shaped.count > 0);
        STD_INSIST(shaped.count < hebrewNiqqud.length());
        STD_INSIST(shaped.clusters == shaped.count);
        insistVisualOrder(shaped, hebrewNiqqud);

        // The first logical letter (shin, byte 0) is the rightmost glyph and the
        // last logical letter (mem) is the leftmost.
        STD_INSIST(glyphs[0].codepoint == 0x05DDu);
        STD_INSIST(glyphs[shaped.count - 1].codepoint == 0x05E9u);

        cx::Glyph again[16];
        const cx::ShapedText repeat = backend.shape(hebrewNiqqud, style16, again, 16);

        STD_INSIST(repeat.count == shaped.count && repeat.width == shaped.width);
        STD_INSIST(std::memcmp(glyphs, again, shaped.count * sizeof(cx::Glyph)) == 0);
    }

    STD_TEST(MixedLtrBaseKeepsLatinOrderAndReversesTheHebrewRun) {
        cx::PangoTextBackend backend;

        if (!backend.valid()) {
            return;
        }

        cx::Glyph glyphs[32];
        const cx::ShapedText shaped = backend.shape(mixedLatinFirst, style16, glyphs, 32);

        STD_INSIST(shaped.count == 12);
        STD_INSIST(shaped.clusters == shaped.count);
        insistVisualOrder(shaped, mixedLatinFirst);

        // Base LTR: "a" is leftmost, "f" rightmost, and the Hebrew run sits in
        // between with its clusters strictly decreasing (visual RTL order).
        const cx::Glyph* latinC = glyphAtCluster(shaped, 2);
        const cx::Glyph* latinD = glyphAtCluster(shaped, 13);
        const cx::Glyph* hebrewLeftmost = glyphAtCluster(shaped, 10);
        STD_INSIST(latinC != nullptr && latinD != nullptr && hebrewLeftmost != nullptr);
        STD_INSIST(glyphs[0].cluster == 0);
        STD_INSIST(glyphs[shaped.count - 1].cluster == 15);

        cx::f32 previous = -1.0f;
        u32 hebrewGlyphs = 0;

        for (size_t i = 0; i < shaped.count; ++i) {
            const u32 cluster = shaped.glyphs[i].cluster;

            if (cluster >= 4 && cluster < 12) {
                STD_INSIST(previous < 0.0f || static_cast<cx::f32>(cluster) < previous);
                previous = static_cast<cx::f32>(cluster);
                ++hebrewGlyphs;
            }
        }

        STD_INSIST(hebrewGlyphs == 4);
        STD_INSIST(latinC->x < hebrewLeftmost->x);
        STD_INSIST(hebrewLeftmost->x < latinD->x);
        STD_INSIST(backend.measure(mixedLatinFirst, style16) == shaped.width);
    }

    STD_TEST(RtlParagraphMovesLtrRunsToTheLeft) {
        cx::PangoTextBackend backend;

        if (!backend.valid()) {
            return;
        }

        cx::Glyph glyphs[16];
        const cx::ShapedText shaped = backend.shape(mixedHebrewFirst, style16, glyphs, 16);

        STD_INSIST(shaped.count == 8);
        STD_INSIST(shaped.clusters == shaped.count);
        insistVisualOrder(shaped, mixedHebrewFirst);

        // The paragraph starts with Hebrew, so its base direction is RTL: the
        // trailing LTR word is the leftmost run and the first logical Hebrew
        // letter is the rightmost glyph. Without visual item reordering the
        // whole line would come out in logical order and "abc" would be last.
        STD_INSIST(glyphs[0].cluster == 9 && glyphs[0].codepoint == 0x0061u);
        // Visual order inside the RTL run is mem, vav, lamed, shin, so the last
        // visual glyph is the first logical letter (shin, cluster 0).
        STD_INSIST(glyphs[shaped.count - 1].cluster == 0 && glyphs[shaped.count - 1].codepoint == 0x05E9u);

        const cx::Glyph* latinA = glyphAtCluster(shaped, 9);
        const cx::Glyph* hebrewMem = glyphAtCluster(shaped, 6);
        const cx::Glyph* hebrewShin = glyphAtCluster(shaped, 0);
        STD_INSIST(latinA != nullptr && hebrewMem != nullptr && hebrewShin != nullptr);
        STD_INSIST(latinA->x < hebrewMem->x);
        STD_INSIST(hebrewMem->x < hebrewShin->x);
        STD_INSIST(backend.measure(mixedHebrewFirst, style16) == shaped.width);
    }

    STD_TEST(LtrTextKeepsAscendingClustersAndPositions) {
        cx::PangoTextBackend backend;

        if (!backend.valid()) {
            return;
        }

        cx::Glyph glyphs[16];
        const cx::ShapedText shaped = backend.shape(u8"abc def", style16, glyphs, 16);

        STD_INSIST(shaped.count == 7);
        insistVisualOrder(shaped, u8"abc def");

        for (size_t i = 0; i < shaped.count; ++i) {
            STD_INSIST(glyphs[i].cluster == i);
        }
    }

    STD_TEST(RtlTextLongerThanTheOldKeyBoundStaysCached) {
        cx::PangoTextBackend backend;

        if (!backend.valid()) {
            return;
        }

        cx::Glyph glyphs[512];

        backend.clearCache();
        backend.resetCacheStats();

        const ShapeSnapshot cold = snapshot(backend.shape(rtlLongText(), style16, glyphs, 512));
        const cx::PangoTextBackend::CacheStats afterCold = backend.cacheStats();

        STD_INSIST(cold.count == 150);
        STD_INSIST(afterCold.misses == 1 && afterCold.entries == 1);
        STD_INSIST(afterCold.bytes <= 1024u * 1024u);

        backend.resetCacheStats();

        const ShapeSnapshot warm = snapshot(backend.shape(rtlLongText(), style16, glyphs, 512));
        const cx::PangoTextBackend::CacheStats stats = backend.cacheStats();

        STD_INSIST(sameShape(cold, warm));
        STD_INSIST(stats.hits == 1 && stats.misses == 0 && stats.allocations == 0);
        STD_INSIST(backend.measure(rtlLongText(), style16) == cold.width);
    }

    // B7: line breaking is inherited from TextBackend, so the UAX#14 rules and
    // the cluster-aware splits must hold for a proportional RTL font too.
    STD_TEST(BreakLinesHandlesArabicWordsAndClusters) {
        cx::PangoTextBackend backend;

        if (!backend.valid()) {
            return;
        }

        const cx::TextMetrics metrics = backend.metrics(style16);

        STD_INSIST(metrics.advance > 0.0f);
        STD_INSIST(cx::textDirection(arabicSalam) == cx::TextDirection::Rtl);

        // measure() still reports the shaped width of the whole word.
        const cx::ShapedText shaped = backend.shape(arabicSalam, style16);

        STD_INSIST(shaped.width > 0.0f);
        STD_INSIST(backend.measure(arabicSalam, style16) == shaped.width);

        // Two words at a width that holds one word (the inherited breakLines()
        // counts one nominal advance per code point): the only opportunity is
        // the space, so the break lands there.
        const StringView words = u8"\u0633\u0644\u0627\u0645 \u0633\u0644\u0627\u0645";

        STD_INSIST(words.length() == 17);

        cx::LineSpan spans[8]{};
        const cx::LineLayout layout = backend.breakLines(words, style16, 4.5f * metrics.advance, spans, 8);

        STD_INSIST(layout.count == 2);
        STD_INSIST(layout.stored == 2);
        STD_INSIST(!layout.truncated);
        STD_INSIST(layout.height == 2.0f * metrics.lineHeight);
        STD_INSIST(spans[0].begin == 0 && spans[0].end == 8);
        STD_INSIST(spans[1].begin == 9 && spans[1].end == 17);

        for (size_t i = 0; i < layout.stored; ++i) {
            const StringView line(words.data() + spans[i].begin, spans[i].end - spans[i].begin);

            STD_INSIST(cx::textDirection(line) == cx::TextDirection::Rtl);

            cx::Glyph glyphs[8];
            const cx::ShapedText lineShape = backend.shape(line, style16, glyphs, 8);

            STD_INSIST(lineShape.count > 0);
            STD_INSIST(near(backend.measure(line, style16), lineShape.width, 0.01f));
        }

        // A vocalized "salam" (each letter carries a fatha) in a line too
        // narrow for anything: the forced split yields one cluster per line and
        // never starts a line with the combining mark U+064E.
        const StringView vocalized = u8"\u0633\u064E\u0644\u064E\u0627\u0645";

        STD_INSIST(vocalized.length() == 12);

        const cx::LineLayout narrow = backend.breakLines(vocalized, style16, 1.0f, spans, 8);

        STD_INSIST(narrow.count == 4);
        STD_INSIST(spans[0].begin == 0 && spans[0].end == 4);
        STD_INSIST(spans[1].begin == 4 && spans[1].end == 8);
        STD_INSIST(spans[2].begin == 8 && spans[2].end == 10);
        STD_INSIST(spans[3].begin == 10 && spans[3].end == 12);

        for (size_t i = 0; i < narrow.stored; ++i) {
            const u32 first = codepointAt(vocalized, spans[i].begin);

            STD_INSIST(isCodePointStart(vocalized, spans[i].begin));
            STD_INSIST(first < 0x064Bu || first > 0x065Fu);
            STD_INSIST(spans[i].end == vocalized.length() || isCodePointStart(vocalized, spans[i].end));
        }

        // Cluster boundaries are a property of the text, not of the font: the
        // stub backend cuts the same spans.
        cx::StubTextBackend stub;
        cx::LineSpan stubSpans[8]{};
        const cx::LineLayout stubLayout = stub.breakLines(vocalized, cx::TextStyle{cx::stubTextMetrics.advance}, 1.0f, stubSpans, 8);

        STD_INSIST(stubLayout.count == narrow.count);

        for (size_t i = 0; i < narrow.stored; ++i) {
            STD_INSIST(stubSpans[i].begin == spans[i].begin);
            STD_INSIST(stubSpans[i].end == spans[i].end);
        }
    }

    // ---- B4: shaped glyph ids and joined ink ------------------------------

    // A shaper stamps the font's own glyph index, so the ink can be the joined
    // form: the four code points of "سلام" are three presentation glyphs, and
    // the lam-alef pair is one ligature glyph.
    STD_TEST(ShapeStampsShapedGlyphIds) {
        cx::PangoTextBackend backend;

        if (!backend.valid()) {
            return;
        }

        cx::Glyph glyphs[16];
        const cx::ShapedText shaped = backend.shape(arabicSalam, style16, glyphs, 16);

        STD_INSIST(shaped.count == 3);

        for (size_t i = 0; i < shaped.count; ++i) {
            STD_INSIST(glyphs[i].glyph != cx::noGlyphId);
            STD_INSIST(glyphs[i].glyph < 65536u);
        }

        // Three distinct glyphs for the joined forms; loading the code points
        // instead is exactly the pre-B4 ink bug.
        STD_INSIST(glyphs[0].glyph != glyphs[1].glyph);
        STD_INSIST(glyphs[1].glyph != glyphs[2].glyph);
        STD_INSIST(glyphs[0].glyph != glyphs[2].glyph);

        // The id changes the ink only: byte offsets, clusters, code points,
        // visual order and the width are the pre-B4 geometry.
        STD_INSIST(glyphs[0].byteOffset == 6 && glyphs[0].cluster == 6);
        STD_INSIST(glyphs[1].byteOffset == 2 && glyphs[1].cluster == 2);
        STD_INSIST(glyphs[2].byteOffset == 0 && glyphs[2].cluster == 0);
        STD_INSIST(glyphs[0].codepoint == 0x0645u && glyphs[1].codepoint == 0x0644u && glyphs[2].codepoint == 0x0633u);
        insistVisualOrder(shaped, arabicSalam);
        STD_INSIST(backend.measure(arabicSalam, style16) == shaped.width);

        cx::Glyph ligature[4];
        const cx::ShapedText lamAlef = backend.shape(arabicLamAlef, style16, ligature, 4);

        STD_INSIST(lamAlef.count == 1);
        STD_INSIST(ligature[0].glyph != cx::noGlyphId);
        STD_INSIST(lamAlef.width == ligature[0].advance);

        // A cache hit hands the same ids back, byte for byte.
        cx::Glyph again[16];
        const cx::ShapedText repeat = backend.shape(arabicSalam, style16, again, 16);

        STD_INSIST(repeat.count == shaped.count);
        STD_INSIST(std::memcmp(glyphs, again, shaped.count * sizeof(cx::Glyph)) == 0);
    }

    // The recording gate: rasterize() must ask the face for the shaped id, and
    // for the code point only when the run has no id. The counters are the
    // backend's own record of which load it performed.
    STD_TEST(RasterizeLoadsShapedGlyphIdsNotCodepoints) {
        cx::PangoTextBackend backend;

        if (!backend.valid()) {
            return;
        }

        cx::Glyph glyphs[16];
        const cx::ShapedText shaped = backend.shape(arabicSalam, style16, glyphs, 16);
        STD_INSIST(shaped.count == 3);

        Buffer mask;
        size_t pixels = 0;

        backend.resetInkStats();
        STD_INSIST(rasterizeInto(backend, shaped, mask, pixels));
        STD_INSIST(pixels != 0);

        const cx::PangoTextBackend::InkStats shapedLoads = backend.inkStats();

        STD_INSIST(shapedLoads.glyphLoads == shaped.count);
        STD_INSIST(shapedLoads.codepointLoads == 0);
        STD_INSIST(shapedLoads.failedLoads == 0);

        // The same run with the ids stripped is the documented fallback and must
        // go back to the code points, with no id load at all.
        cx::Glyph stripped[16];
        const cx::ShapedText byCodepoint = withoutGlyphIds(shaped, stripped, 16);
        Buffer fallback;
        size_t fallbackPixels = 0;

        backend.resetInkStats();
        STD_INSIST(rasterizeInto(backend, byCodepoint, fallback, fallbackPixels));
        STD_INSIST(fallbackPixels == pixels);

        const cx::PangoTextBackend::InkStats codepointLoads = backend.inkStats();

        STD_INSIST(codepointLoads.glyphLoads == 0);
        STD_INSIST(codepointLoads.codepointLoads == shaped.count);
    }

    // The ink gate, with no stored image: the connected forms and the isolated
    // forms disagree on the mask itself, on the ink area and on the summed
    // coverage, and the shaped mask is byte-identical when it is drawn again.
    STD_TEST(ArabicJoinedInkDiffersFromIsolatedInk) {
        cx::PangoTextBackend backend;

        if (!backend.valid()) {
            return;
        }

        cx::Glyph glyphs[16];
        const cx::ShapedText shaped = backend.shape(arabicSalam, style16, glyphs, 16);
        STD_INSIST(shaped.count == 3);

        Buffer joined;
        size_t pixels = 0;
        STD_INSIST(rasterizeInto(backend, shaped, joined, pixels));

        cx::Glyph stripped[16];
        Buffer isolated;
        size_t isolatedPixels = 0;
        STD_INSIST(rasterizeInto(backend, withoutGlyphIds(shaped, stripped, 16), isolated, isolatedPixels));

        STD_INSIST(isolatedPixels == pixels);
        STD_INSIST(pixels > 0);

        const InkTotals joinedInk = inkTotals(joined, pixels);
        const InkTotals isolatedInk = inkTotals(isolated, isolatedPixels);

        STD_INSIST(joinedInk.ink > 0 && isolatedInk.ink > 0);
        // Joined and isolated outlines cannot share an ink area: the lam-alef
        // ligature has no code point at all, and the seen/meem forms differ.
        STD_INSIST(joinedInk.coverage != isolatedInk.coverage);

        const u8* joinedPixels = static_cast<const u8*>(joined.data());
        const u8* isolatedPixelsBytes = static_cast<const u8*>(isolated.data());
        size_t differing = 0;

        for (size_t i = 0; i < pixels; ++i) {
            if (joinedPixels[i] != isolatedPixelsBytes[i]) {
                ++differing;
            }
        }

        // Every pixel of a glyph area can move; a tenth of the mask is the
        // conservative bound (the joined run differs on ~30 % of its pixels for
        // the committed face at 16 px).
        STD_INSIST(differing * 10 >= pixels);

        // Determinism: the joined mask repeats byte for byte.
        Buffer repeated;
        size_t repeatedPixels = 0;
        STD_INSIST(rasterizeInto(backend, shaped, repeated, repeatedPixels));
        STD_INSIST(repeatedPixels == pixels);
        STD_INSIST(std::memcmp(joined.data(), repeated.data(), pixels) == 0);
    }

    // A ligature collapses the glyph count without changing the measure: "fi"
    // is two code points, one glyph, one cluster and the ligature's advance.
    STD_TEST(FiLigatureCollapsesGlyphsAtTheSameWidth) {
        cx::PangoTextBackend backend;

        if (!backend.valid()) {
            return;
        }

        cx::Glyph glyphs[8];
        const cx::ShapedText shaped = backend.shape(u8"fi", style16, glyphs, 8);

        STD_INSIST(shaped.count == 1);
        STD_INSIST(shaped.count < 2);
        STD_INSIST(shaped.clusters == 1);
        STD_INSIST(!shaped.truncated);
        STD_INSIST(glyphs[0].byteOffset == 0 && glyphs[0].cluster == 0);
        STD_INSIST(glyphs[0].codepoint == u8'f');
        STD_INSIST(glyphs[0].glyph != cx::noGlyphId);
        STD_INSIST(glyphs[0].advance > 0.0f);
        STD_INSIST(shaped.width == glyphs[0].advance);
        STD_INSIST(backend.measure(u8"fi", style16) == shaped.width);

        // One glyph slot is enough for a two-code-point ligature: truncation is
        // reported from the glyph count, never from the code point count.
        cx::Glyph single[1];
        const cx::ShapedText exact = backend.shape(u8"fi", style16, single, 1);

        STD_INSIST(exact.count == 1);
        STD_INSIST(!exact.truncated);
        STD_INSIST(exact.width == shaped.width);
    }

    // ---- B10: A8 glyph raster cache ---------------------------------------

    // A text-heavy line: every ASCII letter, digits and punctuation, so one
    // run asks the face for a frame's worth of distinct glyphs.
    const StringView glyphCacheLine = u8"The quick brown fox jumps over the lazy dog, 0123456789!?";

    // A synthetic one-glyph run. rasterize() reads only the glyph array, its
    // count, the run ascent (the baseline) and each glyph's x, so a test can
    // address glyph ids the shaped corpus does not contain.
    cx::ShapedText oneGlyphRun(cx::Glyph& glyph, float ascent) {
        glyph.codepoint = static_cast<u32>(u8'M');
        glyph.byteOffset = 0;
        glyph.cluster = 0;
        glyph.x = 0.0f;
        glyph.advance = 8.0f;

        cx::ShapedText shaped{};
        shaped.glyphs = &glyph;
        shaped.count = 1;
        shaped.width = 8.0f;
        shaped.ascent = ascent;
        shaped.descent = 4.0f;
        shaped.clusters = 1;

        return shaped;
    }

    float lineAscent(cx::PangoTextBackend& backend) {
        cx::Glyph glyphs[8];

        return backend.shape(u8"M", style16, glyphs, 8).ascent;
    }

    // A caller-owned RGBA canvas filled with `color`, so each frame starts from
    // identical bytes.
    cx::Canvas prepareRgbaFrame(Buffer& pixels, i32 width, i32 height, cx::Color color) {
        const i32 stride = width * 4;

        pixels.grow(static_cast<size_t>(stride) * static_cast<size_t>(height));

        u8* data = static_cast<u8*>(pixels.mutData());

        for (i32 y = 0; y < height; ++y) {
            u8* row = data + static_cast<size_t>(y) * static_cast<size_t>(stride);

            for (i32 x = 0; x < width; ++x) {
                row[static_cast<size_t>(x) * 4 + 0] = color.r;
                row[static_cast<size_t>(x) * 4 + 1] = color.g;
                row[static_cast<size_t>(x) * 4 + 2] = color.b;
                row[static_cast<size_t>(x) * 4 + 3] = color.a;
            }
        }

        return cx::Canvas{width, height, stride, data};
    }

    // A deterministic text-heavy frame: a background and twelve lines, enough
    // distinct glyphs to fill a cold raster cache and enough repeated material
    // that the next frame is fully warm.
    void buildTextFrame(cx::DrawList& list) {
        static const StringView lines[] = {
            u8"Row 1: the quick brown fox jumps over the lazy dog",
            u8"Row 2: pack my box with five dozen liquor jugs",
            u8"Row 3: how vexingly quick daft zebras jump",
            u8"Row 4: sphinx of black quartz, judge my vow",
            u8"Row 5: 0123456789 !?.,;:-",
            u8"Row 6: the quick brown fox jumps over the lazy dog",
            u8"Row 7: pack my box with five dozen liquor jugs",
            u8"Row 8: how vexingly quick daft zebras jump",
            u8"Row 9: sphinx of black quartz, judge my vow",
            u8"Row 10: 0123456789 !?.,;:-",
            u8"Row 11: the quick brown fox jumps over the lazy dog",
            u8"Row 12: pack my box with five dozen liquor jugs",
        };

        list.clear();
        list.rect(cx::Rect{0.0f, 0.0f, 640.0f, 320.0f}, cx::rgb(255, 255, 255));

        for (u32 i = 0; i < 12; ++i) {
            list.text(cx::Point{8.0f, static_cast<float>(24 + static_cast<i32>(i) * 24)}, lines[i], cx::rgb(0, 0, 0));
        }
    }

    // Gate 1: a hit never rasterizes. `rasterLoads` is the backend's own record
    // of the FT_Load_Glyph calls it made, so a warm draw that still reloaded a
    // glyph cannot pass, while the request counters prove it asked for ink.
    STD_TEST(GlyphRasterCacheServesWarmDrawsWithoutRasterizing) {
        cx::PangoTextBackend backend;

        if (!backend.valid()) {
            return;
        }

        cx::Glyph glyphs[128];
        const cx::ShapedText shaped = backend.shape(glyphCacheLine, style16, glyphs, 128);

        STD_INSIST(shaped.count > 40);

        backend.clearGlyphCache();
        backend.resetGlyphCacheStats();
        backend.resetInkStats();

        Buffer cold;
        size_t coldPixels = 0;

        STD_INSIST(rasterizeInto(backend, shaped, cold, coldPixels));
        STD_INSIST(coldPixels > 0);

        const cx::PangoTextBackend::GlyphCacheStats afterCold = backend.glyphCacheStats();

        // A repeated glyph inside one run already hits; every distinct glyph
        // missed once, and one miss is one load.
        STD_INSIST(afterCold.misses > 0);
        STD_INSIST(afterCold.misses == afterCold.rasterLoads);
        STD_INSIST(afterCold.hits + afterCold.misses == shaped.count);
        STD_INSIST(afterCold.entries > 0);
        STD_INSIST(afterCold.entries <= afterCold.capacity);
        STD_INSIST(afterCold.bytes <= afterCold.arenaBytes);

        backend.resetGlyphCacheStats();
        backend.resetInkStats();
        backend.resetCacheStats();

        for (u32 step = 0; step < 50; ++step) {
            Buffer warm;
            size_t warmPixels = 0;

            STD_INSIST(rasterizeInto(backend, shaped, warm, warmPixels));
            STD_INSIST(warmPixels == coldPixels);
            STD_INSIST(std::memcmp(cold.data(), warm.data(), coldPixels) == 0);
        }

        const cx::PangoTextBackend::GlyphCacheStats warmStats = backend.glyphCacheStats();

        // Fifty warm draws bypass FreeType: no miss, no load, no eviction.
        STD_INSIST(warmStats.hits == shaped.count * 50);
        STD_INSIST(warmStats.misses == 0);
        STD_INSIST(warmStats.rasterLoads == 0);
        STD_INSIST(warmStats.evictions == 0);

        const cx::PangoTextBackend::InkStats ink = backend.inkStats();

        STD_INSIST(ink.glyphLoads == shaped.count * 50);
        STD_INSIST(ink.codepointLoads == 0);

        // The warm path also bypasses Pango: the shape cache serves the run and
        // no GLib object is created.
        STD_INSIST(backend.cacheStats().allocations == 0);
    }

    // Gate 2: eviction bounds the cache. More distinct glyph ids than the table
    // and arena can hold keep entries <= capacity and bytes <= arenaBytes on
    // every step, and the most recent entries survive LRU eviction.
    STD_TEST(GlyphRasterCacheEvictionStaysBounded) {
        cx::PangoTextBackend backend;

        if (!backend.valid()) {
            return;
        }

        const float ascent = lineAscent(backend);

        backend.clearGlyphCache();
        backend.resetGlyphCacheStats();

        const cx::PangoTextBackend::GlyphCacheStats limits = backend.glyphCacheStats();

        STD_INSIST(limits.capacity >= 64u);
        STD_INSIST(limits.arenaBytes >= 64u * 1024u);

        u8 mask[64 * 64];
        const u32 limit = limits.capacity + 64u;

        for (u32 id = 1; id <= limit; ++id) {
            cx::Glyph glyph{};
            glyph.glyph = id;

            backend.rasterize(oneGlyphRun(glyph, ascent), cx::Point{0.0f, 0.0f}, mask, 64, 64, 64);

            const cx::PangoTextBackend::GlyphCacheStats step = backend.glyphCacheStats();

            STD_INSIST(step.entries <= limits.capacity);
            STD_INSIST(step.bytes <= limits.arenaBytes);
            STD_INSIST(step.evictions <= step.misses);
        }

        const cx::PangoTextBackend::GlyphCacheStats filled = backend.glyphCacheStats();

        STD_INSIST(filled.misses == limit);
        STD_INSIST(filled.hits == 0);
        STD_INSIST(filled.evictions >= 64u);
        STD_INSIST(filled.entries <= limits.capacity);
        STD_INSIST(filled.bytes <= limits.arenaBytes);

        // The last `recent` ids are the survivors of LRU eviction: a second pass
        // over them is served from the cache.
        const u32 recent = 32;

        backend.resetGlyphCacheStats();

        for (u32 id = limit - recent + 1; id <= limit; ++id) {
            cx::Glyph glyph{};
            glyph.glyph = id;

            backend.rasterize(oneGlyphRun(glyph, ascent), cx::Point{0.0f, 0.0f}, mask, 64, 64, 64);
        }

        const cx::PangoTextBackend::GlyphCacheStats warm = backend.glyphCacheStats();

        STD_INSIST(warm.rasterLoads == 0);
        STD_INSIST(warm.misses == 0);
        STD_INSIST(warm.hits == recent);
    }

    // Gate 3: rasterization stays byte-identical. The cold mask, the warm hit
    // for the same run and a mask drawn again after a cache drop are the same
    // bytes, at two sizes, for the whole shaping corpus and for the
    // id/codepoint fallback.
    STD_TEST(GlyphRasterCacheKeepsRasterizationByteIdentical) {
        cx::PangoTextBackend backend;

        if (!backend.valid()) {
            return;
        }

        const cx::TextStyle styles[2] = {style16, style24};

        for (const cx::TextStyle style : styles) {
            for (const StringView text : shapeCorpus) {
                cx::Glyph glyphs[256];
                const cx::ShapedText shaped = backend.shape(text, style, glyphs, 256);

                backend.clearGlyphCache();

                Buffer cold;
                size_t coldPixels = 0;

                if (!rasterizeInto(backend, shaped, cold, coldPixels)) {
                    continue;
                }

                Buffer warm;
                size_t warmPixels = 0;

                STD_INSIST(rasterizeInto(backend, shaped, warm, warmPixels));
                STD_INSIST(warmPixels == coldPixels);
                STD_INSIST(std::memcmp(cold.data(), warm.data(), coldPixels) == 0);

                // A cleared cache restarts at cell zero, so the third mask is
                // the cold layout again, not a shifted one.
                Buffer recold;
                size_t recoldPixels = 0;

                backend.clearGlyphCache();
                STD_INSIST(rasterizeInto(backend, shaped, recold, recoldPixels));
                STD_INSIST(recoldPixels == coldPixels);
                STD_INSIST(std::memcmp(cold.data(), recold.data(), coldPixels) == 0);
            }
        }

        // Size is part of the key: a 16 px entry must never answer a 24 px draw.
        cx::Glyph smallGlyphs[128];
        cx::Glyph largeGlyphs[128];
        const cx::ShapedText small = backend.shape(glyphCacheLine, style16, smallGlyphs, 128);
        const cx::ShapedText large = backend.shape(glyphCacheLine, style24, largeGlyphs, 128);

        Buffer smallMask;
        size_t smallPixels = 0;
        Buffer largeMask;
        size_t largePixels = 0;

        backend.clearGlyphCache();
        STD_INSIST(rasterizeInto(backend, small, smallMask, smallPixels));
        STD_INSIST(rasterizeInto(backend, large, largeMask, largePixels));

        Buffer smallWarm;
        size_t smallWarmPixels = 0;
        Buffer largeWarm;
        size_t largeWarmPixels = 0;

        STD_INSIST(rasterizeInto(backend, small, smallWarm, smallWarmPixels));
        STD_INSIST(rasterizeInto(backend, large, largeWarm, largeWarmPixels));
        STD_INSIST(smallWarmPixels == smallPixels);
        STD_INSIST(largeWarmPixels == largePixels);
        STD_INSIST(std::memcmp(smallMask.data(), smallWarm.data(), smallPixels) == 0);
        STD_INSIST(std::memcmp(largeMask.data(), largeWarm.data(), largePixels) == 0);
        // The two masks really differ, so a size-agnostic key would have shown.
        STD_INSIST(smallPixels < largePixels);

        // The id/codepoint discriminant: the same run with its shaped ids
        // stripped paints the isolated forms, and the cache must not serve the
        // joined mask for it.
        cx::Glyph arabic[16];
        const cx::ShapedText joined = backend.shape(arabicSalam, style16, arabic, 16);
        cx::Glyph stripped[16];
        const cx::ShapedText isolated = withoutGlyphIds(joined, stripped, 16);

        Buffer joinedMask;
        size_t joinedPixels = 0;
        Buffer isolatedMask;
        size_t isolatedPixels = 0;

        backend.clearGlyphCache();
        STD_INSIST(rasterizeInto(backend, joined, joinedMask, joinedPixels));
        STD_INSIST(rasterizeInto(backend, isolated, isolatedMask, isolatedPixels));

        Buffer isolatedWarm;
        size_t isolatedWarmPixels = 0;

        STD_INSIST(rasterizeInto(backend, isolated, isolatedWarm, isolatedWarmPixels));
        STD_INSIST(isolatedWarmPixels == isolatedPixels);
        STD_INSIST(std::memcmp(isolatedMask.data(), isolatedWarm.data(), isolatedPixels) == 0);
        STD_INSIST(joinedPixels == isolatedPixels);
        STD_INSIST(std::memcmp(joinedMask.data(), isolatedMask.data(), isolatedPixels) != 0);
    }

    // Gate 4a: the cache costs less than it saves. A bounded microbenchmark,
    // not a wall-clock gate for the suite: the cold draw drops the cache first,
    // the warm draw reuses it, and the only assertion is that a warm glyph is
    // measurably cheaper (the counter gate above is the exact one). Numbers for
    // the change report print only under CX_PANGO_GLYPH_BENCH, because the
    // suite's output is diffed three times by accept.sh.
    STD_TEST(GlyphRasterCacheSpeedsUpRepeatedRasterization) {
        cx::PangoTextBackend backend;

        if (!backend.valid()) {
            return;
        }

        cx::Glyph glyphs[128];
        const cx::ShapedText shaped = backend.shape(glyphCacheLine, style16, glyphs, 128);

        STD_INSIST(shaped.count > 40);

        const cx::Size extent = cx::coverageSize(shaped);
        const i32 width = static_cast<i32>(extent.w);
        const i32 height = static_cast<i32>(extent.h);

        STD_INSIST(width > 0 && height > 0);

        Buffer mask;
        mask.grow(static_cast<size_t>(width) * static_cast<size_t>(height));

        u8* pixels = static_cast<u8*>(mask.mutData());

        constexpr u32 coldDraws = 40;
        constexpr u32 warmDraws = 400;

        backend.clearGlyphCache();
        backend.resetGlyphCacheStats();

        const u64 coldStart = cx::nowUs();

        for (u32 step = 0; step < coldDraws; ++step) {
            backend.clearGlyphCache();
            STD_INSIST(backend.rasterize(shaped, cx::Point{0.0f, 0.0f}, pixels, width, height, width));
        }

        const u64 coldUs = cx::nowUs() - coldStart;
        const cx::PangoTextBackend::GlyphCacheStats coldStats = backend.glyphCacheStats();

        STD_INSIST(coldStats.rasterLoads > 0);
        STD_INSIST(coldStats.rasterLoads == coldStats.misses);

        backend.resetGlyphCacheStats();

        const u64 warmStart = cx::nowUs();

        for (u32 step = 0; step < warmDraws; ++step) {
            STD_INSIST(backend.rasterize(shaped, cx::Point{0.0f, 0.0f}, pixels, width, height, width));
        }

        const u64 warmUs = cx::nowUs() - warmStart;
        const cx::PangoTextBackend::GlyphCacheStats warmStats = backend.glyphCacheStats();

        STD_INSIST(warmStats.hits == shaped.count * warmDraws);
        STD_INSIST(warmStats.misses == 0);
        STD_INSIST(warmStats.rasterLoads == 0);

        // Compare per-draw time without dividing: a warm draw must be at least
        // twice as cheap as a cold one, which the removed FreeType load and
        // render comfortably clear.
        STD_INSIST(coldUs * warmDraws >= 2u * warmUs * coldDraws);

        if (getenv("CX_PANGO_GLYPH_BENCH") != nullptr) {
            fprintf(stderr, "pango glyph cache: glyphs=%u cold_draws=%u cold_us=%llu warm_draws=%u warm_us=%llu cold_rasters=%llu warm_rasters=%llu\n", static_cast<unsigned>(shaped.count), static_cast<unsigned>(coldDraws), static_cast<unsigned long long>(coldUs), static_cast<unsigned>(warmDraws), static_cast<unsigned long long>(warmUs), static_cast<unsigned long long>(coldStats.rasterLoads), static_cast<unsigned long long>(warmStats.rasterLoads));
        }
    }

    // Gate 4b: a whole rasterized frame is byte-identical across a cold and a
    // warm glyph cache, and the warm frame neither grows the display list nor
    // the process-wide text scratch nor allocates a Pango object: the cache's
    // arrays are members and no hit allocates or sizes anything.
    STD_TEST(GlyphRasterCacheFrameIsByteIdenticalAndDoesNotAllocate) {
        cx::PangoTextBackend backend;

        if (!backend.valid()) {
            return;
        }

        constexpr i32 width = 640;
        constexpr i32 height = 320;
        const size_t frameBytes = static_cast<size_t>(width) * 4u * static_cast<size_t>(height);

        cx::DrawList list;
        buildTextFrame(list);

        const size_t commands = list.size();
        const size_t commandCapacity = list.capacity();

        backend.clearCache();
        backend.clearGlyphCache();
        backend.resetCacheStats();
        backend.resetGlyphCacheStats();

        Buffer firstPixels;
        cx::Canvas first = prepareRgbaFrame(firstPixels, width, height, cx::rgb(255, 255, 255));

        cx::rasterize(list, first, &backend);

        const cx::PangoTextBackend::GlyphCacheStats cold = backend.glyphCacheStats();
        const cx::TextScratchInfo coldScratch = cx::textScratchInfo();

        STD_INSIST(cold.misses > 0);
        STD_INSIST(cold.rasterLoads > 0);
        STD_INSIST(backend.cacheStats().allocations > 0); // cold shape cache

        backend.resetCacheStats();
        backend.resetGlyphCacheStats();

        Buffer secondPixels;
        cx::Canvas second = prepareRgbaFrame(secondPixels, width, height, cx::rgb(255, 255, 255));

        cx::rasterize(list, second, &backend);

        const cx::PangoTextBackend::GlyphCacheStats warm = backend.glyphCacheStats();
        const cx::TextScratchInfo warmScratch = cx::textScratchInfo();

        STD_INSIST(std::memcmp(firstPixels.data(), secondPixels.data(), frameBytes) == 0);
        STD_INSIST(warm.hits > 0);
        STD_INSIST(warm.misses == 0);
        STD_INSIST(warm.rasterLoads == 0);
        STD_INSIST(warm.evictions == 0);
        STD_INSIST(backend.cacheStats().allocations == 0);
        STD_INSIST(list.size() == commands);
        STD_INSIST(list.capacity() == commandCapacity);
        STD_INSIST(warmScratch.maskBytes == coldScratch.maskBytes);
        STD_INSIST(warmScratch.glyphs == coldScratch.glyphs);
    }

    // B6: levels come from the shaper itself (PangoItem::analysis.level), the
    // line order is mol/text's L2 over those levels, and L4 is visible in the
    // shaped glyph id (Pango/HarfBuzz mirrors the outline, the source codepoint
    // stays logical).
    STD_TEST(MixedRunsCarryShaperLevelsAndLineOrder) {
        cx::PangoTextBackend backend;

        if (!backend.valid()) {
            return;
        }

        cx::Glyph glyphs[32];
        const cx::ShapedText shaped = backend.shape(mixedLatinFirst, style16, glyphs, 32);

        STD_INSIST(shaped.count == 12);
        STD_INSIST(backend.measure(mixedLatinFirst, style16) == shaped.width);

        // "abc " + Hebrew + " def" (bytes 0..3, 4..11, 12..15): the Hebrew run
        // is visually reversed inside the LTR line, so the byte offsets are
        // 0 1 2 3 10 8 6 4 12 13 14 15 and the Latin runs keep level 0.
        static const u32 visual[] = {0, 1, 2, 3, 10, 8, 6, 4, 12, 13, 14, 15};
        static const u32 levels[] = {0, 0, 0, 0, 1, 1, 1, 1, 0, 0, 0, 0};

        for (size_t i = 0; i < shaped.count; ++i) {
            STD_INSIST(glyphs[i].byteOffset == visual[i]);
            STD_INSIST(glyphs[i].level == levels[i]);
        }
    }

    STD_TEST(ArabicDigitsCarryLevelTwoAndSitLeftOfTheWord) {
        cx::PangoTextBackend backend;

        if (!backend.valid()) {
            return;
        }

        // Arabic "salam", a space and "123" in an RTL paragraph: W2 keeps the
        // digits AN and I2 puts them at level 2, so they read left to right on
        // the left of the reversed word.
        const StringView text = u8"\u0633\u0644\u0627\u0645 123";

        cx::Glyph glyphs[16];
        const cx::ShapedText shaped = backend.shape(text, style16, glyphs, 16);

        STD_INSIST(shaped.count > 0);
        STD_INSIST(backend.measure(text, style16) == shaped.width);

        const cx::Glyph* firstDigit = nullptr;
        const cx::Glyph* lastDigit = nullptr;
        cx::f32 arabicRight = 0.0f;

        for (size_t i = 0; i < shaped.count; ++i) {
            const cx::Glyph& glyph = glyphs[i];

            if (glyph.byteOffset >= 9) {
                STD_INSIST(glyph.level == 2);
                if (firstDigit == nullptr) {
                    firstDigit = &glyph;
                }
                lastDigit = &glyph;
            } else {
                STD_INSIST(glyph.level == 1);
                if (glyph.x + glyph.advance > arabicRight) {
                    arabicRight = glyph.x + glyph.advance;
                }
            }
        }

        STD_INSIST(firstDigit != nullptr && lastDigit != nullptr);
        STD_INSIST(firstDigit == &glyphs[0]);
        STD_INSIST(lastDigit->x + lastDigit->advance <= arabicRight);
        STD_INSIST(firstDigit->x < lastDigit->x);
    }

    STD_TEST(RtlBracketUsesTheMirroredShapedGlyph) {
        cx::PangoTextBackend backend;

        if (!backend.valid()) {
            return;
        }

        // The glyph ids of the two ASCII parentheses in an LTR run.
        cx::Glyph ascii[1];
        const cx::ShapedText openShape = backend.shape(u8"(", style16, ascii, 1);
        const u32 openGlyph = ascii[0].glyph;
        const cx::ShapedText closeShape = backend.shape(u8")", style16, ascii, 1);
        const u32 closeGlyph = ascii[0].glyph;

        STD_INSIST(openShape.count == 1 && closeShape.count == 1);
        STD_INSIST(openGlyph != closeGlyph);

        // An RTL paragraph: the logical "(" is the rightmost glyph and the
        // shaper, not mol/text, swaps its outline for ")".
        cx::Glyph glyphs[4];
        const cx::ShapedText shaped = backend.shape(u8"(\u05D0)", style16, glyphs, 4);

        STD_INSIST(shaped.count == 3);

        const cx::Glyph* open = glyphAtCluster(shaped, 0);
        const cx::Glyph* close = glyphAtCluster(shaped, 3);

        STD_INSIST(open != nullptr && close != nullptr);
        STD_INSIST(open->level == 1 && close->level == 1);
        STD_INSIST(open->codepoint == 0x0028u && close->codepoint == 0x0029u);
        STD_INSIST(open->glyph == closeGlyph);
        STD_INSIST(close->glyph == openGlyph);
        STD_INSIST(open->x > close->x);
    }

    // The shaper's item levels and mol/text's own P2/P3+W/N/I resolver agree on
    // the runs the toolkit paints, so the stub and Pango produce the same
    // visual order for the same logical line.
    STD_TEST(ShaperLevelsAgreeWithTheMolTextResolver) {
        cx::PangoTextBackend backend;

        if (!backend.valid()) {
            return;
        }

        const StringView samples[] = {mixedLatinFirst, mixedHebrewFirst, arabicSalam};

        for (const StringView& text : samples) {
            u8 levels[64] = {};
            const size_t count = cx::bidiLevels(text, cx::bidiParagraphLevel(text), levels, 64);

            STD_INSIST(count > 0);

            cx::Glyph glyphs[32];
            const cx::ShapedText shaped = backend.shape(text, style16, glyphs, 32);

            for (size_t i = 0; i < shaped.count; ++i) {
                // The visual run is not in logical order, so map every glyph's
                // byte offset to its code point index from the start.
                u32 offset = 0;
                size_t index = 0;

                while (offset < shaped.glyphs[i].byteOffset && index + 1 < count) {
                    const u8 first = text[offset];

                    offset += first < 0x80u ? 1u : ((first & 0xE0u) == 0xC0u ? 2u : ((first & 0xF0u) == 0xE0u ? 3u : 4u));
                    ++index;
                }

                STD_INSIST(glyphs[i].level == levels[index]);
            }
        }
    }
}

#endif
