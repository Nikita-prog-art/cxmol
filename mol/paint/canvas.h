#pragma once

#include <std/sys/types.h>

namespace cx {
    // RGBA8 render target, non-premultiplied. A Canvas is a view: the owner
    // allocates the pixels and keeps them alive; this struct never allocates.
    struct Canvas {
        i32 width;
        i32 height;
        i32 stride; // bytes per row, >= width * 4
        u8* pixels; // RGBA8, non-premultiplied

        // True when the canvas cannot be drawn into: a zero/negative extent, a
        // row shorter than the pixels in it, or no storage at all.
        constexpr bool empty() const noexcept {
            return width <= 0 || height <= 0 || stride < width * 4 || pixels == nullptr;
        }

        // First byte of row y. The caller keeps y in [0, height).
        constexpr u8* row(i32 y) noexcept {
            return pixels + static_cast<size_t>(y) * static_cast<size_t>(stride);
        }

        constexpr const u8* row(i32 y) const noexcept {
            return pixels + static_cast<size_t>(y) * static_cast<size_t>(stride);
        }
    };
}
