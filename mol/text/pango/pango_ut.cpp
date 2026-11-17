#include <mol/text/pango/pango.h>

#include <mol/text/sdl_ttf/ttf.h>
#include <mol/text/text.h>

#include <std/lib/buffer.h>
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
}
#endif
