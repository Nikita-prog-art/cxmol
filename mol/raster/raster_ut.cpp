#include <mol/raster/raster.h>

#include <mol/text/text.h>

#include <std/lib/buffer.h>
#include <std/str/view.h>
#include <std/tst/ut.h>

using namespace stl;

namespace {
    const cx::Color white = cx::rgb(255, 255, 255);
    const cx::Color red = cx::rgb(255, 0, 0);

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

    bool sameBytes(stl::Buffer const& first, stl::Buffer const& second) {
        return first.length() == second.length() && StringView(first) == StringView(second);
    }

    bool allPixelsAre(const cx::Canvas& canvas, cx::Color color) {
        for (i32 y = 0; y < canvas.height; ++y) {
            for (i32 x = 0; x < canvas.width; ++x) {
                if (pixelAt(canvas, x, y) != color) {
                    return false;
                }
            }
        }

        return true;
    }

    // Rasterizes `list` into a fresh white 16x16 canvas and reports whether the
    // text left it untouched (the expected result for degenerate input).
    bool textLeavesCanvasUntouched(const cx::DrawList& list, const cx::TextBackend* backend) {
        stl::Buffer pixels;
        cx::Canvas canvas;

        initPixels(pixels, canvas, 16, 16, 64);
        fillCanvas(canvas, white);
        cx::rasterize(list, canvas, backend);

        return allPixelsAre(canvas, white);
    }

    // Stub-shaped runs (8 px advance, ascent 10, descent 4) with a coverage
    // pattern instead of solid boxes, so the tests can observe partial coverage
    // blending; the stub itself only ever writes 0 or 255.
    //
    // Mask pixel (0, 0) gets 128, (1, 0) gets 64 and (1, 1) gets 255; every
    // other mask pixel stays 0. The mask extent comes from the stub metrics.
    class CoverageBackend final: public cx::TextBackend {
    public:
        bool match(stl::StringView) const noexcept override {
            return true;
        }

        cx::ShapedText shape(stl::StringView text, cx::TextStyle style, cx::Glyph* glyphs, size_t capacity) const noexcept override {
            return stub_.shape(text, style, glyphs, capacity);
        }

