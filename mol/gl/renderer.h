#pragma once

#include <std/mem/obj_pool.h>

#include <mol/gl/surface.h>
#include <mol/paint/draw_list.h>
#include <mol/render/renderer.h>
#include <mol/render/scene.h>
#include <mol/text/text.h>

#include <std/sys/types.h>

namespace cx::gl {
    // Kept for callers of the pre-seam header; the definition lives with the
    // shared scene builder (mol/render/scene.h).
    inline bool scalesWithStyleSize(cx::TextBackend const& backend, f32 scale) noexcept {
        return cx::render::scalesWithStyleSize(backend, scale);
    }

    // One-shader GPU renderer for the DrawList display list.
    //
    // Rectangles and rounded rectangles are drawn with a signed-distance field
    // (one pixel of antialiasing, matching the CPU rasterizer's intent), text is
    // drawn from an R8 glyph atlas fed by the current TextBackend, and the
    // whole list is batched into one interleaved vertex buffer. Per-command
    // clips become scissor groups, damage rects further restrict the scissor, so
    // a partial redraw never touches the pixels outside the damage.
    //
    // The geometry and the atlas are built by `cx::render::SceneBuilder`
    // (the backend-neutral half shared with `cx::vk::VkRenderer`); this class
    // owns the GL objects and is the seam's OpenGL implementation.
    //
    // The glyph atlas is keyed by (text backend, style size x content scale,
    // shaped glyph id) — by code point when the backend stamps no id (the stub
    // and sdl_ttf). Keying on the shaped id is what paints joined Arabic forms,
    // ligatures and RTL runs with the same ink as the CPU, because the mask and
    // the quad both come from the shaped run (`glyph.x` and the advance). After
    // a DPI change a glyph is re-rasterized at the new physical size instead of
    // magnifying the old mask, which is what keeps GL text as sharp as the CPU
    // path at 125 % and above. A backend whose TextStyle metrics do not grow
    // with the style size (the deterministic stub, which is documented to ignore
    // `TextStyle::size`) keeps its logical mask and is magnified by the
    // viewport, because re-shaping it at a larger size would not produce a
    // larger glyph — only shrink the glyph relative to the logical line box.
    //
    // The renderer never allocates after the first frames (buffers and the atlas
    // grow to their high-water mark), never calls the GL API through a null
    // pointer (init() fails instead), and is deterministic for a fixed
    // surface/backend/draw list.
    class GlRenderer final: public cx::render::Renderer {
    public:
        GlRenderer() noexcept;
        // `pool` owns the backend's state, so the object lives in the arena like
        // every other cxmol object. The default form makes a pool of its own so a
        // test (or the demo app) can keep one on the stack.
        explicit GlRenderer(stl::ObjPool* pool) noexcept;

        ~GlRenderer() noexcept override;

        GlRenderer(const GlRenderer&) = delete;
        GlRenderer& operator=(const GlRenderer&) = delete;

        bool init(GlSurface& surface) noexcept;
        bool valid() const noexcept override;

        void resize(i32 width, i32 height) noexcept override;

        // Content scale between the draw list's logical coordinates and the
        // surface's physical pixels. A windowed HiDPI surface (Win32: client
        // pixels = logical size * dpiScale) keeps its logical coordinate space
        // and lets the viewport/scissor cover the physical extent, so the scene
        // is laid out in points and rasterized at the display's real density.
        // Default 1.0 (offscreen FBOs). Changing the scale invalidates the
        // cached glyph size, so the next frame re-rasterizes the atlas at the
        // new density (see above).
        void setContentScale(f32 scale) noexcept override;
        f32 contentScale() const noexcept override;

        // Draws the list into the surface's framebuffer. `damage` null/0 means
        // the whole surface. Coordinates are top-left window pixels.
        void draw(cx::DrawList const& list, cx::Rect const* damage = nullptr, u32 damageCount = 0) noexcept override;

        void setTextBackend(cx::TextBackend* backend) noexcept override;
        cx::TextBackend* textBackend() const noexcept override;

        i32 width() const noexcept override;
        i32 height() const noexcept override;

        // Diagnostics for tests. `atlasGlyphs` is the number of live cache
        // entries (uploads); `atlasSize` the atlas dimension; the two
        // `atlasGlyph*` accessors the physical pixel extent of the mask cached
        // for `codepoint` at the current text backend and content scale (0 when
        // that codepoint is not cached — a shaped glyph lives under its glyph
        // id instead). `atlasShapedGlyph*` answer the same question for a
        // shaped glyph id.
        u32 drawCalls() const noexcept override;
        u32 vertexCount() const noexcept override;
        u32 vertexCapacity() const noexcept override;
        u32 atlasGlyphs() const noexcept override;
        u32 atlasSize() const noexcept override;
        i32 atlasGlyphWidth(u32 codepoint) const noexcept override;
        i32 atlasGlyphHeight(u32 codepoint) const noexcept override;
        i32 atlasShapedGlyphWidth(u32 glyphId) const noexcept override;
        i32 atlasShapedGlyphHeight(u32 glyphId) const noexcept override;

        char const* backendName() const noexcept override;

    private:
        struct Impl;
        struct OwnPool {};

        GlRenderer(OwnPool) noexcept;
        void init() noexcept;

        stl::ObjPool::Ref ownedPool_;
        stl::ObjPool* pool_ = nullptr;
        Impl* impl_;
    };
}
