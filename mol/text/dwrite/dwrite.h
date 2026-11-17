#pragma once

#include <std/sys/types.h>

// DirectWrite availability probe (M3). The backend itself needs the committed
// font bytes (Windows has no DejaVu family and the cross .exe cannot open the
// WSL path with CreateFontFileReference), so only the capability is exposed
// until the custom font-file stream lands.
#if defined(_WIN32) && __has_include(<dwrite.h>)
#define CX_DWRITE_COMPILED_IN 1
#define CX_DWRITE_AVAILABLE 1
#else
#define CX_DWRITE_COMPILED_IN 0
#define CX_DWRITE_AVAILABLE 0
#endif

namespace cx {
#if CX_DWRITE_COMPILED_IN
    // True when the shared DirectWrite factory can be created on this machine.
    bool directWriteAvailable() noexcept;

    // Line box for `size` points: ascent/descent/lineHeight from a text layout,
    // which is how the backend will derive TextMetrics. False when the factory
    // or the layout is unavailable.
    bool directWriteLineMetrics(float size, float& ascent, float& descent, float& lineHeight) noexcept;
#else
    inline bool directWriteAvailable() noexcept {
        return false;
    }
#endif
}
