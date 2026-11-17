#include <mol/gl/egl_surface.h>
#include <mol/gl/gl_api.h>
#include <mol/gl/renderer.h>

#include <mol/paint/draw_list.h>
#include <mol/text/pango/pango.h>
#include <mol/text/sdl_ttf/ttf.h>
#include <mol/text/text.h>

#include <std/lib/buffer.h>
#include <std/lib/vector.h>
#include <std/tst/ut.h>

#include <cstring>

#if CX_EGL_SURFACE_COMPILED_IN
using namespace stl;

namespace {
    struct Fixture {
        cx::gl::EglSurface surface;
        cx::gl::GlRenderer renderer;
        stl::Buffer pixels;
        i32 width = 0;
        i32 height = 0;

        bool init(i32 w, i32 h) {
            width = w;
            height = h;
            if (!surface.init(w, h)) {
                return false;
            }
            if (!renderer.init(surface)) {
                return false;
            }
            pixels.grow(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
            std::memset(pixels.mutData(), 0, pixels.length());

            return true;
        }

        void clear(cx::Color color) {
            cx::gl::Api& gl = cx::gl::api();
            gl.BindFramebuffer(cx::gl::Framebuffer, surface.framebuffer());
            gl.Viewport(0, 0, width, height);
            gl.ClearColor(static_cast<float>(color.r) / 255.0f, static_cast<float>(color.g) / 255.0f, static_cast<float>(color.b) / 255.0f, static_cast<float>(color.a) / 255.0f);
            gl.Clear(cx::gl::ColorBufferBit);
        }

        void draw(cx::DrawList const& list, cx::Rect const* damage = nullptr, u32 damageCount = 0) {
            renderer.draw(list, damage, damageCount);
            surface.readPixels(static_cast<u8*>(pixels.mutData()));
        }

        // Top-left coordinates: GL reads bottom-up, so flip the row.
        cx::Color at(i32 x, i32 y) const {
            const u8* row = static_cast<const u8*>(pixels.data()) + static_cast<size_t>(height - 1 - y) * static_cast<size_t>(width) * 4u;
            const u8* px = row + static_cast<size_t>(x) * 4u;

            return cx::Color{px[0], px[1], px[2], px[3]};
        }

        size_t countInk(i32 x0, i32 y0, i32 x1, i32 y1) const {
            size_t ink = 0;
            for (i32 y = y0; y < y1 && y < height; ++y) {
                for (i32 x = x0; x < x1 && x < width; ++x) {
                    if (at(x, y).r > 16 || at(x, y).g > 16 || at(x, y).b > 16) {
                        ++ink;
                    }
                }
            }

            return ink;
        }
    };

