// Inline-expectation tests for the damage-limited rasterizer: pixels outside
// the damage stay byte-identical, the damage result inside is identical to the
// undamaged result, and the text scratch path is unchanged.

#include <mol/paint/damage.h>
#include <mol/raster/raster.h>
#include <mol/text/text.h>

#include <std/lib/buffer.h>
#include <std/tst/ut.h>

using namespace stl;

namespace {
    const cx::Color white = cx::rgb(255, 255, 255);
    const cx::Color red = cx::rgb(255, 0, 0);
    const cx::Color blue = cx::rgb(0, 0, 255);
    const cx::Color green = cx::rgb(0, 255, 0);

    // Every byte starts at 0xaa, including stride padding, so a stray write
    // outside the pixels is visible too.
    void initPixels(stl::Buffer& pixels, cx::Canvas& canvas, i32 width, i32 height, i32 stride) {
        pixels.zero(static_cast<size_t>(stride) * static_cast<size_t>(height));

        u8* data = static_cast<u8*>(pixels.mutData());

        for (size_t i = 0; i < pixels.length(); ++i) {
            data[i] = static_cast<u8>(0xaa);
        }

        canvas = cx::Canvas{width, height, stride, data};
    }

    void fillCanvas(cx::Canvas canvas, cx::Color color) {
        for (i32 y = 0; y < canvas.height; ++y) {
            u8* row = canvas.row(y);

            for (i32 x = 0; x < canvas.width; ++x) {
                row[static_cast<size_t>(x) * 4 + 0] = color.r;
                row[static_cast<size_t>(x) * 4 + 1] = color.g;
                row[static_cast<size_t>(x) * 4 + 2] = color.b;
                row[static_cast<size_t>(x) * 4 + 3] = color.a;
            }
        }
    }

    cx::Color pixelAt(const cx::Canvas& canvas, i32 x, i32 y) {
        const u8* pixel = canvas.row(y) + static_cast<size_t>(x) * 4;

        return cx::Color{pixel[0], pixel[1], pixel[2], pixel[3]};
    }

    bool inside(cx::Rect rect, i32 x, i32 y) {
        return static_cast<cx::f32>(x) >= rect.x && static_cast<cx::f32>(x) < rect.right() && static_cast<cx::f32>(y) >= rect.y && static_cast<cx::f32>(y) < rect.bottom();
    }

    // Coverage pattern backend: stub metrics (8 px advance, ascent 10, descent
    // 4), with mask pixel (0,0) = 128, (1,0) = 64 and (1,1) = 255.
    class CoverageBackend final: public cx::TextBackend {
    public:
        bool match(stl::StringView) const noexcept override {
            return true;
        }

        cx::ShapedText shape(stl::StringView text, cx::TextStyle style, cx::Glyph* glyphs, size_t capacity) const noexcept override {
            return stub_.shape(text, style, glyphs, capacity);
        }

        bool rasterize(const cx::ShapedText&, cx::Point, u8* mask, i32 width, i32 height, i32 stride) const noexcept override {
            if (mask == nullptr || width <= 0 || height <= 0 || stride < width) {
                return false;
            }

            for (i32 y = 0; y < height; ++y) {
                u8* row = mask + static_cast<size_t>(y) * static_cast<size_t>(stride);

                for (i32 x = 0; x < width; ++x) {
                    row[x] = static_cast<u8>(0);
                }
            }

            mask[0] = static_cast<u8>(128);

            if (width > 1) {
                mask[1] = static_cast<u8>(64);
            }
            if (width > 1 && height > 1) {
                mask[static_cast<size_t>(stride) + 1] = static_cast<u8>(255);
            }

            return true;
        }

        cx::TextMetrics metrics(cx::TextStyle style) const noexcept override {
            return stub_.metrics(style);
        }

    private:
        cx::StubTextBackend stub_{};
    };
}

