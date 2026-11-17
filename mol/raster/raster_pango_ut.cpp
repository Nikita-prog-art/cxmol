#include <mol/paint/draw_list.h>
#include <mol/raster/raster.h>
#include <mol/text/pango/pango.h>

#include <std/lib/buffer.h>
#include <std/tst/ut.h>

#if CX_PANGO_COMPILED_IN
using namespace stl;

STD_TEST_SUITE(PaintRasterPango) {
    STD_TEST(PangoTextPaintsThroughTheCpuRasterizer) {
        cx::PangoTextBackend backend;

        if (!backend.valid()) {
            return;
        }

        constexpr i32 width = 96;
        constexpr i32 height = 32;
        Buffer pixels;
        pixels.grow(static_cast<size_t>(width) * static_cast<size_t>(height) * 4u);
        pixels.zero(static_cast<size_t>(width) * static_cast<size_t>(height) * 4u);

        cx::Canvas canvas{width, height, width * 4, static_cast<u8*>(pixels.mutData())};
        cx::DrawList list;
        list.text(cx::Point{4.0f, 20.0f}, u8"Hi", cx::rgb(255, 255, 255));

        cx::rasterize(list, canvas, &backend);

        size_t ink = 0;
        const u8* bytes = static_cast<const u8*>(pixels.data());

        for (i32 y = 0; y < height; ++y) {
            for (i32 x = 0; x < width; ++x) {
                if (bytes[(static_cast<size_t>(y) * width + x) * 4u] > 8) {
                    ++ink;
                }
            }
        }

        STD_INSIST(ink > 5);
    }
}
#endif
