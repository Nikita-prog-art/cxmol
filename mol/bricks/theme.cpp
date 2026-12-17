#include <mol/bricks/theme.h>

namespace cx {
    namespace {
        // Process-wide defaults. Both are created before any brick paints: a
        // function-local static would add a guard check to every paint call.
        StubTextBackend stubBackend;
        TextBackend* activeBackend = &stubBackend;
        ThemeKind activeKind = ThemeKind::Dark;
        Theme activeTheme = darkTheme();
    }

    Theme lightTheme() {
        Theme theme;

        theme.pageBackground = rgb(245, 246, 250);
        theme.surface = rgb(255, 255, 255);
        theme.text = rgb(24, 28, 36);
        theme.muted = rgb(110, 118, 132);
        theme.accent = rgb(48, 96, 200);
        theme.focusRing = rgb(40, 90, 220);
        theme.link = rgb(36, 84, 196);
        theme.divider = rgba(0, 0, 0, 30);
        theme.selection = rgba(48, 96, 200, 64);

        return theme;
    }

    Theme darkTheme() {
        Theme theme;

        theme.pageBackground = rgb(18, 20, 26);
        theme.surface = rgb(32, 36, 46);
        theme.text = rgb(235, 240, 255);
        theme.muted = rgb(128, 136, 152);
        theme.accent = rgb(64, 110, 210);
        theme.focusRing = rgb(120, 170, 255);
        theme.link = rgb(120, 170, 255);
        theme.divider = rgba(255, 255, 255, 24);
        theme.selection = rgba(120, 170, 255, 64);

        return theme;
    }

    void setTheme(ThemeKind kind) {
        activeKind = kind;
        activeTheme = kind == ThemeKind::Light ? lightTheme() : darkTheme();
    }

    ThemeKind themeKind() noexcept {
        return activeKind;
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
