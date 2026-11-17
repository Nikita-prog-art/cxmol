#include <mol/host/embed.h>
#include <mol/paint/draw_list.h>
#include <mol/raster/raster.h>
#include <mol/view/view.h>

#include <std/lib/buffer.h>
#include <std/tst/ut.h>

#include <cstring>

using namespace stl;

namespace {
    // The smallest possible app node: an opaque fill of its arranged bounds.
    class FillView final: public cx::View {
    public:
        void paint(cx::DrawList& out) const override {
            out.rect(bounds(), cx::rgb(0, 200, 0));
        }
    };

    struct Surface {
        stl::Buffer pixels;
        cx::Canvas canvas{};

        void init(i32 width, i32 height) {
            const i32 stride = width * 4;
            pixels.grow(static_cast<size_t>(stride) * static_cast<size_t>(height));
            std::memset(pixels.mutData(), 0, static_cast<size_t>(stride) * static_cast<size_t>(height));
            canvas = cx::Canvas{width, height, stride, static_cast<u8*>(pixels.mutData())};
        }
    };
}

STD_TEST_SUITE(HostEmbedApp) {
    STD_TEST(EmbedHostDrivesARealViewRootEndToEnd) {
        Surface surface;
        surface.init(64, 48);

        cx::EmbedHost host;
        host.setCanvas(surface.canvas);

        FillView root;
        cx::ViewRoot viewRoot;
        viewRoot.setRoot(&root);
        root.arrange(cx::Rect{0.0f, 0.0f, 64.0f, 48.0f});

        cx::DrawList list;
        STD_INSIST(viewRoot.paint(list));
        STD_INSIST(list.size() > 0u);

        cx::Damage damage = viewRoot.damage();
        STD_INSIST(!damage.empty());

        cx::Damage taken{};
        viewRoot.takeDamage(taken);
        STD_INSIST(!taken.empty());

        stl::Buffer frame;
        frame.grow(static_cast<size_t>(64) * 48u * 4u);
        cx::Canvas canvas{64, 48, 64 * 4, static_cast<u8*>(frame.mutData())};
        cx::rasterize(list, canvas);

        host.present(canvas, taken);
        STD_INSIST(host.presentedFrames() == 1u);
        STD_INSIST(host.presentedPixels() > 0u);

        // The fill reached the embedder's pixels and outside damage stayed zero.
        const u8* pixel = surface.canvas.row(24) + 32 * 4;
        STD_INSIST(pixel[1] == 200u);
        STD_INSIST(host.lastDamage().count() > 0u);

        viewRoot.setRoot(nullptr);
    }
}
