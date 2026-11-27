#include <mol/gl/renderer.h>
#include <mol/host/sdl3.h>
#include <mol/host/sdl3_gl.h>
#include <mol/paint/draw_list.h>

#include <std/tst/ut.h>

#if __has_include(<SDL3/SDL.h>)
#include <SDL3/SDL.h>
#endif

using namespace stl;

#if __has_include(<SDL3/SDL.h>)
STD_TEST_SUITE(HostSdl3Gl) {
    STD_TEST(HostCreatesWindowGlAndRendersWithoutADisplay) {
        if (!cx::SDL3Host::hasSDL3()) {
            return;
        }

        // Never open a desktop window from the test suite: the offscreen driver
        // still provides a real GL context and a window framebuffer.
        SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");

        cx::HostConfig config{};
        config.size = cx::Size{320.0f, 200.0f};
        cx::SDL3Host host(config);

        if (!host.available()) {
            return;
        }

        STD_INSIST(host.glSurface() == nullptr);
        STD_INSIST(!host.glReady());
        STD_INSIST(host.enableGl());
        STD_INSIST(host.glReady());
        STD_INSIST(host.glSurface() != nullptr);
        // The interactive surface presents the window itself, not a private FBO.
        STD_INSIST(host.glSurface()->framebuffer() == 0u);

        cx::gl::GlRenderer renderer;
        STD_INSIST(renderer.init(*host.glSurface()));

        cx::DrawList list;
        list.rect(cx::Rect{8.0f, 8.0f, 64.0f, 32.0f}, cx::rgb(255, 128, 0));
        renderer.draw(list);
        host.glSurface()->swap();

        STD_INSIST(cx::gl::api().GetError() == cx::gl::NoError);
        STD_INSIST(host.enableGl());

        // The live gate's counters and readback geometry: one swap must be
        // counted, the physical client area must be non-empty, and the video
        // driver answer must be stable (offscreen in this test).
        STD_INSIST(host.glSwapCount() >= 1ull);
        STD_INSIST(host.pixelSize().w > 0.0f);
        STD_INSIST(host.pixelSize().h > 0.0f);
        STD_INSIST(!host.videoDriver().empty());
    }
}
#endif