STD_TEST_SUITE(PaintRasterDamage) {
    STD_TEST(DamageLeavesOutsidePixelsAndPaddingByteIdentical) {
        stl::Buffer fullPixels;
        stl::Buffer damagedPixels;
        cx::Canvas full;
        cx::Canvas damaged;

        initPixels(fullPixels, full, 16, 16, 16 * 4 + 8);
        initPixels(damagedPixels, damaged, 16, 16, 16 * 4 + 8);

        cx::DrawList list;

        list.rect(cx::Rect{0.0f, 0.0f, 8.0f, 8.0f}, red);
        list.round(cx::Rect{8.0f, 8.0f, 8.0f, 8.0f}, 3.0f, blue);
        list.rect(cx::Rect{0.0f, 8.0f, 8.0f, 8.0f}, green);

        cx::rasterize(list, full);

        cx::Damage damage;

        damage.add(cx::Rect{8.0f, 8.0f, 8.0f, 8.0f});
        cx::rasterize(list, damaged, damage);

        bool drewSomething = false;

        for (i32 y = 0; y < 16; ++y) {
            for (i32 x = 0; x < 16; ++x) {
                if (inside(cx::Rect{8.0f, 8.0f, 8.0f, 8.0f}, x, y)) {
                    // Inside the damage: exactly what the undamaged pass drew,
                    // AA edges included.
                    STD_INSIST(pixelAt(damaged, x, y) == pixelAt(full, x, y));
                    drewSomething = drewSomething || pixelAt(damaged, x, y) != cx::rgba(0xaa, 0xaa, 0xaa, 0xaa);
                } else {
                    // Outside: the pre-raster bytes, for the coloured rects left
                    // of the damage and for the untouched corners.
                    STD_INSIST(pixelAt(damaged, x, y) == cx::rgba(0xaa, 0xaa, 0xaa, 0xaa));
                }
            }

            // Stride padding is never touched, damaged or not.
            const u8* damagedRow = damaged.row(y);
            const u8* fullRow = full.row(y);

            for (i32 byte = 16 * 4; byte < 16 * 4 + 8; ++byte) {
                STD_INSIST(damagedRow[byte] == 0xaa);
                STD_INSIST(fullRow[byte] == 0xaa);
            }
        }

        STD_INSIST(drewSomething);
        // The first rect is wholly outside the damage: its pixels are not there.
        STD_INSIST(pixelAt(damaged, 0, 0) == cx::rgba(0xaa, 0xaa, 0xaa, 0xaa));
        STD_INSIST(pixelAt(full, 0, 0) == red);
    }

    STD_TEST(EmptyDamageDrawsNothing) {
        stl::Buffer pixels;
        cx::Canvas canvas;

        initPixels(pixels, canvas, 8, 8, 8 * 4);
        fillCanvas(canvas, white);

        cx::DrawList list;

        list.rect(cx::Rect{0.0f, 0.0f, 8.0f, 8.0f}, red);

        cx::Damage empty;

        cx::rasterize(list, canvas, empty);

        for (i32 y = 0; y < 8; ++y) {
            for (i32 x = 0; x < 8; ++x) {
                STD_INSIST(pixelAt(canvas, x, y) == white);
            }
        }
    }

    STD_TEST(DamagedTextMatchesFullTextAndKeepsScratchStable) {
        stl::Buffer fullPixels;
        stl::Buffer damagedPixels;
        cx::Canvas full;
        cx::Canvas damaged;

        initPixels(fullPixels, full, 20, 20, 20 * 4);
        initPixels(damagedPixels, damaged, 20, 20, 20 * 4);
        fillCanvas(full, white);
        fillCanvas(damaged, white);

        CoverageBackend backend;
        cx::DrawList list;

        // Baseline at y = 10, ascent 10: the mask lands at (2, 0), 16 x 14.
        list.text(cx::Point{2.0f, 10.0f}, stl::StringView(u8"ab"), red);

        cx::rasterize(list, full, &backend);
        const cx::TextScratchInfo warm = cx::textScratchInfo();

        cx::Damage damage;

        damage.add(cx::Rect{2.0f, 0.0f, 6.0f, 14.0f});
        cx::rasterize(list, damaged, &backend, damage);

        // Shaping happens once per command, not once per damage rect.
        const cx::TextScratchInfo after = cx::textScratchInfo();

        STD_INSIST(after.maskBytes == warm.maskBytes);
        STD_INSIST(after.glyphs == warm.glyphs);

        bool drewText = false;

        for (i32 y = 0; y < 20; ++y) {
            for (i32 x = 0; x < 20; ++x) {
                if (inside(cx::Rect{2.0f, 0.0f, 6.0f, 14.0f}, x, y)) {
                    STD_INSIST(pixelAt(damaged, x, y) == pixelAt(full, x, y));
                    drewText = drewText || pixelAt(damaged, x, y) != white;
                } else {
                    STD_INSIST(pixelAt(damaged, x, y) == white);
                }
            }
        }

        STD_INSIST(drewText);
        // Coverage 128 over white on mask pixel (0,0) = canvas pixel (2,0).
        STD_INSIST(pixelAt(damaged, 2, 0) == cx::rgba(255, 127, 127, 255));
        // A fully covered mask pixel (1,1) = (3,1) is solid red.
        STD_INSIST(pixelAt(damaged, 3, 1) == red);
    }
}
