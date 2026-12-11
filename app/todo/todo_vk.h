#pragma once

#include <mol/paint/canvas.h>
#include <mol/paint/draw_list.h>
#include <mol/paint/geom.h>
#include <mol/vk/vk_api.h>

#include <std/sys/types.h>

#include <cstdio>
#include <cstring>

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
            return init(w, h, cx::vk::route::Request::Auto);
        }

        // The forced variant is what `--vk-identity` drives: the same scene down
        // the classic and the modern recorder of one process-wide device.
        bool init(i32 w, i32 h, cx::vk::route::Request request) noexcept {
            width = w;
            height = h;
            if (!target.init(w, h, request)) {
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

        // What this target adds to the shared comparison line: which Vulkan
        // path actually ran, the device's API version, and the features that
        // path uses. Appended after the existing fields on purpose, so every
        // parser in dev/accept.sh keeps working.
        char const* extraSummary() noexcept {
            char version[16];
            char features[64];

            cx::vk::apiVersionText(version, sizeof(version));
            cx::vk::featureText(renderer.path(), features, sizeof(features));
            std::snprintf(
                extra,
                sizeof(extra),
                " vk_path=%s vk_api=%s vk_features=%s",
                cx::vk::route::pathName(renderer.path()),
                version,
                features
            );

            return extra;
        }

        char extra[192] = {};

        // Raw RGBA of the readback, for a shell gate that byte-compares the two
        // paths without decoding a BMP: the bytes are the claim.
        bool writePixels(stl::StringView path) noexcept {
            char fileName[512];
            if (target.pixels() == nullptr || path.length() + 1u >= sizeof(fileName)) {
                return false;
            }
            std::memcpy(fileName, path.data(), path.length());
            fileName[path.length()] = '\0';

            FILE* file = std::fopen(fileName, "wb");
            if (file == nullptr) {
                return false;
            }
            const size_t bytes = static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
            const bool written = std::fwrite(target.pixels(), 1, bytes, file) == bytes;

            return std::fclose(file) == 0 && written;
        }
    };
#endif
}
