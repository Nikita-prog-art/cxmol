#pragma once

#include <mol/paint/draw_list.h>
#include <mol/paint/geom.h>
#include <mol/text/text.h>

#include <std/sys/types.h>

// Explicit renderer seam: the frame contract every GPU backend has to satisfy,
// and the surface a host lends it.
//
// Until now "a renderer" was a convention shared by `cx::gl::GlRenderer` and the
// hosts that drive it. These two interfaces make it a type: anything that turns
// a `DrawList` into pixels through a `Surface` is a `Renderer`, so the frame
// loop, the damage/scissor contract and the pixel gates can be written once
// (`mol/vk` is the second implementation).
//
// Not in the seam, on purpose:
//  - `init()`: creation is backend-specific. A GL renderer needs a current
//    context and a `getProcAddress` (`cx::gl::GlSurface`), a Vulkan renderer a
//    device and a colour target (`cx::vk::OffscreenTarget`). Each keeps its own
//    `init(ConcreteSurface&)`, and `Renderer` takes over from the first frame.
//  - atlas diagnostics that only exist because a backend has a CPU-side cache
//    are part of `Renderer` only when both backends can answer them; the two
//    that cannot (a GL texture pool) stay on the concrete class.
namespace cx::render {
    // What a host lends the renderer: the target pixels land in.
    //
    // A surface is either offscreen (a framebuffer object, a `VkImage` read back
    // by the host) or a window (the platform's swap chain). Presenting is the
    // surface's job, never the renderer's: it is what makes a damage rect a
    // promise to the compositor instead of a hint.
    class Surface {
    public:
        Surface() noexcept = default;
        Surface(const Surface&) = delete;
        Surface& operator=(const Surface&) = delete;
        virtual ~Surface() noexcept = default;

        // Makes the target drawable from this thread. Offscreen targets whose
        // pixels are always owned by the process answer true.
        virtual bool begin() = 0;

        virtual i32 width() const = 0;
        virtual i32 height() const = 0;

        // Presents the given region (top-left window coordinates, physical
        // pixels). Offscreen surfaces do nothing: the caller reads the target.
        virtual void present(cx::Rect damage) = 0;

        // Windowed surfaces swap buffers after `present`; offscreen ones are
        // no-ops.
        virtual void swap() = 0;
    };

    // The frame half of a renderer. Every coordinate the caller passes is in
    // top-left window pixels of the surface; `contentScale` maps them onto the
    // surface's physical pixels, so a HiDPI window keeps its logical scene and
    // rasterizes at the display density.
    class Renderer {
    public:
        Renderer() noexcept = default;
        Renderer(const Renderer&) = delete;
        Renderer& operator=(const Renderer&) = delete;
        virtual ~Renderer() noexcept = default;

        // True once the backend objects exist and a surface is bound. An inert
        // renderer draws nothing instead of crashing.
        virtual bool valid() const noexcept = 0;

        virtual void resize(i32 width, i32 height) noexcept = 0;

        // Content scale between the draw list's logical coordinates and the
        // surface's physical pixels. Invalid/negative values reset to 1.
        virtual void setContentScale(f32 scale) noexcept = 0;
        virtual f32 contentScale() const noexcept = 0;

        // Draws the list into the surface. `damage` null/0 means the whole
        // surface; a damage list restricts every draw group to those rects.
        virtual void draw(cx::DrawList const& list, cx::Rect const* damage = nullptr, u32 damageCount = 0) noexcept = 0;

        virtual void setTextBackend(cx::TextBackend* backend) noexcept = 0;
        virtual cx::TextBackend* textBackend() const noexcept = 0;

        virtual i32 width() const noexcept = 0;
        virtual i32 height() const noexcept = 0;

        // Diagnostics shared by every backend: one batch per clip group and per
        // damage rect is what makes a partial redraw local.
        virtual u32 drawCalls() const noexcept = 0;
        virtual u32 vertexCount() const noexcept = 0;
        virtual u32 vertexCapacity() const noexcept = 0;
        virtual u32 atlasGlyphs() const noexcept = 0;
        virtual u32 atlasSize() const noexcept = 0;
        virtual i32 atlasGlyphWidth(u32 codepoint) const noexcept = 0;
        virtual i32 atlasGlyphHeight(u32 codepoint) const noexcept = 0;

        // B13: a shaper's mask is keyed by its glyph id, so the code-point
        // accessors above answer 0 for it. Both backends share the builder and
        // can answer these; the GL texture pool still cannot, and stays on the
        // concrete class.
        virtual i32 atlasShapedGlyphWidth(u32 glyphId) const noexcept = 0;
        virtual i32 atlasShapedGlyphHeight(u32 glyphId) const noexcept = 0;

        // Renderer identity for logs and gate lines: `gl`, `vk`. The host part
        // (`sdl+gl`, `win32+gl`) belongs to the host, not to the backend.
        virtual char const* backendName() const noexcept = 0;
    };
}
