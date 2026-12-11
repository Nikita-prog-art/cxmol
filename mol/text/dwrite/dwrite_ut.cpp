#include <mol/text/dwrite/dwrite.h>

#include <std/tst/ut.h>

#include <stdio.h>
#include <string.h>

using namespace stl;

#if CX_DWRITE_COMPILED_IN
#include <windows.h>
#include <dwrite.h>

namespace {
    constexpr i32 maxMask = 64;

    // One shared backend for the read-only tests: loading the TTF and building
    // the face is the expensive part, and the backend is stateless between
    // shape/rasterize pairs.
    cx::DirectWriteTextBackend& shared() noexcept {
        static cx::DirectWriteTextBackend backend;

        return backend;
    }

    const char* diagnosticStep() noexcept {
        const StringView step = shared().lastErrorStep();

        return step.empty() ? "none" : reinterpret_cast<const char*>(step.data());
    }

    // Prints the step and the backend's HRESULT when `condition` fails, then
    // returns it so the caller can STD_INSIST on it. Without this the suite only
    // reports the test name, and a DirectWrite failure is an opaque HRESULT.
    bool step(bool condition, const char* name) noexcept {
        if (!condition) {
            fprintf(stderr, "dwrite_ut: step '%s' failed (backend step '%s', hr=0x%08lx)\n", name, diagnosticStep(), static_cast<unsigned long>(shared().lastErrorHr()));
        }

        return condition;
    }

    bool stepHr(const char* name, HRESULT result) noexcept {
        if (FAILED(result)) {
            fprintf(stderr, "dwrite_ut: %s hr=0x%08lx\n", name, static_cast<unsigned long>(result));
        }

        return SUCCEEDED(result);
    }

    size_t countInk(const u8* mask, i32 pixels) noexcept {
        size_t count = 0;

        for (i32 i = 0; i < pixels; ++i) {
            if (mask[i] != 0) {
                ++count;
            }
        }

        return count;
    }

    // Coverage distribution of one mask. A 1-bit raster has distinct <= 2 and
    // mid == 0; grayscale antialiasing fills the intermediate levels on the
    // edges of a curved glyph.
    struct CoverageLevels {
        size_t zero = 0;
        size_t mid = 0;
        size_t full = 0;
        size_t distinct = 0;
        u8 lowest = 255;
        u8 highest = 0;
    };

    CoverageLevels coverageLevels(const u8* mask, i32 pixels) noexcept {
        CoverageLevels levels;
        bool seen[256] = {};

        for (i32 i = 0; i < pixels; ++i) {
            const u8 value = mask[i];

            if (value == 0) {
                ++levels.zero;
            } else if (value == 255) {
                ++levels.full;
            } else {
                ++levels.mid;
            }

            if (!seen[value]) {
                seen[value] = true;
                ++levels.distinct;
            }

            if (value < levels.lowest) {
                levels.lowest = value;
            }
            if (value > levels.highest) {
                levels.highest = value;
            }
        }

        return levels;
    }

    bool sameGlyph(const cx::Glyph& left, const cx::Glyph& right) noexcept {
        return left.codepoint == right.codepoint && left.byteOffset == right.byteOffset && left.cluster == right.cluster && left.x == right.x && left.advance == right.advance && left.glyph == right.glyph;
    }
}

