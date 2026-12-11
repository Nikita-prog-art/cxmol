#pragma once

#include <std/mem/obj_pool.h>

#include <mol/paint/draw_list.h>
#include <mol/render/renderer.h>
#include <mol/vk/offscreen.h>
#include <mol/vk/vk_api.h>

#include <std/sys/types.h>

namespace cx::vk {
#if CX_VK_COMPILED_IN
    // Vulkan implementation of the renderer seam.
    //
    // Same scene, same shader maths and same batching as `cx::gl::GlRenderer`:
    // the geometry and the R8 glyph atlas come from `cx::render::SceneBuilder`,
    // one graphics pipeline draws SDF rectangles/rounds, textured glyph quads and
    // whole-pixel fills, and per-command clips plus the damage rects become
    // scissor rects, so a partial redraw stays local.
    //
    // B11 scope: headless offscreen target only. The image is rendered into a
    // `VkImage`, copied to a host-visible buffer and read back by the caller;
    // there is no swapchain, no window and no present. The pipeline is built for
    // whichever path its target chose (docs/ARCH.md §9): a render pass on the
    // classic path, `VkPipelineRenderingCreateInfo` on the modern one, whose
    // glyph atlas is bound with push descriptors when the device has them.
    //
    // Like the GL renderer it never allocates after the first frames, never calls
    // a null entry point (`init()` fails with `reason()` instead) and is
    // deterministic for a fixed target/backend/draw list.
    class VkRenderer final: public cx::render::Renderer {
    public:
        VkRenderer() noexcept;
        // `pool` owns the backend's state, so the object lives in the arena like
        // every other cxmol object. The default form makes a pool of its own so a
        // test (or the demo app) can keep one on the stack.
        explicit VkRenderer(stl::ObjPool* pool) noexcept;

        ~VkRenderer() noexcept override;

        VkRenderer(const VkRenderer&) = delete;
        VkRenderer& operator=(const VkRenderer&) = delete;

        bool init(OffscreenTarget& target) noexcept;
        bool valid() const noexcept override;

        void resize(i32 width, i32 height) noexcept override;

        void setContentScale(f32 scale) noexcept override;
        f32 contentScale() const noexcept override;

        // Draws the list into the target and reads it back: when this returns the
        // target's pixels are the rendered frame.
        void draw(cx::DrawList const& list, cx::Rect const* damage = nullptr, u32 damageCount = 0) noexcept override;

        void setTextBackend(cx::TextBackend* backend) noexcept override;
        cx::TextBackend* textBackend() const noexcept override;

        i32 width() const noexcept override;
        i32 height() const noexcept override;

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

        // Device name the driver reports ("llvmpipe (LLVM …)", "Microsoft
        // Direct3D12 (…)"): the gate line names the renderer that actually ran,
        // never the one that was expected.
        char const* deviceName() const noexcept;

        // The path this renderer records with (the target's choice): "classic"
        // or "dynamic" in the gate line.
        route::Path path() const noexcept;

        // Why init() failed: a line a gate can print as an honest SKIP.
        char const* reason() const noexcept;

    private:
        struct Impl;
        struct OwnPool {};

        VkRenderer(OwnPool) noexcept;
        void init() noexcept;

        stl::ObjPool::Ref ownedPool_;
        stl::ObjPool* pool_ = nullptr;
        Impl* impl_;
    };
#endif
}
