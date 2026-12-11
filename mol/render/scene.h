#pragma once

#include <std/mem/obj_pool.h>

#include <mol/paint/draw_list.h>
#include <mol/text/text.h>

#include <std/lib/buffer.h>
#include <std/lib/vector.h>
#include <std/sys/types.h>

// Backend-neutral half of the GPU renderers: the batched vertex/index geometry
// a `DrawList` compiles to, and the R8 glyph atlas that feeds it.
//
// Both `cx::gl::GlRenderer` and `cx::vk::VkRenderer` push the same triangles with
// the same shader maths, so the translation from display list to batch lives in
// one place instead of two copies that drift apart. What stays backend-specific
// is only the texture write: a backend implements `GlyphSink` and the builder
// hands it the finished mask at the atlas slot it packed it into.
//
// Contract (identical for every backend):
//  - one shader, five vertex attributes, three modes: 0 = SDF rounded rect,
//    1 = textured text, 2 = plain fill (whole-pixel rectangles skip the SDF);
//  - one batch per clip group; the clip and the damage rects become scissor
//    rects at draw time, so a partial redraw never touches other pixels;
//  - the atlas is keyed by (text backend epoch, style size x content scale,
//    shaped glyph id | code point) and is never reallocated: it grows to its
//    high-water mark. The kind tag keeps a joined/ligated mask (keyed by the
//    shaper's face-relative glyph id, B13) from ever answering an isolated
//    form's code point that happens to share the number;
//  - the same list built twice produces byte-identical vertices/indices.
namespace cx::render {
    // True when `backend` reports a different line box for `defaultTextStyle()`
    // at `scale` than at 1.0 — i.e. its masks and metrics follow
    // TextStyle::size, so a display density can be honoured by re-rasterizing
    // instead of magnifying the logical mask. Unit scale measures the same style
    // twice and answers false; callers that special-case it (the comparison at
    // 1.0) do not need to ask.
    bool scalesWithStyleSize(cx::TextBackend const& backend, f32 scale) noexcept;

    // One vertex of the shared layout. `sizeof(Vertex)` is the stride both
    // backends declare; the attribute offsets are the member offsets.
    struct Vertex {
        f32 x;
        f32 y;
        f32 u;
        f32 v;
        f32 r;
        f32 g;
        f32 b;
        f32 a;
        f32 rectX;
        f32 rectY;
        f32 rectW;
        f32 rectH;
        f32 radius;
        f32 mode;
    };

    // One batch: an index range that shares a clip state.
    struct Group {
        cx::Rect clip;
        bool clipped = false;
        u32 firstIndex = 0;
        u32 indexCount = 0;
    };

    // Where the builder puts finished glyph masks. Coordinates are atlas texels,
    // `mask` is `width * height` bytes with `width` as the stride.
    class GlyphSink {
    public:
        GlyphSink() noexcept = default;
        GlyphSink(const GlyphSink&) = delete;
        GlyphSink& operator=(const GlyphSink&) = delete;
        virtual ~GlyphSink() noexcept;

        virtual void uploadGlyph(u32 x, u32 y, i32 width, i32 height, u8 const* mask) noexcept = 0;

        // The atlas ran out of room and its CPU-side cache was dropped: the
        // backend may reclaim the texture. Not called on a plain back-end reset.
        virtual void clearAtlas() noexcept = 0;
    };

    // Compiles a DrawList into batches. Owns the buffers, so a steady-state
    // frame reuses their capacity and allocates nothing.
    class SceneBuilder {
    public:
        // `sink` may be null: masks are then packed (and counted) but not
        // handed anywhere, which is what the GPU-free tests exercise.
        explicit SceneBuilder(GlyphSink* sink = nullptr) noexcept;
        // `pool` owns the backend's state, so the object lives in the arena like
        // every other cxmol object. The default form makes a pool of its own so a
        // test (or the demo app) can keep one on the stack.
        explicit SceneBuilder(stl::ObjPool* pool) noexcept;
        SceneBuilder(stl::ObjPool* pool, GlyphSink* sink) noexcept;

        ~SceneBuilder() noexcept;

        SceneBuilder(const SceneBuilder&) = delete;
        SceneBuilder& operator=(const SceneBuilder&) = delete;

        void setGlyphSink(GlyphSink* sink) noexcept;

        // A different backend means different font bytes: bumps the cache key's
        // backend component and reclaims the old masks.
        void setTextBackend(cx::TextBackend* backend) noexcept;
        cx::TextBackend* textBackend() const noexcept;

        // Changing the scale invalidates the cached em scale and the atlas key,
        // so the next frame rasterizes fresh masks at the new density.
        void setContentScale(f32 scale) noexcept;
        f32 contentScale() const noexcept;

        // Rebuilds the geometry from `list`. Keeps capacity.
        void build(cx::DrawList const& list) noexcept;

        stl::Vector<Vertex> const& vertices() const noexcept;
        stl::Vector<u32> const& indices() const noexcept;
        stl::Vector<Group> const& groups() const noexcept;

        // Atlas diagnostics: live cache entries (uploads), atlas dimension and
        // the physical pixel extent cached for `codepoint` at the current text
        // backend and content scale (0 when that code point is not cached — a
        // shaped glyph lives under its glyph id instead).
        u32 atlasGlyphs() const noexcept;
        u32 atlasSize() const noexcept;
        i32 atlasGlyphWidth(u32 codepoint) const noexcept;
        i32 atlasGlyphHeight(u32 codepoint) const noexcept;

        // The same diagnostics for a shaped glyph id (B13): a shaper's mask is
        // keyed by the id, not by the code point that produced it.
        i32 atlasShapedGlyphWidth(u32 glyphId) const noexcept;
        i32 atlasShapedGlyphHeight(u32 glyphId) const noexcept;

    private:
        struct Impl;
        struct OwnPool {};

        SceneBuilder(OwnPool, GlyphSink* sink) noexcept;
        void init(GlyphSink* sink) noexcept;

        stl::ObjPool::Ref ownedPool_;
        stl::ObjPool* pool_ = nullptr;
        Impl* impl_;
    };
}