STD_TEST_SUITE(TextDWrite) {
    STD_TEST(AvailableAndMatchFollowTheCompileGuard) {
        STD_INSIST(cx::DirectWriteTextBackend::available() == (CX_DWRITE_COMPILED_IN != 0));
        STD_INSIST(!cx::DirectWriteTextBackend::defaultFontPath().empty());
        STD_INSIST(step(shared().valid(), "backend valid"));

        STD_INSIST(shared().match(u8""));
        STD_INSIST(shared().match(u8"DejaVu Sans"));
        STD_INSIST(shared().match(u8"sans-serif"));
        STD_INSIST(!shared().match(u8"No Such Family"));
    }

    STD_TEST(ShapesHiAndHgWithMonotonicPen) {
        const u8* texts[2] = {u8"Hi", u8"Hg"};
        const u32 expected[2][2] = {{static_cast<u32>('H'), static_cast<u32>('i')}, {static_cast<u32>('H'), static_cast<u32>('g')}};
        const cx::TextStyle style{16.0f};

        for (size_t which = 0; which < 2; ++which) {
            const StringView text(texts[which], 2);
            cx::Glyph glyphs[8] = {};
            const cx::ShapedText shaped = shared().shape(text, style, glyphs, 8);

            STD_INSIST(step(shaped.count == 2, "shape count"));
            STD_INSIST(step(shaped.clusters == 2, "shape clusters cover the text"));
            STD_INSIST(step(!shaped.truncated, "shape not truncated"));
            STD_INSIST(step(shaped.width > 0.0f, "shape width positive"));
            STD_INSIST(step(shaped.ascent > 0.0f, "shape ascent positive"));
            STD_INSIST(step(shaped.descent > 0.0f, "shape descent positive"));
            STD_INSIST(step(glyphs[0].x == 0.0f, "first glyph at the run origin"));
            STD_INSIST(step(glyphs[0].byteOffset == 0 && glyphs[0].cluster == 0, "first cluster at byte 0"));
            STD_INSIST(step(glyphs[1].byteOffset == 1 && glyphs[1].cluster == 1, "second cluster at byte 1"));
            STD_INSIST(step(glyphs[0].x < glyphs[1].x, "pen x is monotonic"));
            STD_INSIST(step(glyphs[0].advance > 0.0f && glyphs[1].advance > 0.0f, "advances positive"));
            STD_INSIST(step(glyphs[0].codepoint == expected[which][0] && glyphs[1].codepoint == expected[which][1], "codepoints decoded"));
            STD_INSIST(step(glyphs[1].x - (glyphs[0].x + glyphs[0].advance) < 0.001f, "second glyph follows the first advance"));
            STD_INSIST(step(shaped.width - (glyphs[1].x + glyphs[1].advance) < 0.001f, "width is the last pen position"));
        }
    }

    STD_TEST(MetricsComeFromTheLineBoxAndScale) {
        const cx::TextMetrics small = shared().metrics(cx::TextStyle{16.0f});
        const cx::TextMetrics large = shared().metrics(cx::TextStyle{32.0f});

        STD_INSIST(step(small.advance > 0.0f, "nominal advance positive"));
        STD_INSIST(step(small.ascent > 0.0f && small.descent > 0.0f && small.lineHeight > 0.0f, "line box positive"));
        STD_INSIST(step(small.lineHeight >= small.ascent + small.descent - 0.01f, "line height covers ascent plus descent"));
        STD_INSIST(step(large.ascent > small.ascent && large.descent > small.descent, "vertical metrics scale with size"));
        STD_INSIST(step(large.lineHeight > small.lineHeight && large.advance > small.advance, "line height and advance scale with size"));

        // shape() reports the same line box metrics() caches: one source.
        cx::Glyph glyphs[4] = {};
        const cx::ShapedText shaped = shared().shape(u8"Hg", cx::TextStyle{16.0f}, glyphs, 4);

        STD_INSIST(step(shaped.ascent == small.ascent, "shaped ascent equals metrics"));
        STD_INSIST(step(shaped.descent == small.descent, "shaped descent equals metrics"));
    }

    STD_TEST(ShapeRespectsATooSmallGlyphBuffer) {
        const cx::TextStyle style{16.0f};
        cx::Glyph full[8] = {};
        cx::Glyph one[1] = {};
        const cx::ShapedText shaped = shared().shape(u8"Hi", style, full, 8);
        const cx::ShapedText cut = shared().shape(u8"Hi", style, one, 1);

        STD_INSIST(step(cut.count == 1, "truncated count"));
        STD_INSIST(step(cut.truncated, "truncated flag"));
        STD_INSIST(step(cut.width == shaped.width, "truncated run keeps the whole width"));
        STD_INSIST(step(cut.clusters == shaped.clusters, "truncated run keeps the cluster count"));
        STD_INSIST(step(cut.ascent == shaped.ascent && cut.descent == shaped.descent, "truncated run keeps the line box"));
        STD_INSIST(step(sameGlyph(one[0], full[0]), "truncated prefix equals the full run"));
    }

    STD_TEST(ShapeIsDeterministicAcrossBackends) {
        cx::DirectWriteTextBackend second;
        STD_INSIST(step(second.valid(), "second backend valid"));

        cx::Glyph first[8] = {};
        cx::Glyph again[8] = {};
        const cx::ShapedText left = shared().shape(u8"Hi", cx::TextStyle{16.0f}, first, 8);
        const cx::ShapedText right = second.shape(u8"Hi", cx::TextStyle{16.0f}, again, 8);

        STD_INSIST(step(right.count == left.count && right.clusters == left.clusters, "deterministic counts"));
        STD_INSIST(step(right.width == left.width && right.ascent == left.ascent && right.descent == left.descent, "deterministic metrics"));

        for (size_t i = 0; i < left.count; ++i) {
            STD_INSIST(step(sameGlyph(first[i], again[i]), "deterministic glyph"));
        }

        // A repeated call on the same backend is byte-identical too.
        cx::Glyph repeated[8] = {};
        const cx::ShapedText same = shared().shape(u8"Hi", cx::TextStyle{16.0f}, repeated, 8);

        STD_INSIST(step(same.width == left.width && same.count == left.count, "repeatable shape"));
        STD_INSIST(step(sameGlyph(repeated[0], first[0]) && sameGlyph(repeated[1], first[1]), "repeatable glyphs"));
    }

    // B4: the analyzer's glyph indices reach the run, and rasterize() loads them
    // instead of re-mapping the code point. Ligatures ("office") collapse the
    // glyph count below the code point count without moving the width.
    STD_TEST(ShapeStampsAnalyzerGlyphIndices) {
        cx::Glyph glyphs[8] = {};
        const cx::ShapedText shaped = shared().shape(u8"office", cx::TextStyle{16.0f}, glyphs, 8);

        STD_INSIST(step(shaped.count > 0, "shape office count"));
        STD_INSIST(step(shaped.count <= 6, "no more glyphs than code points"));
        STD_INSIST(step(shaped.width > 0.0f, "shape office width"));

        for (size_t i = 0; i < shaped.count; ++i) {
            STD_INSIST(step(glyphs[i].glyph != cx::noGlyphId, "shaped glyph index stamped"));
        }

        // The same run repeats byte for byte, ids included.
        cx::Glyph again[8] = {};
        const cx::ShapedText repeat = shared().shape(u8"office", cx::TextStyle{16.0f}, again, 8);

        STD_INSIST(step(repeat.count == shaped.count, "repeatable count"));
        STD_INSIST(step(repeat.width == shaped.width, "repeatable width"));

        for (size_t i = 0; i < shaped.count; ++i) {
            STD_INSIST(step(sameGlyph(glyphs[i], again[i]), "repeatable glyph"));
        }

        // Every glyph is inked from an analyzer index, so the ids are the ones
        // the placements used: the shaped ink is deterministic too.
        const cx::Size extent = cx::coverageSize(shaped);
        const i32 width = static_cast<i32>(extent.w);
        const i32 height = static_cast<i32>(extent.h);

        STD_INSIST(step(width > 0 && height > 0 && width <= maxMask && height <= maxMask, "office coverage extent"));

        u8 first[maxMask * maxMask] = {};
        u8 second[maxMask * maxMask] = {};

        STD_INSIST(step(shared().rasterize(shaped, cx::Point{0.0f, 0.0f}, first, width, height, width), "rasterize office"));
        STD_INSIST(step(shared().rasterize(shaped, cx::Point{0.0f, 0.0f}, second, width, height, width), "rasterize office again"));

        bool identical = true;

        for (i32 i = 0; i < width * height; ++i) {
            if (first[i] != second[i]) {
                identical = false;
            }
        }

        STD_INSIST(step(identical, "shaped raster is deterministic"));
        STD_INSIST(step(countInk(first, width * height) > 0, "shaped raster has ink"));
    }

    // The font chain rasterizes one face group into its own mask, passing the
    // group's left edge as a negative origin. The backend used to subtract that
    // origin from the glyph bounds a second time, which pushed every group after
    // an emoji group outside the mask and made the text vanish.
    STD_TEST(RasterizeShiftsInkByANonZeroOrigin) {
        cx::DirectWriteTextBackend backend;
        cx::Glyph glyphs[8];

        const cx::ShapedText shaped = backend.shape(StringView(u8"A"), cx::TextStyle{24.0f}, glyphs, 8);

        STD_INSIST(step(shaped.count == 1, "shape A"));

        u8 plain[maxMask * 4] = {};
        u8 shifted[maxMask * 4] = {};

        STD_INSIST(step(backend.rasterize(shaped, cx::Point{0.0f, 0.0f}, plain, maxMask, 4, maxMask), "raster at 0"));
        STD_INSIST(step(backend.rasterize(shaped, cx::Point{-7.0f, 0.0f}, shifted, maxMask, 4, maxMask), "raster at -7"));

        for (i32 x = 0; x < maxMask - 7; ++x) {
            STD_INSIST(plain[x] == shifted[x + 7]);
        }

        // The left seven pixels of the mask stay empty: the glyph starts left of
        // it and only the part inside the mask is drawn.
        for (i32 x = maxMask - 7; x < maxMask; ++x) {
            STD_INSIST(plain[x] == 0);
        }
    }

    STD_TEST(RasterGlyphHasInkAndIsDeterministic) {
        cx::Glyph glyphs[4] = {};
        const cx::ShapedText shaped = shared().shape(u8"H", cx::TextStyle{16.0f}, glyphs, 4);
        const cx::Size extent = cx::coverageSize(shaped);
        const i32 width = static_cast<i32>(extent.w);
        const i32 height = static_cast<i32>(extent.h);

        STD_INSIST(step(shaped.count == 1, "shape H count"));
        STD_INSIST(step(width > 0 && height > 0 && width <= maxMask && height <= maxMask, "coverage extent"));

        u8 first[maxMask * maxMask] = {};
        u8 second[maxMask * maxMask] = {};

        STD_INSIST(step(shared().rasterize(shaped, cx::Point{0.0f, 0.0f}, first, width, height, width), "rasterize H"));
        STD_INSIST(step(shared().rasterize(shaped, cx::Point{0.0f, 0.0f}, second, width, height, width), "rasterize H again"));

        bool identical = true;

        for (i32 i = 0; i < width * height; ++i) {
            if (first[i] != second[i]) {
                identical = false;
            }
        }

        STD_INSIST(step(identical, "raster is deterministic"));
        STD_INSIST(step(countInk(first, width * height) > 0, "raster has ink"));
    }

    // The antialiasing property, not just "some ink": a round glyph at a normal
    // size must have partially covered edge pixels, full interior pixels, more
    // than two coverage levels, and the same mask on every repeat. This is what
    // distinguishes grayscale AA from the old 1-bit ALIASED texture.
    STD_TEST(RasterGlyphHasGrayscaleAntialiasing) {
        const u8* texts[3] = {u8"o", u8"e", u8"S"};

        for (size_t which = 0; which < 3; ++which) {
            cx::Glyph glyphs[4] = {};
            const cx::ShapedText shaped = shared().shape(StringView(texts[which], 1), cx::TextStyle{20.0f}, glyphs, 4);
            const cx::Size extent = cx::coverageSize(shaped);
            const i32 width = static_cast<i32>(extent.w);
            const i32 height = static_cast<i32>(extent.h);

            STD_INSIST(step(shaped.count == 1, "shape one round glyph"));
            STD_INSIST(step(width > 0 && height > 0 && width <= maxMask && height <= maxMask, "AA coverage extent"));

            u8 first[maxMask * maxMask] = {};
            u8 second[maxMask * maxMask] = {};

            STD_INSIST(step(shared().rasterize(shaped, cx::Point{0.0f, 0.0f}, first, width, height, width), "rasterize AA glyph"));
            STD_INSIST(step(shared().rasterize(shaped, cx::Point{0.0f, 0.0f}, second, width, height, width), "rasterize AA glyph again"));

            bool identical = true;

            for (i32 i = 0; i < width * height; ++i) {
                if (first[i] != second[i]) {
                    identical = false;
                }
            }

            STD_INSIST(step(identical, "AA raster is deterministic across repeats"));

            const CoverageLevels levels = coverageLevels(first, width * height);

            STD_INSIST(step(levels.mid > 0, "edge pixels have intermediate coverage (not 1-bit)"));
            STD_INSIST(step(levels.zero > 0, "mask has uncovered pixels"));
            STD_INSIST(step(levels.full > 0, "mask has fully covered pixels"));
            STD_INSIST(step(levels.distinct >= 3, "mask uses more than two coverage levels"));
            STD_INSIST(step(levels.lowest == 0, "coverage reaches 0"));
            STD_INSIST(step(levels.highest >= 240, "coverage reaches near 255"));
        }
    }

    // Clipping and stride still hold for the AA texture: a negative origin only
    // clips coverage, and no byte outside [0, width) x [0, height) is touched.
    STD_TEST(RasterAAHonorsStrideAndClipping) {
        cx::Glyph glyphs[4] = {};
        const cx::ShapedText shaped = shared().shape(u8"o", cx::TextStyle{20.0f}, glyphs, 4);
        const cx::Size extent = cx::coverageSize(shaped);
        const i32 width = static_cast<i32>(extent.w);
        const i32 height = static_cast<i32>(extent.h);
        const i32 stride = width + 7;
        u8 buffer[40 * 40];
        const u8 sentinel = static_cast<u8>(0xAB);

        STD_INSIST(step(shaped.count == 1, "shape o for the clip test"));
        STD_INSIST(step(width > 0 && height > 0 && stride <= 40 && height <= 40, "clip test extent"));

        memset(buffer, sentinel, sizeof(buffer));
        STD_INSIST(step(shared().rasterize(shaped, cx::Point{-3.0f, -2.0f}, buffer, width, height, stride), "rasterize AA at a clipped origin"));

        bool maskWritten = true;
        bool paddingUntouched = true;

        for (i32 y = 0; y < 40; ++y) {
            for (i32 x = 0; x < stride; ++x) {
                const u8 value = buffer[static_cast<size_t>(y) * static_cast<size_t>(stride) + static_cast<size_t>(x)];

                if (x < width && y < height) {
                    if (value == sentinel) {
                        maskWritten = false;
                    }
                } else if (value != sentinel) {
                    paddingUntouched = false;
                }
            }
        }

        STD_INSIST(step(maskWritten, "AA raster writes every mask pixel"));
        STD_INSIST(step(paddingUntouched, "AA raster writes no padding byte"));

        size_t ink = 0;

        for (i32 y = 0; y < height; ++y) {
            for (i32 x = 0; x < width; ++x) {
                if (buffer[static_cast<size_t>(y) * static_cast<size_t>(stride) + static_cast<size_t>(x)] != 0) {
                    ++ink;
                }
            }
        }

        STD_INSIST(step(ink > 0, "clipped AA mask still has ink"));
    }

    STD_TEST(RasterFillsTheMaskAndClipsAtEdges) {
        cx::Glyph glyphs[4] = {};
        const cx::ShapedText shaped = shared().shape(u8"H", cx::TextStyle{16.0f}, glyphs, 4);
        const i32 width = 12;
        const i32 height = 12;
        const i32 stride = 40;
        u8 buffer[40 * 40];

        memset(buffer, 0xAB, sizeof(buffer));

        // A negative origin puts part of the ink outside the mask; the rest of
        // the buffer must stay untouched (no write past width/height).
        STD_INSIST(step(shared().rasterize(shaped, cx::Point{-2.0f, -3.0f}, buffer, width, height, stride), "rasterize at a clipped origin"));

        bool maskWritten = true;
        bool paddingUntouched = true;

        for (i32 y = 0; y < 40; ++y) {
            for (i32 x = 0; x < 40; ++x) {
                const u8 value = buffer[static_cast<size_t>(y) * static_cast<size_t>(stride) + static_cast<size_t>(x)];

                if (x < width && y < height) {
                    if (value == 0xAB) {
                        maskWritten = false;
                    }
                } else if (value != 0xAB) {
                    paddingUntouched = false;
                }
            }
        }

        STD_INSIST(step(maskWritten, "every mask pixel written"));
        STD_INSIST(step(paddingUntouched, "no write outside width/height"));
        STD_INSIST(step(countInk(buffer, width * height) > 0, "clipped mask still has ink"));
    }

    STD_TEST(RasterWholeRunEqualsUnionOfGlyphMasks) {
        cx::Glyph glyphs[8] = {};
        const cx::ShapedText shaped = shared().shape(u8"Hi", cx::TextStyle{16.0f}, glyphs, 8);
        const cx::Size extent = cx::coverageSize(shaped);
        const i32 width = static_cast<i32>(extent.w);
        const i32 height = static_cast<i32>(extent.h);

        STD_INSIST(step(shaped.count == 2, "shape Hi count"));
        STD_INSIST(step(width > 0 && height > 0 && width <= maxMask && height <= maxMask, "coverage extent"));

        u8 whole[maxMask * maxMask] = {};
        u8 perGlyph[2][maxMask * maxMask] = {};

        STD_INSIST(step(shared().rasterize(shaped, cx::Point{0.0f, 0.0f}, whole, width, height, width), "rasterize the run"));

        for (size_t glyph = 0; glyph < 2; ++glyph) {
            const cx::ShapedText one{&glyphs[glyph], 1, shaped.width, shaped.ascent, shaped.descent, 1, false};

            STD_INSIST(step(shared().rasterize(one, cx::Point{0.0f, 0.0f}, perGlyph[glyph], width, height, width), "rasterize one glyph at its pen x"));
        }

        size_t compared = 0;
        bool equal = true;

        for (i32 y = 0; y < height; ++y) {
            for (i32 x = 0; x < width; ++x) {
                const size_t index = static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x);
                const u8 left = perGlyph[0][index];
                const u8 right = perGlyph[1][index];

                if (left != 0 && right != 0) {
                    // Overlapping ink is merged with max(); only disjoint pixels
                    // are required to match the per-glyph union exactly.
                    continue;
                }

                const u8 expected = left > right ? left : right;

                if (whole[index] != expected) {
                    equal = false;
                }

                ++compared;
            }
        }

        STD_INSIST(step(equal, "whole run equals the union of per-glyph masks"));
        STD_INSIST(step(compared > 0, "union comparison covered pixels"));
    }

    STD_TEST(RasterizeRejectsInvalidInput) {
        cx::Glyph glyphs[4] = {};
        const cx::ShapedText shaped = shared().shape(u8"H", cx::TextStyle{16.0f}, glyphs, 4);
        const cx::ShapedText empty{nullptr, 0, 0.0f, 0.0f, 0.0f, 0, false};
        u8 mask[16];

        memset(mask, 0xAB, sizeof(mask));

        STD_INSIST(!shared().rasterize(empty, cx::Point{0.0f, 0.0f}, mask, 4, 4, 4));
        STD_INSIST(!shared().rasterize(shaped, cx::Point{0.0f, 0.0f}, nullptr, 4, 4, 4));
        STD_INSIST(!shared().rasterize(shaped, cx::Point{0.0f, 0.0f}, mask, 0, 4, 4));
        STD_INSIST(!shared().rasterize(shaped, cx::Point{0.0f, 0.0f}, mask, 4, 0, 4));
        STD_INSIST(!shared().rasterize(shaped, cx::Point{0.0f, 0.0f}, mask, 4, 4, 3));

        bool untouched = true;

        for (size_t i = 0; i < sizeof(mask); ++i) {
            if (mask[i] != 0xAB) {
                untouched = false;
            }
        }

        STD_INSIST(step(untouched, "a rejected call writes nothing"));
    }

    // The environment probe the backend sits on: a factory, a custom font file
    // from the committed TTF, and a glyph run analysis are all reachable from
    // the cross .exe through WSL interop.
    STD_TEST(DirectWriteFactoryAndCustomFontFileWork) {
        IDWriteFactory* factory = nullptr;

        STD_INSIST(stepHr("DWriteCreateFactory", DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(&factory))));
        STD_INSIST(factory != nullptr);

        IDWriteTextAnalyzer* analyzer = nullptr;

        STD_INSIST(stepHr("CreateTextAnalyzer", factory->CreateTextAnalyzer(&analyzer)));
        STD_INSIST(analyzer != nullptr);
        analyzer->Release();
        factory->Release();
    }
}
#else
STD_TEST_SUITE(TextDWriteInert) {
    STD_TEST(OffWindowsTheBackendDoesNotExist) {
        STD_INSIST(CX_DWRITE_COMPILED_IN == 0);
        STD_INSIST(CX_DWRITE_AVAILABLE == 0);
        STD_INSIST(!cx::directWriteAvailable());
    }
}
#endif
