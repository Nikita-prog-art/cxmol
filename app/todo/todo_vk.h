#pragma once

#include <mol/paint/canvas.h>
#include <mol/paint/draw_list.h>
#include <mol/paint/geom.h>
#include <mol/vk/vk_api.h>

#include <std/sys/types.h>

#include <mol/vk/offscreen.h>
#include <mol/vk/renderer.h>

// The Vulkan side of the todo slice: an offscreen target the `--compare --vk`
// check renders the same scene into, and the pixels it reads back.
//
// Same shape as todo_gl::GlTarget on purpose — `init`, `clear`, `draw`,
// `finish`, `read`, `pixel` — so the comparison body does not have to know which
// backend it drives. A build without the Vulkan headers keeps `compiledIn()`
// false and links nothing Vulkan.
#define CX_TODO_VK CX_VK_COMPILED_IN

namespace todo_vk {
    inline bool compiledIn() noexcept {
        return CX_TODO_VK != 0;
    }

    inline char const* rendererName() noexcept {
        return "vk";
    }

#if CX_TODO_VK
    struct VkTarget {
        cx::vk::OffscreenTarget target;
        cx::vk::VkRenderer renderer;
        i32 width = 0;
        i32 height = 0;

        bool init(i32 w, i32 h) noexcept {
            width = w;
            height = h;
            if (!target.init(w, h)) {
                return false;
            }

            return renderer.init(target);
        }

        void clear(cx::Color color) noexcept {
            // Vulkan clears inside the render pass, so the clear colour is a
            // property of the target; the GL target has an explicit `Clear`.
            target.setClearColor(color);
        }

        void draw(cx::DrawList const& list) noexcept {
            renderer.draw(list);
        }

        // The readback is part of `draw()`: by the time it returns the pixels are
        // in host memory and the fence has been waited on.
        void finish() noexcept {}

        bool read() noexcept {
            return target.pixels() != nullptr;
        }

        // Top-left window coordinates, no flip: the Vulkan image and the readback
        // buffer are both top-down.
        cx::Color pixel(i32 x, i32 y) const noexcept {
            return target.pixel(x, y);
        }

        // Renderer identity for the comparison line: no host part, this target is
        // offscreen only.
        char const* rendererName() const noexcept {
            return todo_vk::rendererName();
        }

        // Backend report for the shared comparison line: the ICD's device name.
        char const* versionString() const noexcept {
            return renderer.deviceName();
        }

        char const* deviceName() const noexcept {
            return renderer.deviceName();
        }

        // Why init() failed: the honest SKIP line of the gate.
        char const* reason() const noexcept {
            return target.reason()[0] != '\0' ? target.reason() : renderer.reason();
        }
    };
#endif
}
