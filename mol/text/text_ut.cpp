#include <mol/text/text.h>

#include <std/tst/ut.h>

using namespace stl;

namespace {
    // One stateless backend instance: every test sees exactly the same object.
    cx::StubTextBackend stubBackend;
    const cx::TextBackend& backend = stubBackend;
    const cx::TextStyle style{16.0f};

    bool sameGlyph(const cx::Glyph& l, const cx::Glyph& r) {
        return l.codepoint == r.codepoint && l.byteOffset == r.byteOffset && l.cluster == r.cluster && l.x == r.x && l.advance == r.advance;
    }

    bool sameShaped(const cx::ShapedText& l, const cx::ShapedText& r) {
        if (l.count != r.count || l.width != r.width || l.ascent != r.ascent || l.descent != r.descent || l.clusters != r.clusters || l.truncated != r.truncated) {
            return false;
        }

        for (size_t i = 0; i < l.count; ++i) {
            if (!sameGlyph(l.glyphs[i], r.glyphs[i])) {
                return false;
            }
        }

        return true;
    }

    bool sameLayout(const cx::LineLayout& l, const cx::LineLayout& r) {
        return l.count == r.count && l.stored == r.stored && l.height == r.height && l.truncated == r.truncated;
    }

    void fillMask(u8* mask, size_t len, u8 value) {
        for (size_t i = 0; i < len; ++i) {
            mask[i] = value;
        }
    }

    size_t countBytes(const u8* data, size_t len, u8 value) {
        size_t count = 0;

        for (size_t i = 0; i < len; ++i) {
            if (data[i] == value) {
                ++count;
            }
        }

        return count;
    }
}