    void requireContext(Fixture& fixture) {
        // Headless GL is available on this box (EGL surfaceless + llvmpipe); on a
        // machine without it the GPU tests skip instead of failing the suite.
        STD_INSIST(fixture.init(128, 96));
    }
}

STD_TEST_SUITE(MolGl) {
STD_TEST(GlApiRejectsMissingLoader) {
    cx::gl::Api table;

    STD_INSIST(!table.load(nullptr));
    STD_INSIST(!table.valid());
}

STD_TEST(GlRectInteriorAndOutside) {
    Fixture fixture;
    requireContext(fixture);

    fixture.clear(cx::rgb(0, 0, 0));
    cx::DrawList list;
    list.rect(cx::Rect{10.0f, 10.0f, 20.0f, 20.0f}, cx::rgb(255, 0, 0));
    fixture.draw(list);

    const cx::Color inside = fixture.at(20, 20);
    STD_INSIST(inside.r == 255 && inside.g == 0 && inside.b == 0);

    const cx::Color outside = fixture.at(2, 2);
    STD_INSIST(outside.r == 0 && outside.g == 0 && outside.b == 0);

    const cx::Color far = fixture.at(40, 40);
    STD_INSIST(far.r == 0 && far.g == 0 && far.b == 0);
}

STD_TEST(GlRoundCornersAreTransparent) {
    Fixture fixture;
    requireContext(fixture);

    fixture.clear(cx::rgb(0, 0, 0));
    cx::DrawList list;
    list.round(cx::Rect{10.0f, 10.0f, 40.0f, 40.0f}, 20.0f, cx::rgb(255, 255, 255));
    fixture.draw(list);

    const cx::Color centre = fixture.at(30, 30);
    STD_INSIST(centre.r > 200);

    const cx::Color corner = fixture.at(12, 12);
    STD_INSIST(corner.r < 40);

    const cx::Color corner2 = fixture.at(47, 47);
    STD_INSIST(corner2.r < 40);
}

STD_TEST(GlTextStubPaintsInk) {
    Fixture fixture;
    requireContext(fixture);

    fixture.clear(cx::rgb(0, 0, 0));
    cx::DrawList list;
    list.text(cx::Point{10.0f, 40.0f}, u8"AB", cx::rgb(255, 255, 255));
    fixture.draw(list);

    STD_INSIST(fixture.countInk(8, 22, 40, 44) > 20);
    STD_INSIST(fixture.renderer.atlasGlyphs() >= 2u);
}

STD_TEST(GlTextTtfPaintsInk) {
    Fixture fixture;
    requireContext(fixture);

    cx::SdlTtfBackend backend;

    if (!backend.valid()) {
        return;
    }
    fixture.renderer.setTextBackend(&backend);
    fixture.clear(cx::rgb(0, 0, 0));
    cx::DrawList list;
    list.text(cx::Point{6.0f, 40.0f}, u8"Hi", cx::rgb(255, 255, 255));
    fixture.draw(list);

    STD_INSIST(fixture.countInk(0, 16, 60, 48) > 10);
    STD_INSIST(fixture.renderer.atlasGlyphs() >= 1u);
}

STD_TEST(GlClipIsAppliedPerCommandGroup) {
    Fixture fixture;
    requireContext(fixture);

    fixture.clear(cx::rgb(0, 0, 0));
    cx::DrawList list;
    list.clip(cx::Rect{20.0f, 20.0f, 40.0f, 40.0f});
    list.rect(cx::Rect{0.0f, 0.0f, 128.0f, 96.0f}, cx::rgb(255, 0, 0));
    list.unclip();
    list.rect(cx::Rect{0.0f, 80.0f, 10.0f, 10.0f}, cx::rgb(0, 255, 0));
    fixture.draw(list);

    const cx::Color inside = fixture.at(30, 30);
    STD_INSIST(inside.r == 255 && inside.g == 0);

    const cx::Color clipped = fixture.at(5, 5);
    STD_INSIST(clipped.r == 0 && clipped.g == 0);

    const cx::Color afterUnclip = fixture.at(5, 85);
    STD_INSIST(afterUnclip.g == 255 && afterUnclip.r == 0);
}

STD_TEST(GlTextPangoPaintsInk) {
    Fixture fixture;
    requireContext(fixture);

    cx::PangoTextBackend backend;

    if (!backend.valid()) {
        return;
    }
    fixture.renderer.setTextBackend(&backend);
    fixture.clear(cx::rgb(0, 0, 0));
    cx::DrawList list;
    list.text(cx::Point{6.0f, 40.0f}, u8"Hi", cx::rgb(255, 255, 255));
    fixture.draw(list);

    STD_INSIST(fixture.countInk(0, 16, 60, 48) > 10);
    STD_INSIST(fixture.renderer.atlasGlyphs() >= 1u);
}

STD_TEST(GlDamageLeavesOutsideUntouched) {
    Fixture fixture;
    requireContext(fixture);

    fixture.clear(cx::rgb(0, 0, 0));
    cx::DrawList list;
    list.rect(cx::Rect{0.0f, 0.0f, 128.0f, 96.0f}, cx::rgb(0, 0, 255));
    const cx::Rect damage{40.0f, 10.0f, 20.0f, 20.0f};
    fixture.draw(list, &damage, 1);

    const cx::Color damaged = fixture.at(50, 20);
    STD_INSIST(damaged.b == 255);

    const cx::Color untouched = fixture.at(5, 50);
    STD_INSIST(untouched.b == 0);
}

STD_TEST(GlRepeatIsDeterministic) {
    Fixture fixture;
    requireContext(fixture);

    cx::DrawList list;
    list.rect(cx::Rect{4.0f, 4.0f, 40.0f, 20.0f}, cx::rgba(200, 100, 50, 128));
    list.round(cx::Rect{10.0f, 30.0f, 18.0f, 18.0f}, 9.0f, cx::rgb(0, 200, 0));
    list.text(cx::Point{8.0f, 60.0f}, u8"ok", cx::rgb(255, 255, 255));

    fixture.clear(cx::rgb(0, 0, 0));
    fixture.draw(list);
    stl::Buffer first;
    first.grow(fixture.pixels.length());
    std::memcpy(first.mutData(), fixture.pixels.data(), fixture.pixels.length());

    fixture.clear(cx::rgb(0, 0, 0));
    fixture.draw(list);

    STD_INSIST(std::memcmp(first.data(), fixture.pixels.data(), first.length()) == 0);
}

STD_TEST(GlVertexCapacityIsStableAcrossFrames) {
    Fixture fixture;
    requireContext(fixture);

    cx::DrawList list;
    for (i32 i = 0; i < 10; ++i) {
        list.rect(cx::Rect{2.0f, static_cast<float>(i) * 8.0f, 100.0f, 6.0f}, cx::rgb(20, 20, 20));
    }
    fixture.clear(cx::rgb(0, 0, 0));
    fixture.draw(list);
    const u32 capacity = fixture.renderer.vertexCapacity();
    STD_INSIST(capacity > 0u);

    fixture.draw(list);
    STD_INSIST(fixture.renderer.vertexCapacity() == capacity);
    STD_INSIST(fixture.renderer.drawCalls() > 0u);
}

STD_TEST(GlRendersIntoA4KSurface) {
    Fixture fixture;
    if (!fixture.init(3840, 2160)) {
        return;
    }

    fixture.clear(cx::rgb(0, 0, 0));
    cx::DrawList list;
    list.rect(cx::Rect{100.0f, 100.0f, 200.0f, 100.0f}, cx::rgb(255, 128, 0));
    fixture.draw(list);

    const cx::Color inside = fixture.at(150, 150);
    STD_INSIST(inside.r == 255 && inside.g == 128 && inside.b == 0);
}
}
#endif
