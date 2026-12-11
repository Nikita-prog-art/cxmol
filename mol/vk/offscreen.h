#pragma once

#include <std/mem/obj_pool.h>

#include <mol/paint/geom.h>
#include <mol/render/renderer.h>
#include <mol/vk/vk_api.h>

#include <std/sys/types.h>

namespace cx::vk {
#if CX_VK_COMPILED_IN
    // Headless Vulkan render target: one RGBA8 colour image, one host-visible
    // readback buffer, one command buffer and a fence, plus — on the classic
    // path only — one render pass and one framebuffer (the modern path records
    // dynamic rendering into the image view instead). No swapchain and no
    // window: B11's gate only needs pixels the process can read, and windowed
    // present is separate work (docs/ARCH.md §9).
    //
    // A frame is the renderer's to record between `beginFrame()` and `endPass()`:
    // begin opens the command buffer, beginPass starts the render pass (which
    // clears the image), endPass closes it, copies the image into the readback
    // buffer, submits and waits. Afterwards `pixel(x, y)` / `pixels()` are valid,
    // top-left origin, 8-bit RGBA in the order the CPU rasterizer and the GL
    // readback use, so a comparison needs no swizzle and no flip.
    //
    // Two paths (docs/ARCH.md §9): the classic render pass + framebuffer, which
    // is 1.0-era and therefore what the Vulkan 1.2 device behind WSL interop
    // (dzn) runs, and dynamic rendering with explicit synchronization2
    // transitions, which every 1.3+/KHR device runs. The path is chosen from the
    // device capabilities and can be forced with `CX_VK_PATH` for the gate; both
    // must read back byte-identical pixels.
    class OffscreenTarget final: public cx::render::Surface {
    public:
        OffscreenTarget() noexcept;
        // `pool` owns the backend's state, so the object lives in the arena like
        // every other cxmol object. The default form makes a pool of its own so a
        // test (or the demo app) can keep one on the stack.
        explicit OffscreenTarget(stl::ObjPool* pool) noexcept;

        ~OffscreenTarget() noexcept override;

        OffscreenTarget(const OffscreenTarget&) = delete;
        OffscreenTarget& operator=(const OffscreenTarget&) = delete;

        // Creates the process-wide device on first use; false (and `reason()`) when
        // this host has no usable Vulkan ICD. The two-argument form picks the path
        // from `CX_VK_PATH` (unset = auto), the three-argument one is what the
        // tests and the gate use to force a comparison of the two paths.
        bool init(i32 width, i32 height) noexcept;
        bool init(i32 width, i32 height, route::Request request) noexcept;
        bool valid() const noexcept;
        void resize(i32 width, i32 height) noexcept;

        i32 width() const noexcept override;
        i32 height() const noexcept override;

        // Offscreen pixels are always ours: the seam's `begin()` cannot fail here
        // once init() succeeded.
        bool begin() noexcept override;
        // Nothing to present: the caller reads the target. Kept because the seam
        // and the windowed hosts share the call.
        void present(cx::Rect damage) noexcept override;
        void swap() noexcept override;

        // Clear colour of the render pass's first load operation. The GL path
        // clears the FBO before `draw()`; the render pass has to do it inside the
        // frame, so it is a property of the target instead of a call.
        void setClearColor(cx::Color color) noexcept;
        cx::Color clearColor() const noexcept;

        // Frame recording, driven by `VkRenderer::draw()`.
        VkCommandBuffer beginFrame() noexcept;
        void beginPass() noexcept;
        void endPass() noexcept;

        VkImage image() const noexcept;
        VkImageView view() const noexcept;
        // The classic path's render pass; VK_NULL_HANDLE on the modern one,
        // which has no render pass and no framebuffer.
        VkRenderPass renderPass() const noexcept;
        route::Path path() const noexcept;
        VkFormat colorFormat() const noexcept;
        VkExtent2D extent() const noexcept;

        // Readback pixels, valid after endPass(): width * 4 bytes per row, height
        // rows, top-left origin.
        u8 const* pixels() const noexcept;
        cx::Color pixel(i32 x, i32 y) const noexcept;

        char const* reason() const noexcept;

    private:
        struct Impl;
        struct OwnPool {};

        OffscreenTarget(OwnPool) noexcept;
        void init() noexcept;

        stl::ObjPool::Ref ownedPool_;
        stl::ObjPool* pool_ = nullptr;
        Impl* impl_;
    };
#endif
}