STD_TEST_SUITE(TextStub) {
    STD_TEST(MetricsAreFixedAndIgnoreStyleSize) {
        const cx::TextMetrics small = backend.metrics(cx::TextStyle{8.0f});
        const cx::TextMetrics large = backend.metrics(cx::TextStyle{64.0f});

        STD_INSIST(small.advance == 8.0f);
        STD_INSIST(small.ascent == 10.0f);
        STD_INSIST(small.descent == 4.0f);
        STD_INSIST(small.lineHeight == 16.0f);
        STD_INSIST(large.advance == small.advance);
        STD_INSIST(large.ascent == small.ascent);
        STD_INSIST(large.descent == small.descent);
        STD_INSIST(large.lineHeight == small.lineHeight);
        STD_INSIST(cx::stubTextMetrics.advance == 8.0f);
        STD_INSIST(cx::stubTextMetrics.ascent == 10.0f);
        STD_INSIST(cx::stubTextMetrics.descent == 4.0f);
        STD_INSIST(cx::stubTextMetrics.lineHeight == 16.0f);
    }

    STD_TEST(MatchClaimsEveryFamily) {
        STD_INSIST(backend.match(u8""));
        STD_INSIST(backend.match(u8"stub"));
        STD_INSIST(backend.match(u8"Inter"));
        STD_INSIST(backend.match(u8"monospace"));
        STD_INSIST(backend.match(u8"Inter") == backend.match(u8"Inter"));
    }

    STD_TEST(ShapeEmptyText) {
        const cx::ShapedText shaped = backend.shape(u8"", style);

        STD_INSIST(shaped.count == 0);
        STD_INSIST(shaped.width == 0.0f);
        STD_INSIST(shaped.ascent == 10.0f);
        STD_INSIST(shaped.descent == 4.0f);
        STD_INSIST(shaped.clusters == 0);
        STD_INSIST(!shaped.truncated);
        STD_INSIST(shaped.glyphs == nullptr);

        cx::Glyph glyphs[2];
        const cx::ShapedText stored = backend.shape(u8"", style, glyphs, 2);

        STD_INSIST(stored.count == 0);
        STD_INSIST(stored.glyphs == glyphs);
        STD_INSIST(!stored.truncated);
    }

    STD_TEST(ShapeAdvancesAndClusters) {
        cx::Glyph glyphs[5];
        const cx::ShapedText shaped = backend.shape(u8"hello", style, glyphs, 5);

        STD_INSIST(shaped.glyphs == glyphs);
        STD_INSIST(shaped.count == 5);
        STD_INSIST(shaped.clusters == 5);
        STD_INSIST(shaped.width == 40.0f);
        STD_INSIST(shaped.ascent == 10.0f);
        STD_INSIST(shaped.descent == 4.0f);
        STD_INSIST(!shaped.truncated);
        STD_INSIST(glyphs[0].codepoint == static_cast<u32>(u8'h'));
        STD_INSIST(glyphs[1].codepoint == static_cast<u32>(u8'e'));
        STD_INSIST(glyphs[2].codepoint == static_cast<u32>(u8'l'));
        STD_INSIST(glyphs[3].codepoint == static_cast<u32>(u8'l'));
        STD_INSIST(glyphs[4].codepoint == static_cast<u32>(u8'o'));

        for (size_t i = 0; i < shaped.count; ++i) {
            STD_INSIST(glyphs[i].cluster == i);
            STD_INSIST(glyphs[i].byteOffset == i);
            STD_INSIST(glyphs[i].x == 8.0f * static_cast<cx::f32>(i));
            STD_INSIST(glyphs[i].advance == 8.0f);
        }

        // Offsets are contiguous in bytes for ASCII.
        for (size_t i = 0; i + 1 < shaped.count; ++i) {
            STD_INSIST(glyphs[i].byteOffset + 1 == glyphs[i + 1].byteOffset);
        }
    }

    STD_TEST(ShapeCountsCharactersNotBytes) {
        cx::Glyph glyphs[3];
        const cx::ShapedText shaped = backend.shape(u8"\u00e9a\U0001F600", style, glyphs, 3);

        STD_INSIST(shaped.count == 3);
        STD_INSIST(shaped.width == 24.0f);
        STD_INSIST(shaped.clusters == 3);
        STD_INSIST(glyphs[0].codepoint == 0xE9u);
        STD_INSIST(glyphs[0].byteOffset == 0);
        STD_INSIST(glyphs[0].x == 0.0f);
        STD_INSIST(glyphs[1].codepoint == static_cast<u32>(u8'a'));
        STD_INSIST(glyphs[1].byteOffset == 2);
        STD_INSIST(glyphs[1].x == 8.0f);
        STD_INSIST(glyphs[2].codepoint == 0x1F600u);
        STD_INSIST(glyphs[2].byteOffset == 3);
        STD_INSIST(glyphs[2].x == 16.0f);
    }

    STD_TEST(ShapeTreatsMalformedUtf8AsOneByte) {
        cx::Glyph glyph{};
        const cx::ShapedText shaped = backend.shape(u8"\xFF", style, &glyph, 1);

        STD_INSIST(shaped.count == 1);
        STD_INSIST(shaped.width == 8.0f);
        STD_INSIST(glyph.codepoint == 0xFFu);
        STD_INSIST(glyph.byteOffset == 0);
    }

    STD_TEST(ShapeTruncatesAtGlyphCapacity) {
        cx::Glyph glyphs[1];
        const cx::ShapedText shaped = backend.shape(u8"abc", style, glyphs, 1);

        STD_INSIST(shaped.count == 1);
        STD_INSIST(shaped.clusters == 3);
        STD_INSIST(shaped.width == 24.0f);
        STD_INSIST(shaped.truncated);
        STD_INSIST(glyphs[0].byteOffset == 0);

        cx::Glyph room[4];
        const cx::ShapedText whole = backend.shape(u8"abc", style, room, 4);

        STD_INSIST(whole.count == 3);
        STD_INSIST(!whole.truncated);
    }

    STD_TEST(ShapeIsRepeatable) {
        cx::Glyph first[3];
        cx::Glyph second[3];
        const cx::ShapedText a = backend.shape(u8"abc", style, first, 3);
        const cx::ShapedText b = backend.shape(u8"abc", style, second, 3);

        STD_INSIST(sameShaped(a, b));

        for (size_t i = 0; i < a.count; ++i) {
            STD_INSIST(sameGlyph(first[i], second[i]));
        }
    }

    STD_TEST(MeasureMatchesShapeWidth) {
        STD_INSIST(backend.measure(u8"1234", style) == 32.0f);
        STD_INSIST(backend.measure(u8"", style) == 0.0f);

        const cx::ShapedText shaped = backend.shape(u8"1234", style);

        STD_INSIST(shaped.count == 0);
        STD_INSIST(shaped.glyphs == nullptr);
        STD_INSIST(shaped.width == 32.0f);
        STD_INSIST(shaped.clusters == 4);
    }

    STD_TEST(BreakLinesKeepsShortTextOnOneLine) {
        cx::LineSpan spans[4]{};
        const cx::LineLayout layout = backend.breakLines(u8"hello world", style, 100.0f, spans, 4);

        STD_INSIST(layout.count == 1);
        STD_INSIST(layout.stored == 1);
        STD_INSIST(layout.height == 16.0f);
        STD_INSIST(!layout.truncated);
        STD_INSIST(spans[0].begin == 0);
        STD_INSIST(spans[0].end == 11);
    }

    STD_TEST(BreakLinesWrapsAtSpaces) {
        cx::LineSpan spans[4]{};
        const cx::LineLayout layout = backend.breakLines(u8"hello world", style, 40.0f, spans, 4);

        STD_INSIST(layout.count == 2);
        STD_INSIST(layout.stored == 2);
        STD_INSIST(layout.height == 32.0f);
        STD_INSIST(spans[0].begin == 0);
        STD_INSIST(spans[0].end == 5);
        STD_INSIST(spans[1].begin == 6);
        STD_INSIST(spans[1].end == 11);
    }

    STD_TEST(BreakLinesExactFitStaysOnOneLine) {
        cx::LineSpan spans[4]{};
        const cx::LineLayout exact = backend.breakLines(u8"ab cd", style, 40.0f, spans, 4);

        STD_INSIST(exact.count == 1);
        STD_INSIST(spans[0].end == 5);

        const cx::LineLayout tight = backend.breakLines(u8"ab cd", style, 32.0f, spans, 4);

        STD_INSIST(tight.count == 2);
        STD_INSIST(spans[0].begin == 0);
        STD_INSIST(spans[0].end == 2);
        STD_INSIST(spans[1].begin == 3);
        STD_INSIST(spans[1].end == 5);
    }

    STD_TEST(BreakLinesSplitsLongWordByCharacter) {
        cx::LineSpan spans[8]{};
        const cx::LineLayout layout = backend.breakLines(u8"abcdefghij", style, 24.0f, spans, 8);

        STD_INSIST(layout.count == 4);
        STD_INSIST(layout.stored == 4);
        STD_INSIST(layout.height == 64.0f);
        STD_INSIST(spans[0].begin == 0);
        STD_INSIST(spans[0].end == 3);
        STD_INSIST(spans[1].begin == 3);
        STD_INSIST(spans[1].end == 6);
        STD_INSIST(spans[2].begin == 6);
        STD_INSIST(spans[2].end == 9);
        STD_INSIST(spans[3].begin == 9);
        STD_INSIST(spans[3].end == 10);
    }

    STD_TEST(BreakLinesLetsAWordJoinTheLastSplitChunk) {
        cx::LineSpan spans[8]{};
        const cx::LineLayout layout = backend.breakLines(u8"abcdefg x", style, 24.0f, spans, 8);

        STD_INSIST(layout.count == 3);
        STD_INSIST(spans[0].begin == 0);
        STD_INSIST(spans[0].end == 3);
        STD_INSIST(spans[1].begin == 3);
        STD_INSIST(spans[1].end == 6);
        STD_INSIST(spans[2].begin == 6);
        STD_INSIST(spans[2].end == 9);
    }

    STD_TEST(BreakLinesEmptyAndAllSpacesAreOneEmptyLine) {
        cx::LineSpan spans[4]{};

        const cx::LineLayout empty = backend.breakLines(u8"", style, 100.0f, spans, 4);

        STD_INSIST(empty.count == 1);
        STD_INSIST(empty.stored == 1);
        STD_INSIST(empty.height == 16.0f);
        STD_INSIST(!empty.truncated);
        STD_INSIST(spans[0].begin == 0);
        STD_INSIST(spans[0].end == 0);

        const cx::LineLayout spaces = backend.breakLines(u8"   ", style, 100.0f, spans, 4);

        STD_INSIST(spaces.count == 1);
        STD_INSIST(spans[0].begin == 0);
        STD_INSIST(spans[0].end == 0);
    }

    STD_TEST(BreakLinesReportsTruncatedSpanBuffer) {
        cx::LineSpan small[2]{};
        const cx::LineLayout partial = backend.breakLines(u8"abc def ghi", style, 32.0f, small, 2);

        STD_INSIST(partial.count == 3);
        STD_INSIST(partial.stored == 2);
        STD_INSIST(partial.height == 48.0f);
        STD_INSIST(partial.truncated);
        STD_INSIST(small[0].begin == 0);
        STD_INSIST(small[0].end == 3);
        STD_INSIST(small[1].begin == 4);
        STD_INSIST(small[1].end == 7);

        cx::LineSpan full[4]{};
        const cx::LineLayout whole = backend.breakLines(u8"abc def ghi", style, 32.0f, full, 4);

        STD_INSIST(whole.count == 3);
        STD_INSIST(whole.stored == 3);
        STD_INSIST(!whole.truncated);
        STD_INSIST(full[2].begin == 8);
        STD_INSIST(full[2].end == 11);
    }

    STD_TEST(BreakLinesSkipsRunsOfSpaces) {
        cx::LineSpan spans[4]{};
        const cx::LineLayout layout = backend.breakLines(u8"a  b", style, 16.0f, spans, 4);

        STD_INSIST(layout.count == 2);
        STD_INSIST(spans[0].begin == 0);
        STD_INSIST(spans[0].end == 1);
        STD_INSIST(spans[1].begin == 3);
        STD_INSIST(spans[1].end == 4);
    }

    STD_TEST(BreakLinesZeroWidthFallsBackToOneCharacterPerLine) {
        cx::LineSpan spans[4]{};
        const cx::LineLayout layout = backend.breakLines(u8"abc", style, 0.0f, spans, 4);

        STD_INSIST(layout.count == 3);
        STD_INSIST(spans[0].begin == 0);
        STD_INSIST(spans[0].end == 1);
        STD_INSIST(spans[1].begin == 1);
        STD_INSIST(spans[1].end == 2);
        STD_INSIST(spans[2].begin == 2);
        STD_INSIST(spans[2].end == 3);

        const cx::LineLayout negative = backend.breakLines(u8"abc", style, -5.0f, spans, 4);

        STD_INSIST(negative.count == 3);
    }

    STD_TEST(BreakLinesIsRepeatable) {
        cx::LineSpan first[8]{};
        cx::LineSpan second[8]{};
        const cx::LineLayout a = backend.breakLines(u8"abc def ghi longword", style, 32.0f, first, 8);
        const cx::LineLayout b = backend.breakLines(u8"abc def ghi longword", style, 32.0f, second, 8);

        STD_INSIST(sameLayout(a, b));
        STD_INSIST(a.stored == 5);

        for (size_t i = 0; i < a.stored; ++i) {
            STD_INSIST(first[i].begin == second[i].begin);
            STD_INSIST(first[i].end == second[i].end);
        }
    }

    STD_TEST(LineCountAndTextHeightMatchBreakLines) {
        STD_INSIST(backend.lineCount(u8"abc def ghi", style, 32.0f) == 3);
        STD_INSIST(backend.textHeight(u8"abc def ghi", style, 32.0f) == 48.0f);
        STD_INSIST(backend.lineCount(u8"", style, 32.0f) == 1);
        STD_INSIST(backend.textHeight(u8"", style, 32.0f) == 16.0f);
    }

    STD_TEST(CoverageSizeUsesWholePixels) {
        cx::Glyph glyphs[2];
        const cx::ShapedText shaped = backend.shape(u8"ab", style, glyphs, 2);
        const cx::Size size = cx::coverageSize(shaped);

        STD_INSIST(size.w == 16.0f);
        STD_INSIST(size.h == 14.0f);

        const cx::ShapedText empty = backend.shape(u8"", style);
        const cx::Size emptySize = cx::coverageSize(empty);

        STD_INSIST(emptySize.w == 0.0f);
        STD_INSIST(emptySize.h == 14.0f);
    }

    STD_TEST(RasterizeFillsEveryCoveragePixel) {
        cx::Glyph glyphs[2];
        const cx::ShapedText shaped = backend.shape(u8"ab", style, glyphs, 2);
        u8 mask[16 * 14];

        fillMask(mask, sizeof(mask), static_cast<u8>(0xAA));
        STD_INSIST(backend.rasterize(shaped, cx::Point{0.0f, 0.0f}, mask, 16, 14, 16));
        STD_INSIST(countBytes(mask, sizeof(mask), static_cast<u8>(255)) == sizeof(mask));
        STD_INSIST(countBytes(mask, sizeof(mask), static_cast<u8>(0)) == 0);
        STD_INSIST(countBytes(mask, sizeof(mask), static_cast<u8>(0xAA)) == 0);
    }

    STD_TEST(RasterizeClipsAtMaskEdges) {
        cx::Glyph glyphs[2];
        const cx::ShapedText shaped = backend.shape(u8"ab", style, glyphs, 2);
        u8 mask[20 * 20];

        fillMask(mask, sizeof(mask), static_cast<u8>(0xAA));
        STD_INSIST(backend.rasterize(shaped, cx::Point{2.0f, 3.0f}, mask, 20, 20, 20));

        STD_INSIST(mask[3 * 20 + 2] == static_cast<u8>(255));
        STD_INSIST(mask[3 * 20 + 10] == static_cast<u8>(255));
        STD_INSIST(mask[3 * 20 + 1] == static_cast<u8>(0));
        STD_INSIST(mask[3 * 20 + 18] == static_cast<u8>(0));
        STD_INSIST(mask[2 * 20 + 2] == static_cast<u8>(0));
        STD_INSIST(mask[17 * 20 + 2] == static_cast<u8>(0));
        STD_INSIST(countBytes(mask, sizeof(mask), static_cast<u8>(255)) == 2 * 8 * 14);
        STD_INSIST(countBytes(mask, sizeof(mask), static_cast<u8>(0xAA)) == 0);
    }

    STD_TEST(RasterizeKeepsStridePadding) {
        cx::Glyph glyph{};
        const cx::ShapedText shaped = backend.shape(u8"a", style, &glyph, 1);
        u8 mask[4 * 12];

        fillMask(mask, sizeof(mask), static_cast<u8>(0xAA));
        STD_INSIST(backend.rasterize(shaped, cx::Point{0.0f, 0.0f}, mask, 8, 4, 12));

        for (size_t y = 0; y < 4; ++y) {
            for (size_t x = 0; x < 8; ++x) {
                STD_INSIST(mask[y * 12 + x] == static_cast<u8>(255));
            }

            for (size_t x = 8; x < 12; ++x) {
                STD_INSIST(mask[y * 12 + x] == static_cast<u8>(0xAA));
            }
        }
    }

    STD_TEST(RasterizeRejectsInvalidInput) {
        cx::Glyph glyph{};
        const cx::ShapedText shaped = backend.shape(u8"a", style, &glyph, 1);
        const cx::ShapedText empty = backend.shape(u8"", style);
        const cx::ShapedText measured = backend.shape(u8"a", style);
        u8 mask[64];

        fillMask(mask, sizeof(mask), static_cast<u8>(0xAA));
        STD_INSIST(!backend.rasterize(shaped, cx::Point{0.0f, 0.0f}, nullptr, 8, 8, 8));
        STD_INSIST(!backend.rasterize(shaped, cx::Point{0.0f, 0.0f}, mask, 0, 8, 8));
        STD_INSIST(!backend.rasterize(shaped, cx::Point{0.0f, 0.0f}, mask, 8, 0, 8));
        STD_INSIST(!backend.rasterize(shaped, cx::Point{0.0f, 0.0f}, mask, 8, 8, 7));
        STD_INSIST(!backend.rasterize(empty, cx::Point{0.0f, 0.0f}, mask, 8, 8, 8));
        STD_INSIST(!backend.rasterize(measured, cx::Point{0.0f, 0.0f}, mask, 8, 8, 8));
        STD_INSIST(countBytes(mask, sizeof(mask), static_cast<u8>(0xAA)) == sizeof(mask));
    }
}
