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

        // Keeps the surface (physical pixels) fixed and shrinks the logical
        // scene, which is exactly the windowed HiDPI arrangement: the draw list
        // is in points, the viewport/scissor and the glyph masks are physical.
        void setScale(cx::f32 scale) {
            renderer.setContentScale(scale);
            renderer.resize(static_cast<i32>(static_cast<cx::f32>(width) / scale), static_cast<i32>(static_cast<cx::f32>(height) / scale));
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

    // ---- randomized property inputs --------------------------------------
    //
    // The same xorshift32 generator mol/layout's property tests use: bounded
    // iteration counts, fixed seeds, inline expectations, no stored images.

    struct Rng {
        u32 state;

        explicit Rng(u32 seed)
            : state(seed) {
        }

        u32 next() noexcept {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;

            return state;
        }

        u32 below(u32 n) noexcept {
            return next() % n;
        }

        bool coin() noexcept {
            return (next() & 1u) != 0u;
        }
    };

    bool sameRect(cx::Rect a, cx::Rect b) {
        return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h;
    }

    // Integer-aligned rectangles: the CPU and GPU paths both fill whole pixels
    // for those, so a test-side pixel model stays exact (no antialiasing).
    cx::Rect randomRect(Rng& rng) {
        const float x = static_cast<float>(-30 + static_cast<i32>(rng.below(171)));
        const float y = static_cast<float>(-20 + static_cast<i32>(rng.below(141)));
        const float w = static_cast<float>(1 + rng.below(60));
        const float h = static_cast<float>(1 + rng.below(50));

        return cx::Rect{x, y, w, h};
    }

    // Clips go past every edge, so fully off-canvas scissors are exercised too.
    cx::Rect randomClip(Rng& rng) {
        const float x = static_cast<float>(-60 + static_cast<i32>(rng.below(261)));
        const float y = static_cast<float>(-50 + static_cast<i32>(rng.below(221)));
        const float w = static_cast<float>(1 + rng.below(90));
        const float h = static_cast<float>(1 + rng.below(80));

        return cx::Rect{x, y, w, h};
    }

    u32 packColor(cx::Color color) {
        return (static_cast<u32>(color.r) << 16) | (static_cast<u32>(color.g) << 8) | static_cast<u32>(color.b);
    }

    // A deterministic shaper stand-in for the B13 atlas-key tests. It stamps
    // glyph ids that are deliberately unrelated to code points, collapses "fi"
    // and the Arabic lam-alef pair into one glyph, and can report two different
    // ids for one code point — the only B4 property the renderer may rely on.
    // Unlike real shaping it needs no font, so the key tests are exact on every
    // host.
    class ShapedTestBackend final: public cx::TextBackend {
    public:
        bool stampIds = true;
        mutable u32 rasterizedIds[8] = {};
        mutable size_t rasterizedCount = 0;

        bool sawGlyphId(u32 id) const {
            for (size_t i = 0; i < rasterizedCount; ++i) {
                if (rasterizedIds[i] == id) {
                    return true;
                }
            }

            return false;
        }

        bool match(stl::StringView) const noexcept override {
            return true;
        }

        cx::ShapedText shape(stl::StringView text, cx::TextStyle, cx::Glyph* glyphs, size_t capacity) const noexcept override {
            const u8* data = text.data();
            const size_t length = text.length();
            cx::Glyph scratch[8];
            size_t total = 0;
            float pen = 0.0f;

            const auto add = [&](u32 codepoint, u32 id, float x, float advance) noexcept {
                if (total < 8u) {
                    scratch[total] = cx::Glyph{codepoint, 0u, static_cast<u32>(total), x, advance, id};
                }
                ++total;
                pen = x + advance;
            };

            if (stampIds && length == 2u && data[0] == u8'f' && data[1] == u8'i') {
                // A Latin ligature: two code points, one glyph, one cluster.
                add(u8'f', 1001u, 0.0f, 16.0f);
            } else if (stampIds && length == 4u && data[0] == 0xD9u && data[1] == 0x84u && data[2] == 0xD8u && data[3] == 0xA7u) {
                // The lam-alef ligature (U+0644 U+0627): one joined glyph.
                add(0x0644u, 1002u, 0.0f, 16.0f);
            } else if (stampIds && length == 4u && data[0] == u8's' && data[1] == u8'a' && data[2] == u8'm' && data[3] == u8'e') {
                // One code point, two shaped ids (a composed and a plain form).
                add(u8's', 6001u, 0.0f, 8.0f);
                add(u8's', 6002u, 8.0f, 8.0f);
            } else if (stampIds && length == 3u && data[0] == u8'#') {
                // Distinct ids for the capacity test.
                add(u8'A', 30000u + (static_cast<u32>(data[1]) << 8) + static_cast<u32>(data[2]), 0.0f, 8.0f);
            } else {
                for (size_t i = 0; i < length; ++i) {
                    add(data[i], stampIds ? 2000u + static_cast<u32>(data[i]) : cx::noGlyphId, static_cast<float>(i) * 8.0f, 8.0f);
                }
            }

            cx::ShapedText shaped{};
            shaped.glyphs = glyphs;
            shaped.width = pen;
            shaped.ascent = 10.0f;
            shaped.descent = 4.0f;
            shaped.clusters = total;

            if (glyphs != nullptr) {
                const size_t stored = capacity < total ? capacity : total;

                for (size_t i = 0; i < stored; ++i) {
                    glyphs[i] = scratch[i];
                }
                shaped.count = stored;
            }
            shaped.truncated = shaped.count < total;

            return shaped;
        }

        bool rasterize(const cx::ShapedText& shaped, cx::Point origin, u8* mask, i32 width, i32 height, i32 stride) const noexcept override {
            if (mask == nullptr || width <= 0 || height <= 0 || stride < width || shaped.glyphs == nullptr || shaped.count == 0) {
                return false;
            }

            for (i32 y = 0; y < height; ++y) {
                std::memset(mask + static_cast<size_t>(y) * static_cast<size_t>(stride), 0, static_cast<size_t>(width));
            }

            for (size_t i = 0; i < shaped.count; ++i) {
                if (rasterizedCount < 8u) {
                    rasterizedIds[rasterizedCount++] = shaped.glyphs[i].glyph;
                }
            }

            // Deterministic ink: a four-pixel block at the cell's origin, so the
            // mask is non-empty whatever the metrics are.
            const i32 left = static_cast<i32>(origin.x);
            const i32 top = static_cast<i32>(origin.y);

            for (i32 y = 0; y < 4; ++y) {
                for (i32 x = 0; x < 4; ++x) {
                    const i32 px = left + x;
                    const i32 py = top + y;

                    if (px >= 0 && px < width && py >= 0 && py < height) {
                        mask[static_cast<size_t>(py) * static_cast<size_t>(stride) + static_cast<size_t>(px)] = 255;
                    }
                }
            }

            return true;
        }

        cx::TextMetrics metrics(cx::TextStyle) const noexcept override {
            return cx::stubTextMetrics;
        }
    };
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

STD_TEST(GlAtlasKeyIncludesContentScale) {
    Fixture fixture;
    requireContext(fixture);

    cx::DrawList list;
    list.text(cx::Point{8.0f, 40.0f}, u8"Hxo", cx::rgb(255, 255, 255));

    // The key is (text backend, style size x content scale, code point). The
    // stub ignores TextStyle::size by contract, so the masks are identical at
    // every scale — but each scale is a separate cache record, which is what
    // makes the scalable backends re-rasterize instead of magnify.
    fixture.setScale(1.0f);
    fixture.draw(list);
    STD_INSIST(fixture.renderer.atlasGlyphs() == 3u);

    fixture.setScale(1.25f);
    fixture.draw(list);
    STD_INSIST(fixture.renderer.atlasGlyphs() == 6u);

    // The same scale again is a cache hit: no growth.
    fixture.draw(list);
    STD_INSIST(fixture.renderer.atlasGlyphs() == 6u);

    fixture.setScale(1.5f);
    fixture.draw(list);
    STD_INSIST(fixture.renderer.atlasGlyphs() == 9u);

    fixture.setScale(2.0f);
    fixture.draw(list);
    STD_INSIST(fixture.renderer.atlasGlyphs() == 12u);

    // Coming back hits the 1.0 record instead of uploading a thirteenth.
    fixture.setScale(1.0f);
    fixture.draw(list);
    STD_INSIST(fixture.renderer.atlasGlyphs() == 12u);
}

STD_TEST(GlAtlasRasterizesGlyphsAtPhysicalSize) {
    Fixture fixture;
    requireContext(fixture);

    cx::SdlTtfBackend backend;

    if (!backend.valid()) {
        return;
    }
    fixture.renderer.setTextBackend(&backend);

    cx::DrawList list;
    list.text(cx::Point{4.0f, 24.0f}, u8"H", cx::rgb(255, 255, 255));

    fixture.setScale(1.0f);
    fixture.draw(list);
    const i32 logicalHeight = fixture.renderer.atlasGlyphHeight(static_cast<u32>('H'));
    STD_INSIST(logicalHeight > 0);

    // 1.25 is its own record with its own mask: taller than the 1.0 mask, and
    // both entries live in the cache at once.
    fixture.setScale(1.25f);
    fixture.draw(list);
    const i32 fractionalHeight = fixture.renderer.atlasGlyphHeight(static_cast<u32>('H'));
    STD_INSIST(fractionalHeight > logicalHeight);
    STD_INSIST(fixture.renderer.atlasGlyphs() == 2u);

    fixture.setScale(2.0f);
    fixture.draw(list);
    const i32 physicalHeight = fixture.renderer.atlasGlyphHeight(static_cast<u32>('H'));

    // A mask rasterized at 16 px * 2 is twice as tall (rounding/hinting allows a
    // pixel); a magnified 1x mask would still measure 16 px.
    STD_INSIST(physicalHeight >= logicalHeight * 2 - 2);
    STD_INSIST(physicalHeight <= logicalHeight * 2 + 2);
    STD_INSIST(physicalHeight > fractionalHeight);
    // All three densities coexist in the cache.
    STD_INSIST(fixture.renderer.atlasGlyphs() == 3u);
}

STD_TEST(GlAtlasMagnifiesSizeInvariantBackend) {
    // The stub's metrics are fixed by contract, so a larger style cannot yield a
    // larger glyph. The renderer keeps the logical mask and lets the viewport
    // magnify it, instead of shrinking the fixed 8 px box inside the line box.
    Fixture fixture;
    requireContext(fixture);

    cx::DrawList list;
    list.text(cx::Point{4.0f, 40.0f}, u8"H", cx::rgb(255, 255, 255));
    fixture.setScale(1.0f);
    fixture.draw(list);
    const i32 logicalHeight = fixture.renderer.atlasGlyphHeight(static_cast<u32>('H'));
    STD_INSIST(logicalHeight == 14);

    fixture.setScale(2.0f);
    fixture.draw(list);
    STD_INSIST(fixture.renderer.atlasGlyphHeight(static_cast<u32>('H')) == logicalHeight);

    // Magnified by the viewport: the ink now covers twice the physical height,
    // so it reaches rows a 1x box could not.
    STD_INSIST(fixture.countInk(0, 52, 40, 92) > 10);
}

STD_TEST(GlAtlasDropsMasksWhenTheBackendChanges) {
    Fixture fixture;
    requireContext(fixture);

    cx::DrawList list;
    list.text(cx::Point{8.0f, 40.0f}, u8"ok", cx::rgb(255, 255, 255));
    fixture.draw(list);
    STD_INSIST(fixture.renderer.atlasGlyphs() == 2u);

    cx::SdlTtfBackend backend;

    if (!backend.valid()) {
        return;
    }
    fixture.renderer.setTextBackend(&backend);
    STD_INSIST(fixture.renderer.atlasGlyphs() == 0u);
    fixture.draw(list);
    STD_INSIST(fixture.renderer.atlasGlyphs() >= 1u);
}

// B13: the atlas key follows the shaper's glyph id, not the code point, so a
// ligature is one mask and a joined form is not the isolated one.
STD_TEST(GlAtlasKeysLigaturesByShapedGlyphId) {
    Fixture fixture;
    requireContext(fixture);

    ShapedTestBackend backend;
    fixture.renderer.setTextBackend(&backend);

    fixture.clear(cx::rgb(0, 0, 0));
    cx::DrawList list;
    list.text(cx::Point{8.0f, 30.0f}, u8"fi", cx::rgb(255, 255, 255));
    list.text(cx::Point{8.0f, 60.0f}, u8"\u0644\u0627", cx::rgb(255, 255, 255));
    fixture.draw(list);

    // Two glyph ids for four code points: one mask per shaped glyph (one quad
    // each). Keying by code point would have cached four entries and drawn the
    // isolated forms.
    STD_INSIST(fixture.renderer.atlasGlyphs() == 2u);
    STD_INSIST(fixture.renderer.vertexCount() == 8u);
    STD_INSIST(fixture.renderer.atlasShapedGlyphWidth(1001u) > 0);
    STD_INSIST(fixture.renderer.atlasShapedGlyphHeight(1001u) > 0);
    STD_INSIST(fixture.renderer.atlasShapedGlyphWidth(1002u) > 0);
    STD_INSIST(fixture.renderer.atlasShapedGlyphHeight(1002u) > 0);
    STD_INSIST(fixture.renderer.atlasGlyphWidth(static_cast<u32>(u8'f')) == 0);
    STD_INSIST(fixture.renderer.atlasGlyphWidth(0x0644u) == 0);

    // The mask was rasterized from the shaped id, exactly what B4's rasterize()
    // contract needs to paint the joined outline.
    STD_INSIST(backend.sawGlyphId(1001u));
    STD_INSIST(backend.sawGlyphId(1002u));
    STD_INSIST(!backend.sawGlyphId(static_cast<u32>(u8'f')));
}

STD_TEST(GlAtlasSeparatesDistinctGlyphIdsOfOneCodePoint) {
    Fixture fixture;
    requireContext(fixture);

    ShapedTestBackend backend;
    fixture.renderer.setTextBackend(&backend);

    fixture.clear(cx::rgb(0, 0, 0));
    cx::DrawList list;
    list.text(cx::Point{8.0f, 40.0f}, u8"same", cx::rgb(255, 255, 255));
    fixture.draw(list);

    // Two ids for one code point are two entries; a code point key would have
    // shared one mask between two different outlines.
    STD_INSIST(fixture.renderer.atlasGlyphs() == 2u);
    STD_INSIST(fixture.renderer.atlasShapedGlyphWidth(6001u) > 0);
    STD_INSIST(fixture.renderer.atlasShapedGlyphWidth(6002u) > 0);
    STD_INSIST(fixture.renderer.atlasGlyphWidth(static_cast<u32>(u8's')) == 0);
}

STD_TEST(GlAtlasFallsBackToCodePointsWithoutGlyphIds) {
    Fixture fixture;
    requireContext(fixture);

    // A backend without a shaper (the stub, sdl_ttf) stamps noGlyphId: the
    // pre-B13 code point path must still serve, so "fi" stays two isolated
    // masks and no shaped entry exists.
    ShapedTestBackend backend;
    backend.stampIds = false;
    fixture.renderer.setTextBackend(&backend);

    fixture.clear(cx::rgb(0, 0, 0));
    cx::DrawList list;
    list.text(cx::Point{8.0f, 40.0f}, u8"fi", cx::rgb(255, 255, 255));
    fixture.draw(list);

    STD_INSIST(fixture.renderer.atlasGlyphs() == 2u);
    STD_INSIST(fixture.renderer.atlasGlyphWidth(static_cast<u32>(u8'f')) > 0);
    STD_INSIST(fixture.renderer.atlasGlyphWidth(static_cast<u32>(u8'i')) > 0);
    STD_INSIST(fixture.renderer.atlasShapedGlyphWidth(1001u) == 0);
    STD_INSIST(backend.sawGlyphId(cx::noGlyphId));
}

STD_TEST(GlAtlasStubKeysByCodePoint) {
    Fixture fixture;
    requireContext(fixture);

    cx::DrawList list;
    list.text(cx::Point{8.0f, 40.0f}, u8"Hi", cx::rgb(255, 255, 255));
    fixture.draw(list);

    // The deterministic stub stamps no ids, so its masks are the code point
    // entries the pre-B13 tests and the magnified-size path depend on.
    STD_INSIST(fixture.renderer.atlasGlyphs() == 2u);
    STD_INSIST(fixture.renderer.atlasGlyphWidth(static_cast<u32>(u8'H')) > 0);
    STD_INSIST(fixture.renderer.atlasGlyphHeight(static_cast<u32>(u8'H')) > 0);
    STD_INSIST(fixture.renderer.atlasShapedGlyphWidth(1001u) == 0);
}

STD_TEST(GlAtlasStaysBoundedWhenGlyphIdsKeepGrowing) {
    Fixture fixture;
    requireContext(fixture);

    ShapedTestBackend backend;
    fixture.renderer.setTextBackend(&backend);

    // More unique glyph ids than the 4096-entry table and than the 1024 square
    // can hold: the cache reclaims itself instead of growing, and still draws.
    cx::DrawList list;
    // DrawList records borrowed StringViews, so the command bytes must outlive
    // the list until fixture.draw() has consumed it.
    u8 texts[4500u * 3u];

    for (u32 i = 0; i < 4500u; ++i) {
        u8* text = texts + static_cast<size_t>(i) * 3u;
        text[0] = u8'#';
        text[1] = static_cast<u8>(i & 0xFFu);
        text[2] = static_cast<u8>((i >> 8) & 0xFFu);
        list.text(cx::Point{4.0f, 20.0f}, stl::StringView{text, 3}, cx::rgb(255, 255, 255));
    }
    fixture.draw(list);

    STD_INSIST(fixture.renderer.atlasSize() == 1024u);
    STD_INSIST(fixture.renderer.atlasGlyphs() > 0u);
    STD_INSIST(fixture.renderer.atlasGlyphs() < 4096u);
    STD_INSIST(fixture.renderer.vertexCount() == 4500u * 4u);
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
STD_TEST(RandomBatchesFlushOnClipStateChangeAndSkipEmpty) {
    Fixture fixture;
    requireContext(fixture);

    // Two commands in one clip state share a batch; an empty text command
    // between them is not a batch of its own.
    {
        cx::DrawList list;
        u8 empty[1] = {};
        list.rect(cx::Rect{4.0f, 4.0f, 20.0f, 20.0f}, cx::rgb(255, 0, 0));
        list.text(cx::Point{8.0f, 8.0f}, stl::StringView(empty, static_cast<size_t>(0)), cx::rgb(255, 255, 255));
        list.rect(cx::Rect{40.0f, 4.0f, 20.0f, 20.0f}, cx::rgb(0, 255, 0));

        fixture.renderer.draw(list);

        STD_INSIST(fixture.renderer.drawCalls() == 1u);
        STD_INSIST(fixture.renderer.vertexCount() == 8u);

        // A clip change flushes: unclipped, clipped, unclipped = three batches.
        list.clear();
        list.rect(cx::Rect{0.0f, 0.0f, 20.0f, 20.0f}, cx::rgb(255, 0, 0));
        list.clip(cx::Rect{10.0f, 10.0f, 40.0f, 40.0f});
        list.rect(cx::Rect{0.0f, 0.0f, 20.0f, 20.0f}, cx::rgb(0, 255, 0));
        list.unclip();
        list.rect(cx::Rect{0.0f, 0.0f, 20.0f, 20.0f}, cx::rgb(0, 0, 255));

        fixture.renderer.draw(list);

        STD_INSIST(fixture.renderer.drawCalls() == 3u);
        STD_INSIST(fixture.renderer.vertexCount() == 12u);
    }

    // Randomized: one draw call per non-empty clip-state run, every quad kept,
    // and a run whose scissor misses the canvas draws nothing.
    const u32 seeds[] = {5u, 61u, 808u};

    for (u32 seed : seeds) {
        Rng rng(seed);

        for (u32 iteration = 0; iteration < 80u; ++iteration) {
            cx::DrawList list;
            u8 empty[1] = {};
            u32 depth = 0;
            const u32 ops = 1u + rng.below(12u);

            for (u32 op = 0; op < ops; ++op) {
                const u32 action = rng.below(10u);

                if (action < 3u && depth < 3u) {
                    list.clip(randomClip(rng));
                    ++depth;
                } else if (action == 3u && depth > 0u) {
                    list.unclip();
                    --depth;
                } else if (action < 9u) {
                    if (rng.coin()) {
                        list.rect(randomRect(rng), cx::rgb(255, 0, 0));
                    } else {
                        const cx::Rect rect = randomRect(rng);
                        list.round(rect, rng.coin() ? 0.0f : rect.h * 0.5f, cx::rgb(0, 255, 0));
                    }
                } else {
                    list.text(cx::Point{4.0f, 4.0f}, stl::StringView(empty, static_cast<size_t>(0)), cx::rgb(255, 255, 255));
                }
            }

            const cx::Rect full{0.0f, 0.0f, static_cast<float>(fixture.width), static_cast<float>(fixture.height)};

            u32 expectedBatches = 0u;
            u32 expectedDraws = 0u;
            u32 geometryCommands = 0u;
            bool open = false;
            bool openClipped = false;
            cx::Rect openClip{};
            bool openHasGeometry = false;
            bool openVisible = false;

            for (size_t i = 0; i < list.commands().length(); ++i) {
                const cx::DrawCommand& command = list.commands()[i];

                if (command.kind == cx::DrawCommandKind::Clip || command.kind == cx::DrawCommandKind::Unclip) {
                    continue;
                }

                // Only rects and rounds are recorded here (text is empty), so
                // every remaining command produces exactly one quad.
                const bool hasGeometry = command.kind == cx::DrawCommandKind::Rect || command.kind == cx::DrawCommandKind::Round;

                if (hasGeometry) {
                    ++geometryCommands;
                }

                const bool visible = !command.clipped || !cx::isEmpty(cx::intersect(command.clip, full));

                if (!open || command.clipped != openClipped || (command.clipped && !sameRect(command.clip, openClip))) {
                    if (open && openHasGeometry) {
                        ++expectedBatches;

                        if (openVisible) {
                            ++expectedDraws;
                        }
                    }

                    open = true;
                    openClipped = command.clipped;
                    openClip = command.clip;
                    openHasGeometry = hasGeometry;
                    openVisible = hasGeometry && visible;
                } else if (hasGeometry) {
                    openHasGeometry = true;
                    openVisible = visible;
                }
            }

            if (open && openHasGeometry) {
                ++expectedBatches;

                if (openVisible) {
                    ++expectedDraws;
                }
            }

            fixture.renderer.draw(list);

            STD_INSIST(fixture.renderer.drawCalls() == expectedDraws);
            STD_INSIST(fixture.renderer.vertexCount() == geometryCommands * 4u);
            // No empty batch: a batch always holds at least one command.
            STD_INSIST(expectedBatches <= geometryCommands);

            // The same list twice is the same batch plan.
            fixture.renderer.draw(list);

            STD_INSIST(fixture.renderer.drawCalls() == expectedDraws);
            STD_INSIST(fixture.renderer.vertexCount() == geometryCommands * 4u);
        }
    }
}

STD_TEST(RandomScissorAndCommandOrderMatchThePixelModel) {
    Fixture fixture;
    requireContext(fixture);

    constexpr i32 canvasWidth = 128;
    constexpr i32 canvasHeight = 96;
    static u32 model[canvasWidth * canvasHeight];

    const cx::Color palette[] = {
        cx::rgb(255, 0, 0),
        cx::rgb(0, 255, 0),
        cx::rgb(0, 0, 255),
        cx::rgb(255, 255, 0),
        cx::rgb(0, 255, 255),
        cx::rgb(255, 0, 255),
        cx::rgb(128, 64, 32),
    };

    const u32 seeds[] = {11u, 2024u};

    for (u32 seed : seeds) {
        Rng rng(seed);

        for (u32 iteration = 0; iteration < 60u; ++iteration) {
            cx::DrawList list;
            u8 empty[1] = {};
            u32 depth = 0;
            const u32 ops = 1u + rng.below(10u);

            for (u32 op = 0; op < ops; ++op) {
                const u32 action = rng.below(10u);

                if (action < 3u && depth < 3u) {
                    list.clip(randomClip(rng));
                    ++depth;
                } else if (action == 3u && depth > 0u) {
                    list.unclip();
                    --depth;
                } else if (action < 9u) {
                    list.rect(randomRect(rng), palette[rng.below(7u)]);
                } else {
                    list.text(cx::Point{4.0f, 4.0f}, stl::StringView(empty, static_cast<size_t>(0)), cx::rgb(255, 255, 255));
                }
            }

            // Reference raster: paint the rects in list order into a canvas,
            // honouring each command's recorded clip as a whole-pixel scissor.
            for (i32 i = 0; i < canvasWidth * canvasHeight; ++i) {
                model[i] = 0u;
            }

            for (size_t i = 0; i < list.commands().length(); ++i) {
                const cx::DrawCommand& command = list.commands()[i];

                if (command.kind != cx::DrawCommandKind::Rect) {
                    continue;
                }

                const i32 x0 = static_cast<i32>(command.rect.x);
                const i32 y0 = static_cast<i32>(command.rect.y);
                const i32 x1 = static_cast<i32>(command.rect.right());
                const i32 y1 = static_cast<i32>(command.rect.bottom());
                const i32 clipX0 = static_cast<i32>(command.clip.x);
                const i32 clipY0 = static_cast<i32>(command.clip.y);
                const i32 clipX1 = static_cast<i32>(command.clip.right());
                const i32 clipY1 = static_cast<i32>(command.clip.bottom());

                for (i32 y = 0; y < canvasHeight; ++y) {
                    if (y < y0 || y + 1 > y1) {
                        continue;
                    }

                    if (command.clipped && (y < clipY0 || y + 1 > clipY1)) {
                        continue;
                    }

                    for (i32 x = 0; x < canvasWidth; ++x) {
                        if (x < x0 || x + 1 > x1) {
                            continue;
                        }

                        if (command.clipped && (x < clipX0 || x + 1 > clipX1)) {
                            continue;
                        }

                        model[y * canvasWidth + x] = packColor(command.color);
                    }
                }
            }

            fixture.clear(cx::rgb(0, 0, 0));
            fixture.draw(list);

            for (i32 y = 0; y < canvasHeight; ++y) {
                for (i32 x = 0; x < canvasWidth; ++x) {
                    STD_INSIST(packColor(fixture.at(x, y)) == model[y * canvasWidth + x]);
                }
            }
        }
    }
}
}
#endif
