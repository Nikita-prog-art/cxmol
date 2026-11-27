#include <mol/gl/renderer.h>
#include <mol/render/renderer.h>
#include <mol/render/scene.h>

#include <mol/paint/draw_list.h>
#include <mol/text/text.h>

#include <std/lib/vector.h>
#include <std/str/view.h>
#include <std/tst/ut.h>
#include <std/sys/types.h>

#include <cstddef>
#include <cstring>

// GPU-free half of the renderer seam: the shared scene builder. Everything here
// runs without a graphics device, which is what keeps the batching, the atlas
// key and the em-scale contract covered on a host with no ICD.
using namespace stl;
using cx::f32;

namespace {
    struct Upload {
        u32 x;
        u32 y;
        i32 width;
        i32 height;
    };

    // Records every mask the builder hands out, so a test can assert that the
    // atlas packing actually reached a backend.
    struct RecordingSink: public cx::render::GlyphSink {
        stl::Vector<Upload> uploads;
        u32 clears = 0;

        void uploadGlyph(u32 x, u32 y, i32 width, i32 height, u8 const*) noexcept override {
            uploads.pushBack(Upload{x, y, width, height});
        }

        void clearAtlas() noexcept override {
            clears++;
        }
    };

    // A backend whose metrics follow TextStyle::size, i.e. the real font
    // backends. The stub is the documented size-invariant exception, so this
    // one wraps it and scales only the line box.
    struct ScalableBackend: public cx::TextBackend {
        cx::StubTextBackend inner;

        bool match(stl::StringView family) const noexcept override {
            return inner.match(family);
        }

        cx::ShapedText shape(stl::StringView text, cx::TextStyle style, cx::Glyph* glyphs = nullptr, size_t capacity = 0) const noexcept override {
            return inner.shape(text, style, glyphs, capacity);
        }

        bool rasterize(const cx::ShapedText& shaped, cx::Point origin, u8* mask, i32 width, i32 height, i32 stride) const noexcept override {
            return inner.rasterize(shaped, origin, mask, width, height, stride);
        }

        cx::TextMetrics metrics(cx::TextStyle style) const noexcept override {
            const cx::TextMetrics base = inner.metrics(style);
            const cx::f32 ratio = style.size / cx::defaultTextStyle().size;

            return cx::TextMetrics{base.advance, base.ascent * ratio, base.descent * ratio, base.lineHeight * ratio};
        }
    };

    cx::Rect unitRect(f32 x, f32 y) {
        return cx::Rect{x, y, 10.0f, 10.0f};
    }
}

