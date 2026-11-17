#pragma once

#include <mol/gl/surface.h>
#include <mol/paint/draw_list.h>
#include <mol/text/text.h>

#include <std/sys/types.h>

namespace cx::gl {
    // One-shader GPU renderer for the DrawList display list.
    //
    // Rectangles and rounded rectangles are drawn with a signed-distance field
    // (one pixel of antialiasing, matching the CPU rasterizer's intent), text is
    // drawn from an R8 glyph atlas fed by the current TextBackend, and the
    // whole list is batched into one interleaved vertex buffer. Per-command
    // clips become scissor groups, damage rects further restrict the scissor, so
    // a partial redraw never touches the pixels outside the damage.
    //
    // The renderer never allocates after the first frames (buffers and the atlas
    // grow to their high-water mark), never calls the GL API through a null
    // pointer (init() fails instead), and is deterministic for a fixed
    // surface/backend/draw list.
    class GlRenderer {
    public:
        GlRenderer() noexcept;
        ~GlRenderer() noexcept;

        GlRenderer(const GlRenderer&) = delete;
        GlRenderer& operator=(const GlRenderer&) = delete;

        bool init(GlSurface& surface) noexcept;
        bool valid() const noexcept;

        void resize(i32 width, i32 height) noexcept;

        // Content scale between the draw list's logical coordinates and the
        // surface's physical pixels. A windowed HiDPI surface (Win32: client
        // pixels = logical size * dpiScale) keeps its logical coordinate space
        // and lets the viewport/scissor cover the physical extent, so the scene
        // is laid out in points and rasterized at the display's real density.
        // Default 1.0 (offscreen FBOs). Invalid/negative values reset to 1.
        void setContentScale(f32 scale) noexcept;
        f32 contentScale() const noexcept;

        // Draws the list into the surface's framebuffer. `damage` null/0 means
        // the whole surface. Coordinates are top-left window pixels.
        void draw(cx::DrawList const& list, cx::Rect const* damage = nullptr, u32 damageCount = 0) noexcept;

        void setTextBackend(cx::TextBackend* backend) noexcept;
        cx::TextBackend* textBackend() const noexcept;

        i32 width() const noexcept;
        i32 height() const noexcept;

        // Diagnostics for tests.
        u32 drawCalls() const noexcept;
        u32 vertexCount() const noexcept;
        u32 vertexCapacity() const noexcept;
        u32 atlasGlyphs() const noexcept;
        u32 atlasSize() const noexcept;

    private:
        struct Impl;
        Impl* impl_;
    };
}
