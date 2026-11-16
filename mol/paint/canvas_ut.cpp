#include <mol/paint/canvas.h>

#include <std/tst/ut.h>

using namespace stl;

STD_TEST_SUITE(PaintCanvas) {
    STD_TEST(EmptyChecksExtentAndStorage) {
        u8 pixels[4 * 3 * 2]{};
        cx::Canvas good{2, 3, 8, pixels};
        cx::Canvas noWidth{0, 3, 8, pixels};
        cx::Canvas negativeHeight{2, -1, 8, pixels};
        cx::Canvas shortStride{2, 3, 7, pixels};
        cx::Canvas noPixels{2, 3, 8, nullptr};
        STD_INSIST(!good.empty());
        STD_INSIST(noWidth.empty());
        STD_INSIST(negativeHeight.empty());
        STD_INSIST(shortStride.empty());
        STD_INSIST(noPixels.empty());
    }

    STD_TEST(RowUsesStride) {
        u8 pixels[4 * 3 * 2]{};
        cx::Canvas canvas{2, 3, 8, pixels};
        STD_INSIST(canvas.row(0) == pixels);
        STD_INSIST(canvas.row(2) == pixels + 16);
        const cx::Canvas& view = canvas;
        STD_INSIST(view.row(2) == pixels + 16);
    }
}
