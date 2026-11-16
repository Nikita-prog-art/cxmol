#include <mol/raster/raster.h>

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

    STD_TEST(TextAndImageAreNoOpsInM0) {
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
}
