#include <mol/text/text.h>

#include <std/tst/ut.h>

using namespace stl;

namespace {
    // One stateless backend instance: every test sees exactly the same object.
    cx::StubTextBackend stubBackend;
    const cx::TextBackend& backend = stubBackend;
    const cx::TextStyle style{16.0f};

    bool sameGlyph(const cx::Glyph& l, const cx::Glyph& r) {
        return l.codepoint == r.codepoint && l.byteOffset == r.byteOffset && l.cluster == r.cluster && l.x == r.x && l.advance == r.advance && l.glyph == r.glyph;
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

    // First code point of the UTF-8 sequence at `offset`. Malformed bytes and a
    // truncated tail map to the byte itself, like every decoder in mol/text.
    u32 codepointAt(StringView text, size_t offset) {
        if (offset >= text.length()) {
            return 0;
        }

        const u32 b0 = text[offset];

        if (b0 < 0x80) {
            return b0;
        }

        size_t length = 0;

        if ((b0 & 0xE0u) == 0xC0u) {
            length = 2;
        } else if ((b0 & 0xF0u) == 0xE0u) {
            length = 3;
        } else if ((b0 & 0xF8u) == 0xF0u) {
            length = 4;
        }

        if (length == 0 || offset + length > text.length()) {
            return b0;
        }

        u32 value = b0 & (0x7Fu >> length);

        for (size_t i = 1; i < length; ++i) {
            value = (value << 6) | (text[offset + i] & 0x3Fu);
        }

        return value;
    }

    // Code points that must never start a line: combining marks (Mn/Me),
    // variation selectors and the zero-width joiner. Mirrors what the split
    // logic in mol/text calls an extending code point.
    bool isExtending(u32 codepoint) {
        return (codepoint >= 0x0300u && codepoint <= 0x036Fu) || (codepoint >= 0x0483u && codepoint <= 0x0489u) || (codepoint >= 0x0591u && codepoint <= 0x05BDu) || (codepoint >= 0x0610u && codepoint <= 0x061Au) ||
            (codepoint >= 0x064Bu && codepoint <= 0x065Fu) || (codepoint >= 0x1AB0u && codepoint <= 0x1AFFu) || (codepoint >= 0x20D0u && codepoint <= 0x20FFu) || (codepoint >= 0xFE00u && codepoint <= 0xFE0Fu) ||
            (codepoint >= 0xFE20u && codepoint <= 0xFE2Fu) || codepoint == 0x200Du;
    }

    // True when `offset` starts a whole UTF-8 sequence (a continuation byte
    // never starts a line).
    bool startsCodepoint(StringView text, size_t offset) {
        return offset >= text.length() || (text[offset] & 0xC0u) != 0x80u;
    }

    // Every invariant a layout must satisfy whatever the text and the width:
    // spans are ordered, never empty, never cut a code point or a cluster, and
    // never start or end with a delimiter space.
    void insistLayoutInvariants(StringView text, const cx::LineLayout& layout, const cx::LineSpan* spans) {
        STD_INSIST(layout.count > 0);
        STD_INSIST(layout.height == static_cast<cx::f32>(layout.count) * cx::stubTextMetrics.lineHeight);

        u32 previousEnd = 0;

        for (size_t i = 0; i < layout.stored; ++i) {
            const cx::LineSpan& span = spans[i];

            STD_INSIST(span.begin < span.end || (span.begin == 0 && span.end == 0));
            STD_INSIST(span.end <= text.length());
            STD_INSIST(span.begin >= previousEnd);
            STD_INSIST(startsCodepoint(text, span.begin));
            STD_INSIST(startsCodepoint(text, span.end));
            STD_INSIST(!isExtending(codepointAt(text, span.begin)));

            if (span.begin < span.end) {
                STD_INSIST(text[span.begin] != u8' ');
                STD_INSIST(text[span.end - 1] != u8' ');
            }

            previousEnd = span.end;
        }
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

    // B4: the stub has no shaper, so it must leave Glyph::glyph unset and keep
    // rasterizing its box from the code point. This is the backward-compatibility
    // half of the contract.
    STD_TEST(GlyphsCarryNoShapedId) {
        cx::Glyph glyphs[5];
        const cx::ShapedText shaped = backend.shape(u8"hello", style, glyphs, 5);

        STD_INSIST(shaped.count == 5);

        for (size_t i = 0; i < shaped.count; ++i) {
            STD_INSIST(glyphs[i].glyph == cx::noGlyphId);
        }

        // And the run still inks, one solid box per code point, via the fallback.
        const i32 width = 40;
        const i32 height = 14;
        u8 mask[40 * 14];

        for (size_t i = 0; i < sizeof(mask); ++i) {
            mask[i] = static_cast<u8>(0xCD);
        }

        STD_INSIST(backend.rasterize(shaped, cx::Point{0.0f, 0.0f}, mask, width, height, width));
        STD_INSIST(mask[0] == 255 && mask[width * 13 + 39] == 255);
    }

    // The pre-B4 aggregate spelling still compiles and still means "no id", so a
    // backend that never learned about the field keeps working.
    STD_TEST(FiveFieldAggregateKeepsTheIdUnset) {
        const cx::Glyph legacy{0x41u, 1u, 2u, 3.0f, 4.0f};

        STD_INSIST(legacy.codepoint == 0x41u);
        STD_INSIST(legacy.byteOffset == 1u);
        STD_INSIST(legacy.cluster == 2u);
        STD_INSIST(legacy.x == 3.0f);
        STD_INSIST(legacy.advance == 4.0f);
        STD_INSIST(legacy.glyph == cx::noGlyphId);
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

// M5c: paragraph direction and editing-cluster boundaries. These helpers are
// what the Pango backend uses for its paragraph direction and what String uses
// for caret movement, so they are tested independently of any backend.
STD_TEST_SUITE(TextDirection) {
    STD_TEST(EmptyAndNeutralTextIsNeutral) {
        STD_INSIST(cx::textDirection(u8"") == cx::TextDirection::Neutral);
        STD_INSIST(cx::textDirection(u8"42") == cx::TextDirection::Neutral);
        STD_INSIST(cx::textDirection(u8"  !? ...") == cx::TextDirection::Neutral);
        STD_INSIST(cx::textDirection(u8"\u00AB\u00BB") == cx::TextDirection::Neutral);
        STD_INSIST(cx::textDirection(u8"\U0001F600") == cx::TextDirection::Neutral);
    }

    STD_TEST(FirstStrongCharacterDecidesTheBaseDirection) {
        STD_INSIST(cx::textDirection(u8"Hello") == cx::TextDirection::Ltr);
        STD_INSIST(cx::textDirection(u8"caf\u00E9") == cx::TextDirection::Ltr);
        STD_INSIST(cx::textDirection(u8"\u03B1\u03B2\u03B3") == cx::TextDirection::Ltr);
        STD_INSIST(cx::textDirection(u8"\u043C\u0438\u0440") == cx::TextDirection::Ltr);
        STD_INSIST(cx::textDirection(u8"\u6F22\u5B57") == cx::TextDirection::Ltr);

        STD_INSIST(cx::textDirection(u8"\u05E9\u05DC\u05D5\u05DD") == cx::TextDirection::Rtl);
        STD_INSIST(cx::textDirection(u8"\u0633\u0644\u0627\u0645") == cx::TextDirection::Rtl);
        STD_INSIST(cx::textDirection(u8"\u05E9\u05B8\u05DC\u05D5\u05DD") == cx::TextDirection::Rtl);

        // Leading neutrals are skipped, so punctuation before the first letter
        // does not fix the direction.
        STD_INSIST(cx::textDirection(u8"\u00AB\u05E9\u05DC\u05D5\u05DD\u00BB") == cx::TextDirection::Rtl);
        STD_INSIST(cx::textDirection(u8"42 \u05E9\u05DC\u05D5\u05DD") == cx::TextDirection::Rtl);
        STD_INSIST(cx::textDirection(u8"42 abc") == cx::TextDirection::Ltr);

        // The direct paragraph marks are strong by definition.
        STD_INSIST(cx::textDirection(u8"\u200F") == cx::TextDirection::Rtl);
        STD_INSIST(cx::textDirection(u8"\u200E") == cx::TextDirection::Ltr);
        STD_INSIST(cx::textDirection(u8"\u200Fabc") == cx::TextDirection::Rtl);
        STD_INSIST(cx::textDirection(u8"\u200E\u05E9") == cx::TextDirection::Ltr);

        // Whichever strong character comes first wins.
        STD_INSIST(cx::textDirection(u8"abc \u05E9\u05DC\u05D5\u05DD") == cx::TextDirection::Ltr);
        STD_INSIST(cx::textDirection(u8"\u05E9\u05DC\u05D5\u05DD abc") == cx::TextDirection::Rtl);
    }

    STD_TEST(AsciiAndUtf8ClusterBoundaries) {
        const StringView ascii = u8"abc";

        STD_INSIST(cx::nextClusterBoundary(ascii, 0) == 1);
        STD_INSIST(cx::nextClusterBoundary(ascii, 2) == 3);
        STD_INSIST(cx::nextClusterBoundary(ascii, 3) == 3);
        STD_INSIST(cx::nextClusterBoundary(ascii, 100) == 3);
        STD_INSIST(cx::prevClusterBoundary(ascii, 3) == 2);
        STD_INSIST(cx::prevClusterBoundary(ascii, 1) == 0);
        STD_INSIST(cx::prevClusterBoundary(ascii, 0) == 0);
        STD_INSIST(cx::prevClusterBoundary(ascii, 100) == 2);

        // "éß漢": 7 bytes with code point starts 0, 2, 4. No boundary ever
        // lands inside a sequence.
        const StringView utf8 = u8"\u00E9\u00DF\u6F22";

        STD_INSIST(utf8.length() == 7);
        STD_INSIST(cx::nextClusterBoundary(utf8, 0) == 2);
        STD_INSIST(cx::nextClusterBoundary(utf8, 1) == 2);
        STD_INSIST(cx::nextClusterBoundary(utf8, 2) == 4);
        STD_INSIST(cx::nextClusterBoundary(utf8, 3) == 4);
        STD_INSIST(cx::nextClusterBoundary(utf8, 4) == 7);
        // From inside a sequence the next byte is the next one-byte malformed
        // cluster (an offset inside a code point is never a caret position).
        STD_INSIST(cx::nextClusterBoundary(utf8, 5) == 6);
        STD_INSIST(cx::nextClusterBoundary(utf8, 6) == 7);
        STD_INSIST(cx::prevClusterBoundary(utf8, 7) == 4);
        STD_INSIST(cx::prevClusterBoundary(utf8, 6) == 4);
        STD_INSIST(cx::prevClusterBoundary(utf8, 5) == 4);
        STD_INSIST(cx::prevClusterBoundary(utf8, 4) == 2);
        STD_INSIST(cx::prevClusterBoundary(utf8, 3) == 2);
        STD_INSIST(cx::prevClusterBoundary(utf8, 2) == 0);
        STD_INSIST(cx::prevClusterBoundary(utf8, 1) == 0);

        STD_INSIST(cx::nextClusterBoundary(u8"", 0) == 0);
        STD_INSIST(cx::prevClusterBoundary(u8"", 0) == 0);
    }

    STD_TEST(EmojiSequencesStayInOneCluster) {
        // A ZWJ sequence is one editing cluster: the joiner pulls the next base
        // in, so a shaper (or the font chain) sees the whole sequence.
        const StringView family = u8"\U0001F468\u200D\U0001F469\u200D\U0001F467";

        STD_INSIST(family.length() == 4 + 3 + 4 + 3 + 4);
        STD_INSIST(cx::nextClusterBoundary(family, 0) == family.length());
        STD_INSIST(cx::nextClusterBoundary(family, 4) == family.length());
        STD_INSIST(cx::prevClusterBoundary(family, family.length()) == 0);

        // Two regional indicators are one flag; a third one starts a new cluster.
        const StringView flags = u8"\U0001F1F7\U0001F1FA\U0001F1E9";

        STD_INSIST(cx::nextClusterBoundary(flags, 0) == 8);
        STD_INSIST(cx::nextClusterBoundary(flags, 8) == 12);
        STD_INSIST(cx::prevClusterBoundary(flags, 12) == 8);

        // Skin tone modifiers and the emoji presentation selector extend the
        // base like any other mark; a keycap is base + selector + enclosing mark.
        const StringView toned = u8"\U0001F44D\U0001F3FD";

        STD_INSIST(cx::nextClusterBoundary(toned, 0) == 8);

        const StringView keycap = u8"1\uFE0F\u20E3x";

        STD_INSIST(cx::nextClusterBoundary(keycap, 0) == 7);
        STD_INSIST(cx::nextClusterBoundary(keycap, 7) == 8);
    }

    STD_TEST(CombiningMarksStayInTheirBaseCluster) {
        // "e" + U+0301 + "x": the boundary after the base swallows the mark.
        const StringView latin = u8"e\u0301x";

        STD_INSIST(latin.length() == 4);
        STD_INSIST(cx::nextClusterBoundary(latin, 0) == 3);
        STD_INSIST(cx::nextClusterBoundary(latin, 1) == 3);
        STD_INSIST(cx::nextClusterBoundary(latin, 2) == 3);
        STD_INSIST(cx::nextClusterBoundary(latin, 3) == 4);
        STD_INSIST(cx::prevClusterBoundary(latin, 4) == 3);
        STD_INSIST(cx::prevClusterBoundary(latin, 3) == 0);
        STD_INSIST(cx::prevClusterBoundary(latin, 2) == 0);

        // Hebrew shin + qamats: one editing cluster, two code points.
        const StringView hebrew = u8"\u05E9\u05B8";

        STD_INSIST(hebrew.length() == 4);
        STD_INSIST(cx::nextClusterBoundary(hebrew, 0) == 4);
        STD_INSIST(cx::prevClusterBoundary(hebrew, 4) == 0);
    }

    STD_TEST(BoundariesNeverSplitMalformedUtf8) {
        // 0xC3 0x28 is a truncated two-byte sequence: each byte is its own
        // one-byte code point, exactly like the mol/text decoders.
        static const u8 bytes[] = {static_cast<u8>(0xC3), static_cast<u8>(0x28)};
        const StringView malformed(bytes, sizeof(bytes));

        STD_INSIST(malformed.length() == 2);
        STD_INSIST(cx::nextClusterBoundary(malformed, 0) == 1);
        STD_INSIST(cx::nextClusterBoundary(malformed, 1) == 2);
        STD_INSIST(cx::prevClusterBoundary(malformed, 2) == 1);
        STD_INSIST(cx::prevClusterBoundary(malformed, 1) == 0);
    }

    STD_TEST(BreakLinesKeepsRtlCodePointsWhole) {
        // Two Hebrew words. The stub advances 8 px per code point, so maxWidth
        // 20 splits each 4-code-point word into two 2-code-point lines: the
        // ASCII-space rule and the code-point split boundary are unchanged by
        // the RTL script, and no span boundary lands inside a UTF-8 sequence.
        const StringView rtl = u8"\u05E9\u05DC\u05D5\u05DD \u05E9\u05DC\u05D5\u05DD";
        cx::LineSpan spans[8];
        const cx::LineLayout layout = backend.breakLines(rtl, style, 20.0f, spans, 8);

        STD_INSIST(layout.count == 4);
        STD_INSIST(layout.stored == 4);
        STD_INSIST(!layout.truncated);
        STD_INSIST(layout.height == 4.0f * cx::stubTextMetrics.lineHeight);

        const cx::LineSpan expected[4] = {{0, 4}, {4, 8}, {9, 13}, {13, 17}};

        for (size_t i = 0; i < 4; ++i) {
            STD_INSIST(spans[i].begin == expected[i].begin);
            STD_INSIST(spans[i].end == expected[i].end);
            STD_INSIST((rtl[spans[i].begin] & 0xC0u) != 0x80u);
            STD_INSIST(spans[i].end == rtl.length() || (rtl[spans[i].end] & 0xC0u) != 0x80u);
        }

        // Deterministic across calls, and LTR wrapping is untouched.
        cx::LineSpan again[8];
        const cx::LineLayout repeat = backend.breakLines(rtl, style, 20.0f, again, 8);

        STD_INSIST(repeat.count == layout.count && repeat.height == layout.height);
        for (size_t i = 0; i < 4; ++i) {
            STD_INSIST(again[i].begin == spans[i].begin && again[i].end == spans[i].end);
        }
    }
}

// B7: UAX#14 line breaking. The stub's fixed 8 px advance makes every offset
// predictable, so the expectations are whole spans - never a stored image.
STD_TEST_SUITE(TextBreak) {
    STD_TEST(CombiningMarkNeverStartsALine) {
        // Three clusters of "e" + U+0301; each is 16 px wide (two code points).
        const StringView marked = u8"e\u0301e\u0301e\u0301";

        STD_INSIST(marked.length() == 9);

        cx::LineSpan spans[8]{};

        // Two clusters fit exactly into 32 px, a third one does not.
        const cx::LineLayout wide = backend.breakLines(marked, style, 32.0f, spans, 8);

        STD_INSIST(wide.count == 2);
        STD_INSIST(spans[0].begin == 0 && spans[0].end == 6);
        STD_INSIST(spans[1].begin == 6 && spans[1].end == 9);

        // One cluster does not fit into 8 px; the forced split still keeps base
        // and mark together instead of starting a line with U+0301.
        const cx::LineLayout narrow = backend.breakLines(marked, style, 8.0f, spans, 8);

        STD_INSIST(narrow.count == 3);
        STD_INSIST(spans[0].begin == 0 && spans[0].end == 3);
        STD_INSIST(spans[1].begin == 3 && spans[1].end == 6);
        STD_INSIST(spans[2].begin == 6 && spans[2].end == 9);

        // Hebrew shin + qamats: same rule, another script.
        const StringView hebrew = u8"\u05E9\u05B8\u05DC\u05D5\u05DD";

        const cx::LineLayout rtl = backend.breakLines(hebrew, style, 16.0f, spans, 8);

        STD_INSIST(rtl.count == 3);
        STD_INSIST(spans[0].begin == 0 && spans[0].end == 4);
        STD_INSIST(spans[1].begin == 4 && spans[1].end == 8);
        STD_INSIST(spans[2].begin == 8 && spans[2].end == 10);
    }

    STD_TEST(HyphenGivesABreakOpportunity) {
        cx::LineSpan spans[8]{};

        // "word-" is exactly 40 px, so the hyphen itself ends the first line.
        const cx::LineLayout split = backend.breakLines(u8"word-word", style, 40.0f, spans, 8);

        STD_INSIST(split.count == 2);
        STD_INSIST(spans[0].begin == 0 && spans[0].end == 5);
        STD_INSIST(spans[1].begin == 5 && spans[1].end == 9);

        // At 32 px the base word fills the line; the hyphen may not start the
        // next one, so the forced split absorbs it.
        const cx::LineLayout forced = backend.breakLines(u8"word-word", style, 32.0f, spans, 8);

        STD_INSIST(forced.count == 2);
        STD_INSIST(spans[0].begin == 0 && spans[0].end == 5);
        STD_INSIST(spans[1].begin == 5 && spans[1].end == 9);

        // An em dash (3 bytes) is the same class as the hyphen-minus.
        const cx::LineLayout dash = backend.breakLines(u8"aa\u2014bb", style, 16.0f, spans, 8);

        STD_INSIST(dash.count == 2);
        STD_INSIST(spans[0].begin == 0 && spans[0].end == 5);
        STD_INSIST(spans[1].begin == 5 && spans[1].end == 7);

        for (size_t i = 0; i < forced.stored; ++i) {
            STD_INSIST(codepointAt(u8"word-word", spans[i].begin) != 0x002Du || spans[i].begin == 0);
        }
    }

    STD_TEST(ClosingPunctuationNeverStartsALine) {
        cx::LineSpan spans[8]{};

        // The closer sticks to the word it follows; the opportunity is after it.
        const cx::LineLayout after = backend.breakLines(u8"abc)def", style, 32.0f, spans, 8);

        STD_INSIST(after.count == 2);
        STD_INSIST(spans[0].begin == 0 && spans[0].end == 4);
        STD_INSIST(spans[1].begin == 4 && spans[1].end == 7);

        // Forced: the closer is pulled onto the full line rather than opening
        // the next one.
        const cx::LineLayout forced = backend.breakLines(u8"abcd)ef", style, 32.0f, spans, 8);

        STD_INSIST(forced.count == 2);
        STD_INSIST(spans[0].begin == 0 && spans[0].end == 5);
        STD_INSIST(spans[1].begin == 5 && spans[1].end == 7);

        // A closer after a space run belongs to the text before it too.
        const cx::LineLayout spaced = backend.breakLines(u8"aa  )bb", style, 24.0f, spans, 8);

        STD_INSIST(spaced.count == 2);
        STD_INSIST(spans[0].begin == 0 && spans[0].end == 5);
        STD_INSIST(spans[1].begin == 5 && spans[1].end == 7);
    }

    STD_TEST(OpeningPunctuationNeverEndsALine) {
        cx::LineSpan spans[8]{};
        const StringView text = u8"a (bc";

        // 8 px per line: "a", then "(b" - the opener drags the next cluster
        // onto its line instead of dangling at the end of it.
        const cx::LineLayout layout = backend.breakLines(text, style, 8.0f, spans, 8);

        STD_INSIST(layout.count == 3);
        STD_INSIST(spans[0].begin == 0 && spans[0].end == 1);
        STD_INSIST(spans[1].begin == 2 && spans[1].end == 4);
        STD_INSIST(spans[2].begin == 4 && spans[2].end == 5);

        for (size_t i = 0; i < layout.stored; ++i) {
            STD_INSIST(text[spans[i].end - 1] != u8'(');
        }

        // A break before an opener is allowed, so "(bc" can move down whole.
        const cx::LineLayout moved = backend.breakLines(u8"xx (bc", style, 24.0f, spans, 8);

        STD_INSIST(moved.count == 2);
        STD_INSIST(spans[0].begin == 0 && spans[0].end == 2);
        STD_INSIST(spans[1].begin == 3 && spans[1].end == 6);
    }

    STD_TEST(NbspGluesItsNeighbours) {
        cx::LineSpan spans[8]{};

        // The same word shape twice. The ASCII space is an opportunity, so the
        // break drops it; NBSP is glue, so no opportunity exists there at all.
        const cx::LineLayout space = backend.breakLines(u8"aa bb", style, 32.0f, spans, 8);

        STD_INSIST(space.count == 2);
        STD_INSIST(spans[0].begin == 0 && spans[0].end == 2);
        STD_INSIST(spans[1].begin == 3 && spans[1].end == 5);

        const StringView glued = u8"aa\u00A0bb";

        STD_INSIST(glued.length() == 6);

        // Five code points of 8 px: exactly one line, and the second half of the
        // line is not a break opportunity either (no break after glue).
        const cx::LineLayout whole = backend.breakLines(glued, style, 40.0f, spans, 8);

        STD_INSIST(whole.count == 1);
        STD_INSIST(spans[0].begin == 0 && spans[0].end == 6);

        // Too wide for one line: the emergency split cuts at a cluster
        // boundary and never at the NBSP itself, so the pair never starts a
        // line and no span boundary lands inside the two-byte NBSP.
        const cx::LineLayout tight = backend.breakLines(glued, style, 32.0f, spans, 8);

        STD_INSIST(tight.count == 2);
        STD_INSIST(spans[0].begin == 0 && spans[0].end == 5);
        STD_INSIST(spans[1].begin == 5 && spans[1].end == 6);

        for (size_t i = 0; i < tight.stored; ++i) {
            STD_INSIST(startsCodepoint(glued, spans[i].begin));
            STD_INSIST(startsCodepoint(glued, spans[i].end));
        }

        // Four clusters fit into 24 px, so the cut is right before the last
        // letter and still outside the NBSP.
        const cx::LineLayout narrower = backend.breakLines(glued, style, 24.0f, spans, 8);

        STD_INSIST(narrower.count == 2);
        STD_INSIST(spans[0].begin == 0 && spans[0].end == 4);
        STD_INSIST(spans[1].begin == 4 && spans[1].end == 6);
    }

    STD_TEST(ZeroWidthSpaceGivesABreakOpportunity) {
        cx::LineSpan spans[8]{};
        const StringView text = u8"aa\u200Bbb";

        STD_INSIST(text.length() == 7);

        const cx::LineLayout layout = backend.breakLines(text, style, 32.0f, spans, 8);

        STD_INSIST(layout.count == 2);
        STD_INSIST(spans[0].begin == 0 && spans[0].end == 5);
        STD_INSIST(spans[1].begin == 5 && spans[1].end == 7);
    }

    STD_TEST(ZwjSequenceIsNotSplit) {
        // man + ZWJ + woman: one unbreakable sequence of three code points.
        const StringView family = u8"\U0001F468\u200D\U0001F469x";

        STD_INSIST(family.length() == 12);

        cx::LineSpan spans[8]{};
        const cx::LineLayout layout = backend.breakLines(family, style, 24.0f, spans, 8);

        STD_INSIST(layout.count == 2);
        STD_INSIST(spans[0].begin == 0 && spans[0].end == 11);
        STD_INSIST(spans[1].begin == 11 && spans[1].end == 12);

        // Not even a zero width may cut into the sequence.
        const cx::LineLayout tight = backend.breakLines(family, style, 8.0f, spans, 8);

        STD_INSIST(tight.count == 2);
        STD_INSIST(spans[0].begin == 0 && spans[0].end == 11);
        STD_INSIST(spans[1].begin == 11 && spans[1].end == 12);
    }

    STD_TEST(OverlongWordSplitsAtClusterBoundaries) {
        // A word with no opportunity: "café" written as base + combining acute.
        const StringView word = u8"cafe\u0301cafe\u0301";

        STD_INSIST(word.length() == 12);

        cx::LineSpan spans[8]{};
        const cx::LineLayout layout = backend.breakLines(word, style, 32.0f, spans, 8);

        // "caf" fits (24 px), the accented "e" needs 16 px more, so the first
        // line takes three letters and the other lines start on a base letter.
        STD_INSIST(layout.count == 3);
        STD_INSIST(spans[0].begin == 0 && spans[0].end == 3);
        STD_INSIST(spans[1].begin == 3 && spans[1].end == 8);
        STD_INSIST(spans[2].begin == 8 && spans[2].end == 12);

        for (size_t i = 0; i < layout.stored; ++i) {
            STD_INSIST(startsCodepoint(word, spans[i].begin));
            STD_INSIST(!isExtending(codepointAt(word, spans[i].begin)));
        }

        // The shaped widths are untouched: measure() still equals shape().width.
        const StringView line(word.data() + spans[0].begin, spans[0].end - spans[0].begin);

        STD_INSIST(backend.measure(line, style) == backend.shape(line, style).width);
    }

    STD_TEST(LayoutInvariantsHoldForMixedText) {
        static const StringView samples[] = {
            u8"hello world",
            u8"e\u0301e\u0301e\u0301",
            u8"word-word word",
            u8"aa\u00A0bb cc\u200Bdd",
            u8"\U0001F468\u200D\U0001F469 ok",
            u8"a (bc) def)",
            u8"\u05E9\u05DC\u05D5\u05DD \u05E9\u05DC\u05D5\u05DD",
            u8"\u0633\u0644\u0627\u0645 \u0633\u0644\u0627\u0645",
            u8"((((x",
            u8"\u00AB\u00BB\u00AB\u00BB",
            u8"   ",
            u8"",
        };
        static const cx::f32 widths[] = {-4.0f, 0.0f, 8.0f, 16.0f, 24.0f, 40.0f, 1000.0f};

        for (const StringView& sample : samples) {
            for (const cx::f32 maxWidth : widths) {
                cx::LineSpan first[64]{};
                cx::LineSpan second[64]{};
                const cx::LineLayout a = backend.breakLines(sample, style, maxWidth, first, 64);
                const cx::LineLayout b = backend.breakLines(sample, style, maxWidth, second, 64);

                STD_INSIST(a.count == b.count);
                STD_INSIST(a.height == b.height);
                STD_INSIST(a.stored == b.stored);
                STD_INSIST(a.stored == 64 || a.stored == a.count);
                insistLayoutInvariants(sample, a, first);

                for (size_t i = 0; i < a.stored; ++i) {
                    STD_INSIST(first[i].begin == second[i].begin);
                    STD_INSIST(first[i].end == second[i].end);
                }

                // The whole text is covered in order: spans only skip the
                // delimiter spaces they were allowed to drop.
                u32 covered = 0;

                for (size_t i = 0; i < a.stored; ++i) {
                    for (u32 offset = covered; offset < first[i].begin; ++offset) {
                        STD_INSIST(sample[offset] == u8' ');
                    }

                    covered = first[i].end;
                }

                for (size_t offset = covered; offset < sample.length(); ++offset) {
                    STD_INSIST(sample[offset] == u8' ');
                }

                STD_INSIST(backend.lineCount(sample, style, maxWidth) == a.count);
                STD_INSIST(backend.textHeight(sample, style, maxWidth) == a.height);
            }
        }
    }

    STD_TEST(DelimiterRunsNeverStartALineWithAMark) {
        cx::LineSpan spans[16]{};

        // A mark that follows a delimiter space belongs to the dropped run: it
        // may not be left over at the start of the next line.
        const cx::LineLayout short_ = backend.breakLines(u8"a \u0301b", style, 8.0f, spans, 16);

        STD_INSIST(short_.count == 2);
        STD_INSIST(spans[0].begin == 0 && spans[0].end == 1);
        STD_INSIST(spans[1].begin == 4 && spans[1].end == 5);

        // Same with a whole word before the delimiter run: the run is skipped
        // as clusters, so the caret never lands on the orphan mark.
        const StringView text = u8"aaaaaaaa \u0301b";

        STD_INSIST(text.length() == 12);

        const cx::LineLayout word = backend.breakLines(text, style, 8.0f, spans, 16);

        STD_INSIST(word.count == 9);
        STD_INSIST(spans[7].begin == 7 && spans[7].end == 8);
        STD_INSIST(spans[8].begin == 11 && spans[8].end == 12);
        STD_INSIST(!isExtending(codepointAt(text, spans[8].begin)));

        // A ZWJ sequence never swallows the delimiter space that follows it, so
        // a line never ends with a space because of a joiner.
        const cx::LineLayout joiner = backend.breakLines(u8"a\u200D b", style, 8.0f, spans, 16);

        STD_INSIST(joiner.count == 2);
        STD_INSIST(spans[0].begin == 0 && spans[0].end == 4);
        STD_INSIST(spans[1].begin == 5 && spans[1].end == 6);
    }

    STD_TEST(EmptyAndAllSpaceTextIsOneEmptyLine) {
        cx::LineSpan spans[2]{};

        static const StringView samples[] = {u8"", u8"   "};

        for (const StringView& sample : samples) {
            const cx::LineLayout layout = backend.breakLines(sample, style, 8.0f, spans, 2);

            STD_INSIST(layout.count == 1);
            STD_INSIST(layout.stored == 1);
            STD_INSIST(layout.height == 16.0f);
            STD_INSIST(spans[0].begin == 0 && spans[0].end == 0);
        }
    }
}

// B6: the line-level bidi result as seen through shape(). The stub has no
// shaper, so mol/text itself must assign UAX#9 levels, reorder the run and
// mirror punctuation at odd levels. These tests are the red half: they fail
// without the line reorder (logical order) and without L4 mirroring.
STD_TEST_SUITE(TextBidi) {
    STD_TEST(MixedRunsAreReorderedForTheWholeLine) {
        // "abc " + Hebrew alef/bet/gimel. A Latin paragraph keeps the Latin
        // prefix in place and reverses the RTL run: the visual byte offsets are
        // 0 1 2 3 8 6 4, not the logical 0 1 2 3 4 6 8.
        cx::Glyph glyphs[8];
        const cx::ShapedText shaped = backend.shape(u8"abc \u05D0\u05D1\u05D2", style, glyphs, 8);

        STD_INSIST(shaped.count == 7);
        STD_INSIST(shaped.width == 56.0f);

        static const u32 visual[] = {0, 1, 2, 3, 8, 6, 4};

        for (size_t i = 0; i < shaped.count; ++i) {
            STD_INSIST(glyphs[i].byteOffset == visual[i]);
            STD_INSIST(glyphs[i].x == 8.0f * static_cast<cx::f32>(i));
            // The whole line shares the LTR base level except the Hebrew run.
            STD_INSIST(glyphs[i].level == (i >= 4 ? 1u : 0u));
        }

        // Reordering never changes the shaped width.
        STD_INSIST(backend.measure(u8"abc \u05D0\u05D1\u05D2", style) == shaped.width);
    }

    STD_TEST(RtlPunctuationIsMirroredAtOddLevels) {
        // An RTL paragraph: ( alef ) bet ) — both parentheses sit in the RTL
        // run, so L4 mirrors them; the logical bracket codepoints must not
        // survive into the visual run.
        cx::Glyph glyphs[8];
        const cx::ShapedText shaped = backend.shape(u8"(\u05D0)\u05D1", style, glyphs, 8);

        STD_INSIST(shaped.count == 4);

        const cx::Glyph* open = nullptr;
        const cx::Glyph* close = nullptr;

        for (size_t i = 0; i < shaped.count; ++i) {
            if (glyphs[i].byteOffset == 0) {
                open = &glyphs[i];
            }
            if (glyphs[i].byteOffset == 3) {
                close = &glyphs[i];
            }
        }

        STD_INSIST(open != nullptr && close != nullptr);
        STD_INSIST(open->codepoint == static_cast<u32>(u8')'));
        STD_INSIST(close->codepoint == static_cast<u32>(u8'('));
        STD_INSIST(open->level == 1u && close->level == 1u);

        // The mirroring table is symmetric and leaves non-mirrored characters
        // alone.
        STD_INSIST(cx::mirroredCodepoint(u8'(') == static_cast<u32>(u8')'));
        STD_INSIST(cx::mirroredCodepoint(u8')') == static_cast<u32>(u8'('));
        STD_INSIST(cx::mirroredCodepoint(0x00ABu) == 0x00BBu);
        STD_INSIST(cx::mirroredCodepoint(0x00BBu) == 0x00ABu);
        STD_INSIST(cx::mirroredCodepoint(u8'a') == static_cast<u32>(u8'a'));
    }
}

// The rule-level half of B6: classes, resolved levels, L2 order and the L4
// table are tested directly, without a backend.
STD_TEST_SUITE(TextBidiRules) {
    STD_TEST(BidiClassesCoverTheRulesTheLineNeeds) {
        STD_INSIST(cx::bidiClass(u8'a') == cx::BidiClass::L);
        STD_INSIST(cx::bidiClass(u8'1') == cx::BidiClass::EN);
        STD_INSIST(cx::bidiClass(0x05D0u) == cx::BidiClass::R);   // Hebrew alef
        STD_INSIST(cx::bidiClass(0x0633u) == cx::BidiClass::AL);  // Arabic seen
        STD_INSIST(cx::bidiClass(0x0660u) == cx::BidiClass::AN);  // Arabic-Indic zero
        STD_INSIST(cx::bidiClass(0x0301u) == cx::BidiClass::NSM); // combining acute
        STD_INSIST(cx::bidiClass(u8' ') == cx::BidiClass::WS);
        STD_INSIST(cx::bidiClass(u8',') == cx::BidiClass::CS);
        STD_INSIST(cx::bidiClass(u8'+') == cx::BidiClass::ES);
        STD_INSIST(cx::bidiClass(u8'$') == cx::BidiClass::ET);
        STD_INSIST(cx::bidiClass(u8'(') == cx::BidiClass::ON);
        STD_INSIST(cx::bidiClass(u8'\n') == cx::BidiClass::B);
        STD_INSIST(cx::bidiClass(u8'\t') == cx::BidiClass::S);
        STD_INSIST(cx::bidiClass(0x200Bu) == cx::BidiClass::BN);  // ZWSP
    }

    STD_TEST(BidiLevelsFollowWeakNeutralAndImplicitRules) {
        u8 levels[16] = {};

        // Latin paragraph with an RTL run: the Hebrew run goes to level 1, the
        // neutral space between different directions takes the base level.
        const StringView mixed = u8"abc \u05D0\u05D1\u05D2";

        STD_INSIST(mixed.length() == 10);
        STD_INSIST(cx::bidiParagraphLevel(mixed) == 0);
        STD_INSIST(cx::bidiLevels(mixed, 0, levels, 16) == 7);

        static const u8 mixedLevels[] = {0, 0, 0, 0, 1, 1, 1};

        for (size_t i = 0; i < 7; ++i) {
            STD_INSIST(levels[i] == mixedLevels[i]);
        }

        // W7: a European number after an L is L, so "abc 123" stays level 0.
        STD_INSIST(cx::bidiLevels(u8"abc 123", 0, levels, 16) == 7);

        for (size_t i = 0; i < 7; ++i) {
            STD_INSIST(levels[i] == 0);
        }

        // Hebrew paragraph: the number after the R stays EN and I2 raises it one
        // level; the neutral between R and EN acts as R.
        STD_INSIST(cx::bidiLevels(u8"\u05D0 123", 1, levels, 16) == 5);

        static const u8 rtlNumberLevels[] = {1, 1, 2, 2, 2};

        for (size_t i = 0; i < 5; ++i) {
            STD_INSIST(levels[i] == rtlNumberLevels[i]);
        }

        // Arabic + digits: W2 turns the EN into AN (still level 2 under I2), and
        // the Arabic letters/space resolve to level 1.
        const StringView arabicDigits = u8"\u0633\u0644\u0627\u0645 123";

        STD_INSIST(cx::bidiLevels(arabicDigits, 1, levels, 16) == 8);

        static const u8 arabicLevels[] = {1, 1, 1, 1, 1, 2, 2, 2};

        for (size_t i = 0; i < 8; ++i) {
            STD_INSIST(levels[i] == arabicLevels[i]);
        }

        // Brackets resolve through N1/N2: in an RTL paragraph the pair around a
        // Hebrew letter is RTL at level 1 (and gets mirrored by L4 later).
        STD_INSIST(cx::bidiLevels(u8"(\u05D0)", 1, levels, 16) == 3);
        STD_INSIST(levels[0] == 1 && levels[1] == 1 && levels[2] == 1);

        // Too small a buffer: no partial write, no count.
        STD_INSIST(cx::bidiLevels(mixed, 0, levels, 3) == 0);
        STD_INSIST(cx::bidiLevels(mixed, 0, nullptr, 16) == 0);
    }

    STD_TEST(LineVisualOrderIsTheL2Permutation) {
        u32 order[8] = {};

        // Latin prefix + RTL run: reverse only the level-1 tail.
        const u8 latinFirst[] = {0, 0, 0, 0, 1, 1, 1};

        STD_INSIST(cx::lineVisualOrder(latinFirst, 7, order, 8) == 7);

        static const u32 latinOrder[] = {0, 1, 2, 3, 6, 5, 4};

        for (size_t i = 0; i < 7; ++i) {
            STD_INSIST(order[i] == latinOrder[i]);
        }

        // RTL paragraph with an LTR run: the LTR run is reversed at level 2 and
        // the whole line at level 1, so it ends up leftmost and in reading order.
        const u8 rtlFirst[] = {1, 1, 1, 1, 2, 2, 2};

        STD_INSIST(cx::lineVisualOrder(rtlFirst, 7, order, 8) == 7);

        static const u32 rtlOrder[] = {4, 5, 6, 3, 2, 1, 0};

        for (size_t i = 0; i < 7; ++i) {
            STD_INSIST(order[i] == rtlOrder[i]);
        }

        // A line without an odd level needs no reordering.
        const u8 evenOnly[] = {0, 0, 0, 2, 2, 2};

        STD_INSIST(cx::lineVisualOrder(evenOnly, 6, order, 8) == 6);

        for (size_t i = 0; i < 6; ++i) {
            STD_INSIST(order[i] == i);
        }

        STD_INSIST(cx::lineVisualOrder(latinFirst, 7, order, 3) == 0);
    }

    STD_TEST(ReorderLineReordersLogicalRunsInPlace) {
        cx::BidiRun runs[3] = {
            {0, 4, 0},
            {4, 10, 1},
            {10, 13, 2},
        };

        STD_INSIST(cx::reorderLine(runs, 3) == 3);
        // Level 2 reverses its own run (no-op), then level 1 reverses runs 1..2.
        STD_INSIST(runs[0].begin == 0u && runs[0].level == 0u);
        STD_INSIST(runs[1].begin == 10u && runs[1].level == 2u);
        STD_INSIST(runs[2].begin == 4u && runs[2].level == 1u);
        STD_INSIST(cx::reorderLine(nullptr, 3) == 0);
        STD_INSIST(cx::reorderLine(runs, 0) == 0);
    }

    STD_TEST(RtlShapeKeepsABaseAndItsMarkTogether) {
        // Hebrew alef + qamats + bet: L2 reverses the run, then the cluster's
        // logical order is restored, so the base stays before its mark.
        cx::Glyph glyphs[4];
        const cx::ShapedText shaped = backend.shape(u8"\u05D0\u05B8\u05D1", style, glyphs, 4);

        STD_INSIST(shaped.count == 3);
        STD_INSIST(shaped.width == 24.0f);
        STD_INSIST(glyphs[0].byteOffset == 4u);
        STD_INSIST(glyphs[1].byteOffset == 0u);
        STD_INSIST(glyphs[2].byteOffset == 2u);
        STD_INSIST(glyphs[0].cluster == 4u);
        STD_INSIST(glyphs[1].cluster == 0u && glyphs[2].cluster == 0u);
    }

    STD_TEST(TextAlignOffsetFollowsTheParagraphDirection) {
        STD_INSIST(cx::textAlignOffset(cx::TextAlign::Start, cx::TextDirection::Ltr, 100.0f, 20.0f) == 0.0f);
        STD_INSIST(cx::textAlignOffset(cx::TextAlign::Start, cx::TextDirection::Rtl, 100.0f, 20.0f) == 80.0f);
        STD_INSIST(cx::textAlignOffset(cx::TextAlign::End, cx::TextDirection::Ltr, 100.0f, 20.0f) == 80.0f);
        STD_INSIST(cx::textAlignOffset(cx::TextAlign::End, cx::TextDirection::Rtl, 100.0f, 20.0f) == 0.0f);
        STD_INSIST(cx::textAlignOffset(cx::TextAlign::Center, cx::TextDirection::Ltr, 100.0f, 20.0f) == 40.0f);
        STD_INSIST(cx::textAlignOffset(cx::TextAlign::Center, cx::TextDirection::Rtl, 100.0f, 20.0f) == 40.0f);
        // Neutral reads like LTR, and an over-wide run yields a negative offset
        // instead of clipping the arithmetic.
        STD_INSIST(cx::textAlignOffset(cx::TextAlign::Start, cx::TextDirection::Neutral, 100.0f, 20.0f) == 0.0f);
        STD_INSIST(cx::textAlignOffset(cx::TextAlign::Start, cx::TextDirection::Rtl, 10.0f, 20.0f) == -10.0f);
    }
}