        bool rasterize(const cx::ShapedText& shaped, cx::Point origin, u8* mask, i32 width, i32 height, i32 stride) const noexcept override {
            (void)shaped;
            (void)origin;

            if (mask == nullptr || width <= 0 || height <= 0 || stride < width) {
                return false;
            }

            // The backend contract: fill every mask pixel, padding untouched.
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

    // A color backend: one 4x4 solid block per run, premultiplied RGBA, marked
    // as a color run so the rasterizer takes the RGBA path.
    class ColorBackend final: public cx::TextBackend {
    public:
        explicit ColorBackend(cx::Color ink, u8 alpha = 255)
            : ink_(ink)
            , alpha_(alpha) {
        }

        bool match(stl::StringView) const noexcept override {
            return true;
        }

        bool hasColor() const noexcept override {
            return true;
        }

        cx::ShapedText shape(stl::StringView text, cx::TextStyle, cx::Glyph* glyphs, size_t capacity) const noexcept override {
            cx::ShapedText shaped{glyphs, 0, 0.0f, 4.0f, 0.0f, 0, false, 0};

            if (text.length() == 0) {
                return shaped;
            }

            if (glyphs != nullptr && capacity != 0) {
                glyphs[0] = cx::Glyph{text.data()[0], 0, 0, 0.0f, 4.0f};
                shaped.count = 1;
            }

            shaped.width = 4.0f;
            shaped.clusters = 1;
            shaped.colorGlyphs = 1;

            return shaped;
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

            return true;
        }

        bool rasterizeColor(const cx::ShapedText& shaped, cx::Point origin, cx::Color, u8* rgba, i32 width, i32 height, i32 stride) const noexcept override {
            if (rgba == nullptr || width <= 0 || height <= 0 || stride < width * 4 || shaped.count == 0) {
                return false;
            }

            for (i32 y = 0; y < height; ++y) {
                u8* row = rgba + static_cast<size_t>(y) * static_cast<size_t>(stride);

                for (i32 x = 0; x < width * 4; ++x) {
                    row[x] = static_cast<u8>(0);
                }
            }

            const i32 left = static_cast<i32>(origin.x);

            for (i32 y = 0; y < 4; ++y) {
                const i32 py = static_cast<i32>(origin.y) + y;

                if (py < 0 || py >= height) {
                    continue;
                }

                for (i32 x = 0; x < 4; ++x) {
                    const i32 px = left + x;

                    if (px < 0 || px >= width) {
                        continue;
                    }

                    u8* pixel = rgba + static_cast<size_t>(py) * static_cast<size_t>(stride) + static_cast<size_t>(px) * 4u;

                    pixel[0] = static_cast<u8>((static_cast<u32>(ink_.r) * alpha_ + 127u) / 255u);
                    pixel[1] = static_cast<u8>((static_cast<u32>(ink_.g) * alpha_ + 127u) / 255u);
                    pixel[2] = static_cast<u8>((static_cast<u32>(ink_.b) * alpha_ + 127u) / 255u);
                    pixel[3] = alpha_;
                }
            }

            return true;
        }

        cx::TextMetrics metrics(cx::TextStyle) const noexcept override {
            return cx::TextMetrics{4.0f, 4.0f, 0.0f, 4.0f};
        }

    private:
        cx::Color ink_;
        u8 alpha_;
    };

    // A backend with caller-controlled metrics, used for the degenerate cases
    // (non-finite or empty metrics) and for a backend that refuses to rasterize.
    class ScriptedBackend final: public cx::TextBackend {
    public:
        ScriptedBackend(cx::f32 width, cx::f32 ascent, cx::f32 descent, bool refuse = false)
            : width_(width)
            , ascent_(ascent)
            , descent_(descent)
            , refuse_(refuse) {
        }

        bool match(stl::StringView) const noexcept override {
            return true;
        }

        cx::ShapedText shape(stl::StringView text, cx::TextStyle, cx::Glyph* glyphs, size_t capacity) const noexcept override {
            cx::ShapedText shaped{};

            shaped.glyphs = glyphs;
            shaped.width = width_;
            shaped.ascent = ascent_;
            shaped.descent = descent_;
            shaped.clusters = text.length();

            if (glyphs != nullptr) {
                const size_t count = text.length() < capacity ? text.length() : capacity;

                for (size_t i = 0; i < count; ++i) {
                    glyphs[i] = cx::Glyph{
                        text[i],
                        static_cast<u32>(i),
                        static_cast<u32>(i),
                        static_cast<cx::f32>(i) * 8.0f,
                        8.0f,
                    };
                }

                shaped.count = count;
                shaped.truncated = count < text.length();
            } else {
                shaped.count = 0;
                shaped.truncated = !text.empty();
            }

            return shaped;
        }

        bool rasterize(const cx::ShapedText&, cx::Point, u8*, i32, i32, i32) const noexcept override {
            return !refuse_;
        }

        cx::TextMetrics metrics(cx::TextStyle) const noexcept override {
            return cx::TextMetrics{8.0f, 10.0f, 4.0f, 16.0f};
        }

    private:
        cx::f32 width_;
        cx::f32 ascent_;
        cx::f32 descent_;
        bool refuse_;
    };

    // Stamps one shaped id per glyph and records the ids it is handed back in
    // rasterize(), so the text command can be checked for forwarding
    // Glyph::glyph unchanged (B4: the id must survive shaping, the scratch
    // buffer and the mask-extent path).
    class GlyphIdRecorder final: public cx::TextBackend {
    public:
        static constexpr size_t maxRecorded = 32;

        bool match(stl::StringView) const noexcept override {
            return true;
        }

        cx::ShapedText shape(stl::StringView text, cx::TextStyle, cx::Glyph* glyphs, size_t capacity) const noexcept override {
            cx::ShapedText shaped{};

            shaped.glyphs = glyphs;
            shaped.width = static_cast<cx::f32>(text.length()) * 8.0f;
            shaped.ascent = 10.0f;
            shaped.descent = 4.0f;
            shaped.clusters = text.length();

            if (glyphs == nullptr) {
                shaped.count = 0;
                shaped.truncated = text.length() != 0;
                return shaped;
            }

            const size_t count = text.length() < capacity ? text.length() : capacity;

            for (size_t i = 0; i < count; ++i) {
                glyphs[i] = cx::Glyph{
                    text[i],
                    static_cast<u32>(i),
                    static_cast<u32>(i),
                    static_cast<cx::f32>(i) * 8.0f,
                    8.0f,
                    firstId + static_cast<u32>(i),
                };
            }

            shaped.count = count;
            shaped.truncated = count < text.length();

            return shaped;
        }

        bool rasterize(const cx::ShapedText& shaped, cx::Point, u8* mask, i32 width, i32 height, i32 stride) const noexcept override {
            recorded_ = shaped.count < maxRecorded ? shaped.count : maxRecorded;

            for (size_t i = 0; i < recorded_; ++i) {
                ids_[i] = shaped.glyphs[i].glyph;
            }

            if (mask == nullptr || width <= 0 || height <= 0 || stride < width) {
                return false;
            }

            for (i32 y = 0; y < height; ++y) {
                for (i32 x = 0; x < width; ++x) {
                    mask[static_cast<size_t>(y) * static_cast<size_t>(stride) + static_cast<size_t>(x)] = static_cast<u8>(64);
                }
            }

            return true;
        }

        cx::TextMetrics metrics(cx::TextStyle) const noexcept override {
            return cx::TextMetrics{8.0f, 10.0f, 4.0f, 16.0f};
        }

        static constexpr u32 firstId = 1000u;

        size_t recorded() const noexcept {
            return recorded_;
        }

        u32 id(size_t index) const noexcept {
            return ids_[index];
        }

    private:
        mutable u32 ids_[maxRecorded] = {};
        mutable size_t recorded_ = 0;
    };
}

STD_TEST_SUITE(PaintRaster) {
    STD_TEST(EmptyListAndEmptyCanvasAreNoOps) {
        stl::Buffer pixels;
        cx::Canvas canvas;

        initPixels(pixels, canvas, 4, 4, 16);
        fillCanvas(canvas, white);

        cx::DrawList list;

        cx::rasterize(list, canvas);

        for (i32 y = 0; y < 4; ++y) {
            for (i32 x = 0; x < 4; ++x) {
                STD_INSIST(pixelAt(canvas, x, y) == white);
            }
        }

        cx::DrawList drawing;

        drawing.rect(cx::Rect{0, 0, 4, 4}, red);

        u8 storage[4] = {1, 2, 3, 4};
        cx::Canvas zeroWidth{0, 4, 4, storage};
        cx::Canvas zeroHeight{4, 0, 16, storage};
        cx::Canvas noPixels{4, 4, 16, nullptr};

        cx::rasterize(drawing, zeroWidth);
        cx::rasterize(drawing, zeroHeight);
        cx::rasterize(drawing, noPixels);

        STD_INSIST(storage[0] == 1);
        STD_INSIST(storage[1] == 2);
        STD_INSIST(storage[2] == 3);
        STD_INSIST(storage[3] == 4);
    }

    STD_TEST(RectFillsOnlyItsBox) {
        stl::Buffer pixels;
        cx::Canvas canvas;

        initPixels(pixels, canvas, 8, 8, 32);
        fillCanvas(canvas, white);

        cx::DrawList list;

        list.rect(cx::Rect{2, 2, 4, 4}, red);
        cx::rasterize(list, canvas);

        STD_INSIST(pixelAt(canvas, 2, 2) == red);
        STD_INSIST(pixelAt(canvas, 5, 5) == red);
        STD_INSIST(pixelAt(canvas, 1, 1) == white);
        STD_INSIST(pixelAt(canvas, 6, 2) == white);
        STD_INSIST(pixelAt(canvas, 2, 6) == white);
    }

    STD_TEST(RectEdgesAreAntialiasedByAreaCoverage) {
        stl::Buffer pixels;
        cx::Canvas canvas;

        initPixels(pixels, canvas, 4, 4, 16);
        fillCanvas(canvas, cx::rgba(0, 0, 0, 0));

        cx::DrawList list;

        list.rect(cx::Rect{1.5f, 1.5f, 1.0f, 1.0f}, red);
        cx::rasterize(list, canvas);

        const cx::Color quarter = cx::rgba(255, 0, 0, 64);

        STD_INSIST(pixelAt(canvas, 1, 1) == quarter);
        STD_INSIST(pixelAt(canvas, 2, 1) == quarter);
        STD_INSIST(pixelAt(canvas, 1, 2) == quarter);
        STD_INSIST(pixelAt(canvas, 2, 2) == quarter);
        STD_INSIST(pixelAt(canvas, 0, 0) == cx::rgba(0, 0, 0, 0));
        STD_INSIST(pixelAt(canvas, 3, 3) == cx::rgba(0, 0, 0, 0));
    }

    STD_TEST(OpaqueBlendOverWhite) {
        stl::Buffer pixels;
        cx::Canvas canvas;

        initPixels(pixels, canvas, 4, 4, 16);
        fillCanvas(canvas, white);

        cx::DrawList list;

        list.rect(cx::Rect{0, 0, 4, 4}, cx::rgba(255, 0, 0, 128));
        cx::rasterize(list, canvas);

        // Non-premultiplied src-over over an opaque destination keeps alpha
        // 255 and mixes with the destination.
        STD_INSIST(pixelAt(canvas, 1, 1) == cx::rgba(255, 127, 127, 255));
    }

    STD_TEST(BlendOntoTransparentKeepsSourceAlpha) {
        stl::Buffer pixels;
        cx::Canvas canvas;

        initPixels(pixels, canvas, 4, 4, 16);
        fillCanvas(canvas, cx::rgba(0, 0, 0, 0));

        cx::DrawList list;

        list.rect(cx::Rect{0, 0, 4, 4}, cx::rgba(255, 0, 0, 128));
        cx::rasterize(list, canvas);

        STD_INSIST(pixelAt(canvas, 1, 1) == cx::rgba(255, 0, 0, 128));
    }

    STD_TEST(RoundCornerIsPartialInteriorIsFullOutsideIsUntouched) {
        stl::Buffer pixels;
        cx::Canvas canvas;

        initPixels(pixels, canvas, 32, 32, 128);
        fillCanvas(canvas, white);

        cx::DrawList list;

        list.round(cx::Rect{8, 8, 16, 16}, 6.0f, red);
        cx::rasterize(list, canvas);

        const cx::Color corner = pixelAt(canvas, 9, 9);

        STD_INSIST(pixelAt(canvas, 16, 16) == red);
        STD_INSIST(pixelAt(canvas, 23, 16) == red);
        STD_INSIST(pixelAt(canvas, 8, 8) == white);
        STD_INSIST(pixelAt(canvas, 24, 16) == white);
        STD_INSIST(corner.r == 255);
        STD_INSIST(corner.g > 0);
        STD_INSIST(corner.g < 255);
    }

    STD_TEST(CircleIsAntialiasedAndBounded) {
        stl::Buffer pixels;
        cx::Canvas canvas;

        initPixels(pixels, canvas, 24, 24, 96);
        fillCanvas(canvas, white);

        cx::DrawList list;

        // radius == min(w, h) / 2: a circle, not a rounded square.
        list.round(cx::Rect{2, 2, 16, 16}, 8.0f, red);
        cx::rasterize(list, canvas);

        STD_INSIST(pixelAt(canvas, 10, 10) == red);
        STD_INSIST(pixelAt(canvas, 3, 3) == white);
        STD_INSIST(pixelAt(canvas, 4, 4).g > 0);
        STD_INSIST(pixelAt(canvas, 4, 4).g < 255);
        STD_INSIST(pixelAt(canvas, 0, 0) == white);
        STD_INSIST(pixelAt(canvas, 21, 21) == white);

        // The circle does not fill its bounding box corners.
        STD_INSIST(pixelAt(canvas, 2, 2) == white);
        STD_INSIST(pixelAt(canvas, 17, 2) == white);
    }

    STD_TEST(ClipClampsEveryCommand) {
        stl::Buffer pixels;
        cx::Canvas canvas;

        initPixels(pixels, canvas, 10, 10, 40);
        fillCanvas(canvas, white);

        cx::DrawList list;

        list.clip(cx::Rect{2, 2, 3, 3});
        list.rect(cx::Rect{0, 0, 10, 10}, red);
        list.round(cx::Rect{0, 0, 10, 10}, 3.0f, red);
        list.unclip();
        cx::rasterize(list, canvas);

        for (i32 y = 0; y < 10; ++y) {
            for (i32 x = 0; x < 10; ++x) {
                const bool inside = x >= 2 && x < 5 && y >= 2 && y < 5;

                STD_INSIST((pixelAt(canvas, x, y) == red) == inside);
            }
        }
    }

    STD_TEST(NonFiniteClipDrawsNothing) {
        stl::Buffer pixels;
        cx::Canvas canvas;

        initPixels(pixels, canvas, 4, 4, 16);
        fillCanvas(canvas, white);

        cx::DrawList list;

        list.clip(cx::Rect{0, 0, __builtin_nanf(""), 4});
        list.rect(cx::Rect{0, 0, 4, 4}, red);
        list.clip(cx::Rect{__builtin_nanf(""), 0, 4, 4});
        list.rect(cx::Rect{0, 0, 4, 4}, red);
        list.unclip();
        list.unclip();
        list.rect(cx::Rect{0, 0, 1, 1}, cx::rgb(0, 255, 0));
        cx::rasterize(list, canvas);

        // A NaN clip must not degrade to "unclipped": only the final, small,
        // unclipped green rect may appear.
        STD_INSIST(pixelAt(canvas, 0, 0) == cx::rgb(0, 255, 0));

        for (i32 y = 0; y < 4; ++y) {
            for (i32 x = 0; x < 4; ++x) {
                if (x != 0 || y != 0) {
                    STD_INSIST(pixelAt(canvas, x, y) == white);
                }
            }
        }
    }

    STD_TEST(NestedClipsIntersect) {
        stl::Buffer pixels;
        cx::Canvas canvas;

        initPixels(pixels, canvas, 10, 10, 40);
        fillCanvas(canvas, white);

        cx::DrawList list;

        list.clip(cx::Rect{0, 0, 5, 5});
        list.clip(cx::Rect{3, 3, 10, 10});
        list.rect(cx::Rect{0, 0, 10, 10}, red);
        list.unclip();
        list.unclip();
        // After both unclips the stack is empty, so this reaches the canvas.
        list.rect(cx::Rect{7, 7, 2, 2}, cx::rgb(0, 255, 0));
        cx::rasterize(list, canvas);

        for (i32 y = 0; y < 10; ++y) {
            for (i32 x = 0; x < 10; ++x) {
                const bool inside = x >= 3 && x < 5 && y >= 3 && y < 5;
                const bool unclipped = x >= 7 && x < 9 && y >= 7 && y < 9;

                if (unclipped) {
                    STD_INSIST(pixelAt(canvas, x, y) == cx::rgb(0, 255, 0));
                } else {
                    STD_INSIST((pixelAt(canvas, x, y) == red) == inside);
                }
            }
        }
    }

    STD_TEST(FractionalClipShrinksToWholePixels) {
        stl::Buffer pixels;
        cx::Canvas canvas;

        initPixels(pixels, canvas, 8, 8, 32);
        fillCanvas(canvas, white);

        cx::DrawList list;

        list.clip(cx::Rect{2.5f, 2.5f, 3.0f, 3.0f});
        list.rect(cx::Rect{0, 0, 8, 8}, red);
        list.unclip();
        cx::rasterize(list, canvas);

        STD_INSIST(pixelAt(canvas, 2, 2) == white);
        STD_INSIST(pixelAt(canvas, 3, 3) == red);
        STD_INSIST(pixelAt(canvas, 4, 4) == red);
        STD_INSIST(pixelAt(canvas, 5, 5) == white);
    }

    STD_TEST(ClipNeverLeavesTheCanvas) {
        stl::Buffer pixels;
        cx::Canvas canvas;

        initPixels(pixels, canvas, 4, 4, 20);
        fillCanvas(canvas, white);

        cx::DrawList list;

        list.clip(cx::Rect{-100.0f, -100.0f, 1000.0f, 1000.0f});
        list.rect(cx::Rect{-100.0f, -100.0f, 1000.0f, 1000.0f}, red);
        list.unclip();
        cx::rasterize(list, canvas);

        for (i32 y = 0; y < 4; ++y) {
            const u8* row = canvas.row(y);

            for (i32 x = 0; x < 4; ++x) {
                STD_INSIST(pixelAt(canvas, x, y) == red);
            }

            // Row padding (stride 20 > 16) is never touched.
            STD_INSIST(row[16] == 0xaa);
            STD_INSIST(row[17] == 0xaa);
            STD_INSIST(row[18] == 0xaa);
            STD_INSIST(row[19] == 0xaa);
        }
    }

    STD_TEST(StrideIsRespected) {
        stl::Buffer pixels;
        cx::Canvas canvas;

        initPixels(pixels, canvas, 2, 2, 12);

        cx::DrawList list;

        list.rect(cx::Rect{0, 0, 2, 2}, red);
        cx::rasterize(list, canvas);

        const u8* data = static_cast<const u8*>(pixels.data());

        STD_INSIST(canvas.row(1) == data + 12);

        STD_INSIST(pixelAt(canvas, 0, 0) == red);
        STD_INSIST(pixelAt(canvas, 1, 0) == red);
        STD_INSIST(pixelAt(canvas, 0, 1) == red);
        STD_INSIST(pixelAt(canvas, 1, 1) == red);

        for (i32 i = 8; i < 12; ++i) {
            STD_INSIST(data[i] == 0xaa);
        }
        for (i32 i = 20; i < 24; ++i) {
            STD_INSIST(data[i] == 0xaa);
        }
    }

    STD_TEST(TextWithoutBackendAndImageAreNoOps) {
        stl::Buffer pixels;
        cx::Canvas canvas;

        initPixels(pixels, canvas, 8, 8, 32);
        fillCanvas(canvas, white);

        cx::DrawList list;

        list.text(cx::Point{1, 1}, u8"hello", red);
        list.image(cx::Rect{0, 0, 8, 8}, cx::ImageHandle{3});
        cx::rasterize(list, canvas);

        for (i32 y = 0; y < 8; ++y) {
            for (i32 x = 0; x < 8; ++x) {
                STD_INSIST(pixelAt(canvas, x, y) == white);
            }
        }

        // An explicit null backend behaves exactly like the two-argument form.
        cx::rasterize(list, canvas, nullptr);

        for (i32 y = 0; y < 8; ++y) {
            for (i32 x = 0; x < 8; ++x) {
                STD_INSIST(pixelAt(canvas, x, y) == white);
            }
        }
    }

    STD_TEST(TextUsesBaselineLeftOriginAndStubGlyphBoxes) {
        stl::Buffer pixels;
        cx::Canvas canvas;

        initPixels(pixels, canvas, 32, 32, 128);
        fillCanvas(canvas, white);

        cx::StubTextBackend backend;
        cx::DrawList list;

        // Baseline-left origin: the stub run "AB" is 16 px wide and 14 px tall,
        // so its mask covers x in [10, 26) and y in [20 - ascent, 20 + descent)
        // = [10, 24).
        list.text(cx::Point{10, 20}, u8"AB", red);
        cx::rasterize(list, canvas, &backend);

        STD_INSIST(pixelAt(canvas, 10, 10) == red);
        STD_INSIST(pixelAt(canvas, 17, 23) == red);
        STD_INSIST(pixelAt(canvas, 18, 10) == red);
        STD_INSIST(pixelAt(canvas, 25, 23) == red);
        STD_INSIST(pixelAt(canvas, 10, 20) == red);

        // One pixel outside the line box on each side stays untouched.
        STD_INSIST(pixelAt(canvas, 9, 10) == white);
        STD_INSIST(pixelAt(canvas, 26, 10) == white);
        STD_INSIST(pixelAt(canvas, 10, 9) == white);
        STD_INSIST(pixelAt(canvas, 10, 24) == white);
    }

    STD_TEST(TextColorRunPaintsItsPaletteColor) {
        ColorBackend backend{cx::rgba(200, 40, 10, 255)};

        stl::Buffer pixels;
        cx::Canvas canvas;

        initPixels(pixels, canvas, 16, 16, 64);
        fillCanvas(canvas, white);

        cx::DrawList list;

        // Baseline at (2, 6): the mask top-left is (2, 2), the block covers
        // (2, 2) .. (5, 5).
        list.text(cx::Point{2, 6}, u8"x", red);
        cx::rasterize(list, canvas, &backend);

        STD_INSIST(pixelAt(canvas, 2, 2) == cx::rgba(200, 40, 10, 255));
        STD_INSIST(pixelAt(canvas, 5, 5) == cx::rgba(200, 40, 10, 255));
        // The command color is the text color; a color glyph ignores it.
        STD_INSIST(pixelAt(canvas, 6, 2) == white);
        STD_INSIST(pixelAt(canvas, 2, 6) == white);
    }

    STD_TEST(TextColorRunBlendsOverOpaqueBackground) {
        // Premultiplied (0, 0, 0, 128): half-black over white.
        ColorBackend backend{cx::rgba(0, 0, 0, 255), 128};

        stl::Buffer pixels;
        cx::Canvas canvas;

        initPixels(pixels, canvas, 8, 8, 32);
        fillCanvas(canvas, white);

        cx::DrawList list;

        list.text(cx::Point{0, 4}, u8"x", red);
        cx::rasterize(list, canvas, &backend);

        // source + dest * (1 - 128/255) with the rasterizer's rounding.
        STD_INSIST(pixelAt(canvas, 0, 0) == cx::rgba(127, 127, 127, 255));
    }

    STD_TEST(TextBlendsCoverageAndAlpha) {
        CoverageBackend backend;

        stl::Buffer whitePixels;
        cx::Canvas overWhite;

        initPixels(whitePixels, overWhite, 16, 16, 64);
        fillCanvas(overWhite, white);

        stl::Buffer clearPixels;
        cx::Canvas overClear;

        initPixels(clearPixels, overClear, 16, 16, 64);
        fillCanvas(overClear, cx::rgba(0, 0, 0, 0));

        cx::DrawList list;

        // Baseline at (4, 12): the line-box top-left is (4, 2), so mask pixel
        // (0, 0) is canvas (4, 2), (1, 0) is (5, 2) and (1, 1) is (5, 3).
        list.text(cx::Point{4, 12}, u8"x", red);
        cx::rasterize(list, overWhite, &backend);
        cx::rasterize(list, overClear, &backend);

        // coverage 128 over opaque white -> (255, 127, 127, 255)
        STD_INSIST(pixelAt(overWhite, 4, 2) == cx::rgba(255, 127, 127, 255));
        // coverage 64 -> (255, 191, 191, 255)
        STD_INSIST(pixelAt(overWhite, 5, 2) == cx::rgba(255, 191, 191, 255));
        // full coverage
        STD_INSIST(pixelAt(overWhite, 5, 3) == red);
        STD_INSIST(pixelAt(overWhite, 4, 3) == white);
        STD_INSIST(pixelAt(overWhite, 3, 2) == white);
        STD_INSIST(pixelAt(overWhite, 6, 2) == white);

        // Onto transparent pixels the source alpha is scaled by the coverage.
        STD_INSIST(pixelAt(overClear, 4, 2) == cx::rgba(255, 0, 0, 128));
        STD_INSIST(pixelAt(overClear, 5, 2) == cx::rgba(255, 0, 0, 64));
        STD_INSIST(pixelAt(overClear, 5, 3) == red);
        STD_INSIST(pixelAt(overClear, 4, 3) == cx::rgba(0, 0, 0, 0));
    }

    STD_TEST(TextAlphaScalesTheCommandColor) {
        cx::StubTextBackend backend;
        const cx::Color translucentRed = cx::rgba(255, 0, 0, 128);

        stl::Buffer whitePixels;
        cx::Canvas overWhite;

        initPixels(whitePixels, overWhite, 16, 16, 64);
        fillCanvas(overWhite, white);

        stl::Buffer clearPixels;
        cx::Canvas overClear;

        initPixels(clearPixels, overClear, 16, 16, 64);
        fillCanvas(overClear, cx::rgba(0, 0, 0, 0));

        cx::DrawList list;

        // Stub glyph box for "A" at baseline (2, 12): x in [2, 10) and y in
        // [2, 16).
        list.text(cx::Point{2, 12}, u8"A", translucentRed);
        cx::rasterize(list, overWhite, &backend);
        cx::rasterize(list, overClear, &backend);

        STD_INSIST(pixelAt(overWhite, 2, 2) == cx::rgba(255, 127, 127, 255));
        STD_INSIST(pixelAt(overWhite, 9, 15) == cx::rgba(255, 127, 127, 255));
        STD_INSIST(pixelAt(overWhite, 1, 2) == white);
        STD_INSIST(pixelAt(overWhite, 10, 2) == white);

        STD_INSIST(pixelAt(overClear, 2, 2) == cx::rgba(255, 0, 0, 128));
    }

    STD_TEST(TextClipCutsAtTheBoundary) {
        stl::Buffer pixels;
        cx::Canvas canvas;

        initPixels(pixels, canvas, 32, 32, 128);
        fillCanvas(canvas, white);

        cx::StubTextBackend backend;
        cx::DrawList list;

        // The glyph boxes cover x in [10, 26), y in [10, 24); the clip keeps
        // only [12, 20) x [12, 20), so the text is cut at the clip boundary.
        list.clip(cx::Rect{12, 12, 8, 8});
        list.text(cx::Point{10, 20}, u8"AB", red);
        list.unclip();
        cx::rasterize(list, canvas, &backend);

        STD_INSIST(pixelAt(canvas, 12, 12) == red);
        STD_INSIST(pixelAt(canvas, 19, 19) == red);
        STD_INSIST(pixelAt(canvas, 11, 12) == white);
        STD_INSIST(pixelAt(canvas, 20, 19) == white);
        STD_INSIST(pixelAt(canvas, 12, 20) == white);
        STD_INSIST(pixelAt(canvas, 12, 11) == white);
        // Ink that exists in the mask but lies left of the clip is not written.
        STD_INSIST(pixelAt(canvas, 10, 10) == white);
    }

    STD_TEST(TextEmptyStringIsANoOp) {
        stl::Buffer pixels;
        cx::Canvas canvas;

        initPixels(pixels, canvas, 8, 8, 32);
        fillCanvas(canvas, white);

        cx::StubTextBackend backend;
        cx::DrawList list;

        list.text(cx::Point{2, 6}, u8"", red);

        const cx::TextScratchInfo before = cx::textScratchInfo();

        cx::rasterize(list, canvas, &backend);

        STD_INSIST(allPixelsAre(canvas, white));
        // An empty run is rejected before any scratch is grown.
        STD_INSIST(cx::textScratchInfo().maskBytes == before.maskBytes);
        STD_INSIST(cx::textScratchInfo().glyphs == before.glyphs);
    }

    STD_TEST(TextRepeatedRasterizationReusesScratch) {
        cx::StubTextBackend backend;
        const stl::StringView longRun = u8"abcdefghijklmnopqrstuvwxyz0123456789ABCD";

        stl::Buffer warmPixels;
        cx::Canvas warm;

        initPixels(warmPixels, warm, 360, 32, 1440);
        fillCanvas(warm, white);

        cx::DrawList warmList;

        warmList.text(cx::Point{4, 20}, u8"warm", red);
        cx::rasterize(warmList, warm, &backend);

        const cx::TextScratchInfo warmInfo = cx::textScratchInfo();

        STD_INSIST(warmInfo.maskBytes >= 448);
        STD_INSIST(warmInfo.glyphs >= 4);

        stl::Buffer firstPixels;
        cx::Canvas first;

        initPixels(firstPixels, first, 360, 32, 1440);
        fillCanvas(first, white);

        cx::DrawList longList;

        longList.text(cx::Point{4, 20}, longRun, red);
        cx::rasterize(longList, first, &backend);

        const cx::TextScratchInfo grown = cx::textScratchInfo();

        STD_INSIST(grown.maskBytes > warmInfo.maskBytes);
        STD_INSIST(grown.glyphs > warmInfo.glyphs);
        STD_INSIST(grown.maskBytes >= 4480);
        STD_INSIST(grown.glyphs >= 40);

        // The raster module has no malloc counter, so the scratch capacities are
        // the observable proxy for "no allocation after warm-up": drawing only
        // allocates through TextScratch::mask.grow and glyphs.grow, and both are
        // no-ops when the run fits. Unchanged capacities therefore mean the
        // repeated rasterizations perform no allocation at all, and the pixels
        // are still byte-identical.
        for (i32 step = 0; step < 3; ++step) {
            stl::Buffer repeatPixels;
            cx::Canvas repeated;

            initPixels(repeatPixels, repeated, 360, 32, 1440);
            fillCanvas(repeated, white);
            cx::rasterize(longList, repeated, &backend);

            STD_INSIST(cx::textScratchInfo().maskBytes == grown.maskBytes);
            STD_INSIST(cx::textScratchInfo().glyphs == grown.glyphs);
            STD_INSIST(sameBytes(firstPixels, repeatPixels));
        }
    }

    STD_TEST(TextDegenerateInputIsNoOp) {
        cx::StubTextBackend stub;

        {
            cx::DrawList list;

            list.text(cx::Point{__builtin_nanf(""), 8}, u8"x", red);
            STD_INSIST(textLeavesCanvasUntouched(list, &stub));
        }
        {
            cx::DrawList list;

            list.text(cx::Point{4, __builtin_inff()}, u8"x", red);
            STD_INSIST(textLeavesCanvasUntouched(list, &stub));
        }
        {
            ScriptedBackend backend(__builtin_nanf(""), 10, 4);
            cx::DrawList list;

            list.text(cx::Point{2, 8}, u8"x", red);
            STD_INSIST(textLeavesCanvasUntouched(list, &backend));
        }
        {
            ScriptedBackend backend(8, __builtin_nanf(""), 4);
            cx::DrawList list;

            list.text(cx::Point{2, 8}, u8"x", red);
            STD_INSIST(textLeavesCanvasUntouched(list, &backend));
        }
        {
            // Zero ascent + descent: coverageSize has height zero, so there is
            // no mask to rasterize into.
            ScriptedBackend backend(8, 0, 0);
            cx::DrawList list;

            list.text(cx::Point{2, 8}, u8"x", red);
            STD_INSIST(textLeavesCanvasUntouched(list, &backend));
        }
        {
            // A backend that refuses to rasterize writes nothing.
            ScriptedBackend backend(8, 10, 4, true);
            cx::DrawList list;

            list.text(cx::Point{2, 8}, u8"x", red);
            STD_INSIST(textLeavesCanvasUntouched(list, &backend));
        }
        {
            // A mask that would exceed the scratch bound is skipped instead of
            // attempting a huge allocation.
            ScriptedBackend backend(1.0e9f, 10, 4);
            cx::DrawList list;

            list.text(cx::Point{2, 8}, u8"x", red);
            STD_INSIST(textLeavesCanvasUntouched(list, &backend));
        }
        {
            // Clip entirely outside the canvas.
            cx::DrawList list;

            list.clip(cx::Rect{100, 100, 8, 8});
            list.text(cx::Point{2, 8}, u8"x", red);
            list.unclip();
            STD_INSIST(textLeavesCanvasUntouched(list, &stub));
        }
        {
            // A NaN clip is empty, not "unclipped".
            cx::DrawList list;

            list.clip(cx::Rect{__builtin_nanf(""), 0, 8, 8});
            list.text(cx::Point{2, 8}, u8"x", red);
            list.unclip();
            STD_INSIST(textLeavesCanvasUntouched(list, &stub));
        }
        {
            // Empty canvas: nothing is written even with a live backend.
            cx::DrawList list;

            list.text(cx::Point{0, 0}, u8"x", red);

            u8 storage[4] = {1, 2, 3, 4};
            cx::Canvas empty{0, 0, 0, storage};

            cx::rasterize(list, empty, &stub);

            STD_INSIST(storage[0] == 1);
            STD_INSIST(storage[1] == 2);
            STD_INSIST(storage[2] == 3);
            STD_INSIST(storage[3] == 4);
        }
    }

    STD_TEST(TextKeepsStridePaddingUntouched) {
        cx::StubTextBackend backend;

        stl::Buffer pixels;
        cx::Canvas canvas;

        initPixels(pixels, canvas, 40, 20, 176);
        fillCanvas(canvas, white);

        cx::DrawList list;

        list.text(cx::Point{4, 14}, u8"AB", red);
        cx::rasterize(list, canvas, &backend);

        STD_INSIST(pixelAt(canvas, 4, 4) == red);
        STD_INSIST(pixelAt(canvas, 19, 17) == red);

        // 40 px * 4 = 160 bytes of pixels; the remaining 16 bytes of each row
        // keep the init pattern.
        const u8* data = static_cast<const u8*>(pixels.data());

        for (i32 y = 0; y < 20; ++y) {
            for (i32 i = 160; i < 176; ++i) {
                STD_INSIST(data[static_cast<size_t>(y) * 176 + i] == 0xaa);
            }
        }
    }

    STD_TEST(TextTwoRasterizationsAreByteIdentical) {
        cx::StubTextBackend backend;

        cx::DrawList list;

        list.rect(cx::Rect{0, 0, 48, 24}, cx::rgba(20, 40, 60, 255));
        list.text(cx::Point{5, 18}, u8"Hello", cx::rgb(240, 220, 40));
        list.clip(cx::Rect{4, 4, 40, 16});
        list.text(cx::Point{9, 16}, u8"world", cx::rgba(255, 255, 255, 120));
        list.rect(cx::Rect{6, 6, 2, 2}, cx::rgba(0, 0, 0, 77));
        list.unclip();

        stl::Buffer firstPixels;
        stl::Buffer secondPixels;
        cx::Canvas first;
        cx::Canvas second;

        initPixels(firstPixels, first, 48, 24, 192);
        initPixels(secondPixels, second, 48, 24, 192);

        for (i32 y = 0; y < 24; ++y) {
            for (i32 x = 0; x < 48; ++x) {
                const u8 value = static_cast<u8>((x * 7 + y * 13) & 0xff);

                first.row(y)[static_cast<size_t>(x) * 4 + 0] = value;
                first.row(y)[static_cast<size_t>(x) * 4 + 1] = value;
                first.row(y)[static_cast<size_t>(x) * 4 + 2] = value;
                first.row(y)[static_cast<size_t>(x) * 4 + 3] = static_cast<u8>(255 - value);
                second.row(y)[static_cast<size_t>(x) * 4 + 0] = value;
                second.row(y)[static_cast<size_t>(x) * 4 + 1] = value;
                second.row(y)[static_cast<size_t>(x) * 4 + 2] = value;
                second.row(y)[static_cast<size_t>(x) * 4 + 3] = static_cast<u8>(255 - value);
            }
        }

        cx::rasterize(list, first, &backend);
        cx::rasterize(list, second, &backend);

        STD_INSIST(sameBytes(firstPixels, secondPixels));

        // The first text command really drew: its glyph box starts at (5, 18 -
        // ascent) = (5, 8) and is opaque over the background.
        STD_INSIST(pixelAt(first, 5, 8) == cx::rgb(240, 220, 40));
    }

    STD_TEST(TwoIdenticalPaintsAreByteIdentical) {
        cx::DrawList list;

        list.rect(cx::Rect{0, 0, 24, 24}, cx::rgba(20, 40, 60, 255));
        list.round(cx::Rect{2, 2, 20, 20}, 5.0f, cx::rgba(200, 10, 90, 200));
        list.clip(cx::Rect{6, 6, 12, 12});
        list.round(cx::Rect{4, 4, 18, 18}, 9.0f, cx::rgba(10, 220, 30, 128));
        list.rect(cx::Rect{8, 8, 2, 2}, cx::rgba(0, 0, 0, 77));
        list.unclip();

        stl::Buffer firstPixels;
        stl::Buffer secondPixels;
        cx::Canvas first;
        cx::Canvas second;

        initPixels(firstPixels, first, 24, 24, 96);
        initPixels(secondPixels, second, 24, 24, 96);

        for (i32 y = 0; y < 24; ++y) {
            for (i32 x = 0; x < 24; ++x) {
                const u8 value = static_cast<u8>((x * 7 + y * 13) & 0xff);

                first.row(y)[static_cast<size_t>(x) * 4 + 0] = value;
                first.row(y)[static_cast<size_t>(x) * 4 + 1] = value;
                first.row(y)[static_cast<size_t>(x) * 4 + 2] = value;
                first.row(y)[static_cast<size_t>(x) * 4 + 3] = static_cast<u8>(255 - value);
                second.row(y)[static_cast<size_t>(x) * 4 + 0] = value;
                second.row(y)[static_cast<size_t>(x) * 4 + 1] = value;
                second.row(y)[static_cast<size_t>(x) * 4 + 2] = value;
                second.row(y)[static_cast<size_t>(x) * 4 + 3] = static_cast<u8>(255 - value);
            }
        }

        cx::rasterize(list, first);
        cx::rasterize(list, second);

        STD_INSIST(sameBytes(firstPixels, secondPixels));
    }

    // B4 recording gate at the paint layer: whatever shape() stamps in
    // Glyph::glyph reaches rasterize() untouched, so the backend can load the
    // shaped outline instead of the code point.
    STD_TEST(TextCommandForwardsShapedGlyphIds) {
        GlyphIdRecorder recorder;
        stl::Buffer pixels;
        cx::Canvas canvas;

        initPixels(pixels, canvas, 32, 16, 128);
        fillCanvas(canvas, white);

        cx::DrawList list;

        list.text(cx::Point{0, 12}, u8"AB", red);
        cx::rasterize(list, canvas, &recorder);

        STD_INSIST(recorder.recorded() == 2);
        STD_INSIST(recorder.id(0) == GlyphIdRecorder::firstId);
        STD_INSIST(recorder.id(1) == GlyphIdRecorder::firstId + 1);

        // The run inked the canvas, so the record is not from a degenerate pass.
        STD_INSIST(!allPixelsAre(canvas, white));
    }
}
