#include <mol/vk/vk_model.h>

#include <cmath>

namespace cx::vk::model {
    namespace {
        u8 quantize(f32 value) noexcept {
            if (!(value > 0.0f)) {
                return 0;
            }
            if (value >= 1.0f) {
                return 255;
            }
            const f32 scaled = value * 255.0f + 0.5f;

            return static_cast<u8>(scaled);
        }
    }

    u8 encode(f32 value) noexcept {
        return quantize(value);
    }

    u8 blend(u8 destination, u8 source, u8 alpha) noexcept {
        // out = src * a + dst * (1 - a), on the stored bytes. Derived from the
        // integer form so the result is identical on every host: no float rounding
        // in the middle of a pixel comparison.
        const u32 a = alpha;
        const u32 inverse = 255u - a;
        const u32 value = static_cast<u32>(source) * a + static_cast<u32>(destination) * inverse;

        return static_cast<u8>((value + 127u) / 255u);
    }

    f32 roundedRectCoverage(Rect rect, f32 radius, f32 x, f32 y) noexcept {
        const f32 halfWidth = rect.w * 0.5f;
        const f32 halfHeight = rect.h * 0.5f;
        const f32 clamped = radius > 0.0f ? radius : 0.0f;
        const f32 px = x - (rect.x + halfWidth);
        const f32 py = y - (rect.y + halfHeight);
        const f32 qx = std::fabs(px) - (halfWidth - clamped);
        const f32 qy = std::fabs(py) - (halfHeight - clamped);
        const f32 outside = std::sqrt((qx > 0.0f ? qx * qx : 0.0f) + (qy > 0.0f ? qy * qy : 0.0f));
        const f32 inside = std::fmax(qx, qy) < 0.0f ? std::fmax(qx, qy) : 0.0f;
        const f32 distanceToEdge = outside + inside - clamped;
        const f32 coverage = 0.5f - distanceToEdge;

        return coverage < 0.0f ? 0.0f : (coverage > 1.0f ? 1.0f : coverage);
    }

    u8 textAlpha(u8 colorAlpha, u8 coverage) noexcept {
        return static_cast<u8>((static_cast<u32>(colorAlpha) * static_cast<u32>(coverage) + 127u) / 255u);
    }
}
