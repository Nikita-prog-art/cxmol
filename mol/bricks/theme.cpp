#include <mol/bricks/theme.h>

namespace cx {
    namespace {
        // Process-wide defaults. Both are created before any brick paints: a
        // function-local static would add a guard check to every paint call.
        StubTextBackend stubBackend;
        TextBackend* activeBackend = &stubBackend;
        Theme activeTheme{};
    }

    Theme const& bricksTheme() {
        return activeTheme;
    }

    void setBricksTheme(Theme const& theme) {
        activeTheme = theme;
    }

    Color blend(Color from, Color to, f32 t) noexcept {
        const f32 clamped = t > 0.0f ? (t < 1.0f ? t : 1.0f) : 0.0f;
        const auto lerp = [clamped](u8 a, u8 b) {
            const f32 value = static_cast<f32>(a) + (static_cast<f32>(b) - static_cast<f32>(a)) * clamped;

            return static_cast<u8>(value + 0.5f);
        };

        return Color{lerp(from.r, to.r), lerp(from.g, to.g), lerp(from.b, to.b), lerp(from.a, to.a)};
    }

    TextBackend& bricksTextBackend() noexcept {
        return *activeBackend;
    }

    void setBricksTextBackend(TextBackend* backend) noexcept {
        activeBackend = backend ? backend : &stubBackend;
    }
}
