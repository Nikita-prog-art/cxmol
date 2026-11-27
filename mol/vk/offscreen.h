#pragma once

#include <mol/paint/geom.h>
#include <mol/render/renderer.h>
#include <mol/vk/vk_api.h>

#include <std/sys/types.h>

namespace cx::vk {
#if CX_VK_COMPILED_IN
    // Headless Vulkan render target: one RGBA8 colour image, one render pass, one
    // framebuffer, one host-visible readback buffer, one command buffer and a
    // fence. No swapchain and no window: B11's gate only needs pixels the process
    // can read, and windowed present is separate work (docs/ARCH.md §9).
    //
    // A frame is the renderer's to record between `beginFrame()` and `endPass()`:
    // begin opens the command buffer, beginPass starts the render pass (which
    // clears the image), endPass closes it, copies the image into the readback
    // buffer, submits and waits. Afterwards `pixel(x, y)` / `pixels()` are valid,
    // top-left origin, 8-bit RGBA in the order the CPU rasterizer and the GL
    // readback use, so a comparison needs no swizzle and no flip.
    //
    // A classic render pass rather than VK_KHR_dynamic_rendering: the device WSL
    // interop exposes (dzn) is Vulkan 1.2, and a render pass is 1.0-era
    // everywhere — which keeps the gate runnable on the real GPU, not only on
    // lavapipe.
    class OffscreenTarget final: public cx::render::Surface {
    public:
        OffscreenTarget() noexcept;
        ~OffscreenTarget() noexcept override;

        OffscreenTarget(const OffscreenTarget&) = delete;
        OffscreenTarget& operator=(const OffscreenTarget&) = delete;

        // Creates the process-wide device on first use; false (and `reason()`) when
        // this host has no usable Vulkan ICD.
        bool init(i32 width, i32 height) noexcept;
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
        VkRenderPass renderPass() const noexcept;
        VkFormat colorFormat() const noexcept;
        VkExtent2D extent() const noexcept;

        // Readback pixels, valid after endPass(): width * 4 bytes per row, height
        // rows, top-left origin.
        u8 const* pixels() const noexcept;
        cx::Color pixel(i32 x, i32 y) const noexcept;

        char const* reason() const noexcept;

    private:
        struct Impl;
        Impl* impl_;
    };
#endif
}