STD_TEST_SUITE(MolRender) {
STD_TEST(SceneBuilderCompilesARectIntoOneBatch) {
    cx::render::SceneBuilder builder;
    cx::DrawList list;
    list.rect(unitRect(0.0f, 0.0f), cx::rgb(255, 0, 0));
    builder.build(list);

    STD_INSIST(builder.vertices().length() == 4u);
    STD_INSIST(builder.indices().length() == 6u);
    STD_INSIST(builder.groups().length() == 1u);

    const cx::render::Group& group = builder.groups()[0];
    STD_INSIST(!group.clipped);
    STD_INSIST(group.firstIndex == 0u);
    STD_INSIST(group.indexCount == 6u);

    // A plain fill is mode 2 and carries no SDF radius: whole-pixel rectangles
    // take the cheap path in both backends.
    const cx::render::Vertex& first = builder.vertices()[0];
    STD_INSIST(first.mode == 2.0f);
    STD_INSIST(first.radius == 0.0f);
    STD_INSIST(first.x == 0.0f && first.y == 0.0f);
    STD_INSIST(first.r == 1.0f && first.g == 0.0f && first.b == 0.0f && first.a == 1.0f);
    STD_INSIST(first.rectW == 10.0f && first.rectH == 10.0f);
}

STD_TEST(SceneBuilderRoundsKeepTheSdfRadius) {
    cx::render::SceneBuilder builder;
    cx::DrawList list;
    list.round(cx::Rect{0.0f, 0.0f, 40.0f, 20.0f}, 100.0f, cx::rgb(0, 255, 0));
    builder.build(list);

    STD_INSIST(builder.vertices().length() == 4u);
    const cx::render::Vertex& first = builder.vertices()[0];
    STD_INSIST(first.mode == 0.0f);
    // Clamped to min(w, h) / 2, exactly like the CPU rasterizer.
    STD_INSIST(first.radius == 10.0f);
}

STD_TEST(SceneBuilderSplitsBatchesOnClipChanges) {
    cx::render::SceneBuilder builder;
    cx::DrawList list;
    list.rect(unitRect(0.0f, 0.0f), cx::rgb(255, 255, 255));
    list.clip(cx::Rect{0.0f, 0.0f, 20.0f, 20.0f});
    list.rect(unitRect(4.0f, 4.0f), cx::rgb(255, 255, 255));
    list.rect(unitRect(8.0f, 8.0f), cx::rgb(255, 255, 255));
    list.unclip();
    list.rect(unitRect(12.0f, 12.0f), cx::rgb(255, 255, 255));
    builder.build(list);

    STD_INSIST(builder.vertices().length() == 16u);
    STD_INSIST(builder.groups().length() == 3u);
    STD_INSIST(!builder.groups()[0].clipped && builder.groups()[0].firstIndex == 0u && builder.groups()[0].indexCount == 6u);
    // The two clipped rects share one batch: the clip did not change between
    // them, which is what keeps a list with one clip cheap.
    STD_INSIST(builder.groups()[1].clipped && builder.groups()[1].firstIndex == 6u && builder.groups()[1].indexCount == 12u);
    STD_INSIST(builder.groups()[1].clip.w == 20.0f);
    STD_INSIST(!builder.groups()[2].clipped && builder.groups()[2].firstIndex == 18u && builder.groups()[2].indexCount == 6u);
}

STD_TEST(SceneBuilderSkipsEmptyAndClipOnlyLists) {
    cx::render::SceneBuilder builder;
    cx::DrawList empty;
    builder.build(empty);
    STD_INSIST(builder.vertices().length() == 0u);
    STD_INSIST(builder.indices().length() == 0u);
    STD_INSIST(builder.groups().length() == 0u);

    cx::DrawList clipsOnly;
    clipsOnly.clip(cx::Rect{1.0f, 2.0f, 3.0f, 4.0f});
    clipsOnly.unclip();
    builder.build(clipsOnly);
    STD_INSIST(builder.vertices().length() == 0u);
    // An empty group must not become a draw call: it carries no indices.
    STD_INSIST(builder.groups().length() == 0u);
}

STD_TEST(SceneBuilderRepeatIsByteIdentical) {
    cx::render::SceneBuilder builder;
    cx::DrawList list;
    list.rect(unitRect(1.0f, 2.0f), cx::rgb(10, 20, 30));
    list.round(cx::Rect{3.0f, 4.0f, 20.0f, 10.0f}, 4.0f, cx::rgb(200, 100, 50));
    list.text(cx::Point{5.0f, 30.0f}, u8"AB", cx::rgb(255, 255, 255));

    builder.build(list);
    const size_t bytes = builder.vertices().length() * sizeof(cx::render::Vertex);
    stl::Buffer first;
    first.grow(bytes);
    std::memcpy(first.mutData(), builder.vertices().data(), bytes);

    builder.build(list);
    STD_INSIST(builder.vertices().length() * sizeof(cx::render::Vertex) == bytes);
    STD_INSIST(std::memcmp(builder.vertices().data(), first.data(), bytes) == 0);
}

STD_TEST(SceneBuilderAtlasKeyCarriesTheContentScale) {
    RecordingSink sink;
    cx::render::SceneBuilder builder(&sink);
    cx::DrawList list;
    list.text(cx::Point{0.0f, 20.0f}, u8"AB", cx::rgb(255, 255, 255));

    builder.build(list);
    const u32 atUnitScale = builder.atlasGlyphs();
    STD_INSIST(atUnitScale == 2u);
    STD_INSIST(sink.uploads.length() == 2u);
    STD_INSIST(builder.atlasGlyphWidth(static_cast<u32>('A')) > 0);
    STD_INSIST(builder.atlasSize() == 1024u);

    // Same glyphs at a display density: a new key, so the masks are
    // re-rasterized instead of reused. The stub backend ignores the style size,
    // so the physical extent is unchanged — the entries are still distinct.
    builder.setContentScale(1.5f);
    STD_INSIST(builder.atlasGlyphWidth(static_cast<u32>('A')) == 0);
    builder.build(list);
    STD_INSIST(builder.atlasGlyphs() == 2u * atUnitScale);
    STD_INSIST(sink.uploads.length() == 2u * atUnitScale);

    // And back: the unit-scale masks are still cached (the atlas keeps one entry
    // per scale, it is never reset by a density change), so no new upload.
    builder.setContentScale(1.0f);
    STD_INSIST(builder.atlasGlyphWidth(static_cast<u32>('A')) > 0);
    builder.build(list);
    STD_INSIST(builder.atlasGlyphs() == 2u * atUnitScale);
    STD_INSIST(sink.uploads.length() == 2u * atUnitScale);
}

STD_TEST(SceneBuilderMagnifiesASizeInvariantBackend) {
    RecordingSink sink;
    cx::render::SceneBuilder builder(&sink);
    builder.setContentScale(2.0f);

    cx::DrawList list;
    list.text(cx::Point{0.0f, 20.0f}, u8"A", cx::rgb(255, 255, 255));
    builder.build(list);

    // The stub keeps its logical mask: the quad is its texel extent in logical
    // units, i.e. the viewport magnifies it.
    const i32 width = builder.atlasGlyphWidth(static_cast<u32>('A'));
    STD_INSIST(width > 0);
    STD_INSIST(builder.vertices()[0].rectW == static_cast<f32>(width));
    STD_INSIST(builder.vertices()[0].mode == 1.0f);
}

STD_TEST(SceneBuilderRasterizesAtThePhysicalEmOnAScalableBackend) {
    RecordingSink sink;
    cx::render::SceneBuilder builder(&sink);
    ScalableBackend backend;
    builder.setTextBackend(&backend);
    builder.setContentScale(2.0f);

    cx::DrawList list;
    list.text(cx::Point{0.0f, 20.0f}, u8"A", cx::rgb(255, 255, 255));
    builder.build(list);

    // Asked for the physical em, the scalable backend returns a bigger mask and
    // the quad is that mask divided back into logical points.
    const i32 width = builder.atlasGlyphWidth(static_cast<u32>('A'));
    STD_INSIST(width > 0);
    const f32 quad = builder.vertices()[0].rectW;
    STD_INSIST(quad == static_cast<f32>(width) / 2.0f);
}

STD_TEST(SceneBuilderDropsMasksWhenTheBackendChanges) {
    RecordingSink sink;
    cx::render::SceneBuilder builder(&sink);
    cx::DrawList list;
    list.text(cx::Point{0.0f, 20.0f}, u8"A", cx::rgb(255, 255, 255));
    builder.build(list);
    STD_INSIST(builder.atlasGlyphs() == 1u);

    ScalableBackend other;
    builder.setTextBackend(&other);
    STD_INSIST(builder.atlasGlyphs() == 0u);
    STD_INSIST(builder.atlasGlyphWidth(static_cast<u32>('A')) == 0);
    builder.build(list);
    STD_INSIST(builder.atlasGlyphs() == 1u);
    STD_INSIST(sink.uploads.length() == 2u);
}

STD_TEST(SceneBuilderUploadsLandInsideTheAtlas) {
    RecordingSink sink;
    cx::render::SceneBuilder builder(&sink);
    cx::DrawList list;
    list.text(cx::Point{0.0f, 20.0f}, u8"Hello", cx::rgb(255, 255, 255));
    builder.build(list);

    // 'l' appears twice and is uploaded once: the atlas is keyed by code point.
    STD_INSIST(sink.uploads.length() == 4u);
    for (size_t i = 0; i < sink.uploads.length(); ++i) {
        const Upload& upload = sink.uploads[i];
        STD_INSIST(upload.x + static_cast<u32>(upload.width) <= builder.atlasSize());
        STD_INSIST(upload.y + static_cast<u32>(upload.height) <= builder.atlasSize());
    }
}

STD_TEST(SceneBuilderVertexLayoutIsTheOneBothBackendsDeclare) {
    // The two backends hard-code the attribute offsets in their pipeline
    // descriptions, so the layout is part of the seam contract.
    STD_INSIST(sizeof(cx::render::Vertex) == 14u * sizeof(f32));
    STD_INSIST(offsetof(cx::render::Vertex, x) == 0u);
    STD_INSIST(offsetof(cx::render::Vertex, u) == 8u);
    STD_INSIST(offsetof(cx::render::Vertex, r) == 16u);
    STD_INSIST(offsetof(cx::render::Vertex, rectX) == 32u);
    STD_INSIST(offsetof(cx::render::Vertex, radius) == 48u);
}

STD_TEST(RendererSeamKeepsGLIdentity) {
    // The seam's identity string is what a gate line reports; the host part
    // (`sdl+gl`, `win32+gl`) is added by the host, not by the backend.
    cx::gl::GlRenderer renderer;
    STD_INSIST(std::strcmp(renderer.backendName(), "gl") == 0);

    cx::render::Renderer* seam = &renderer;
    STD_INSIST(!seam->valid());
    STD_INSIST(seam->width() == 0 && seam->height() == 0);
    STD_INSIST(seam->contentScale() == 1.0f);
    // An inert renderer draws nothing instead of crashing.
    cx::DrawList list;
    list.rect(unitRect(0.0f, 0.0f), cx::rgb(255, 255, 255));
    seam->draw(list);
    STD_INSIST(seam->drawCalls() == 0u);

    seam->setContentScale(-1.0f);
    STD_INSIST(seam->contentScale() == 1.0f);
    seam->setContentScale(2.0f);
    STD_INSIST(seam->contentScale() == 2.0f);
    seam->setTextBackend(nullptr);
    STD_INSIST(seam->textBackend() != nullptr);
}
}
