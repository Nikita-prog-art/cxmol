#pragma once

#include <mol/paint/geom.h>
#include <mol/text/text.h>

#include <std/sys/types.h>

namespace cx {
    class Clipboard;

    // The two built-in looks. The token names are identical (`Theme` fields);
    // only the values differ, so no CSS, no style map and no per-brick branch
    // is involved in switching. `setTheme()` installs a preset; the bricks read
    // the installed Theme on every measure/paint.
    enum class ThemeKind : u8 {
        Light,
        Dark,
    };

    // ---- design tokens ------------------------------------------------------
    //
    // The M1 brick set has exactly one look: a flat dark page with a raised
    // surface, a blue accent and muted secondary text. Every design decision is
    // a typed value in this struct; there are no CSS-like string maps and no
    // per-instance color strings. A component resolves its token through its
    // attached view (`theme()`/`textBackend()`), never a per-instance style.
    //
    // A ViewRoot owns a BricksContext in its arena; changing it does not
    // invalidate anything by itself, so a caller that changes it while a tree is
    // visible invalidates that tree (or redraws on the next scheduled frame).
    // The process-wide functions below are the compatibility default for
    // unattached views and tests.
    struct Theme {
        Color pageBackground = rgb(18, 20, 26);
        Color surface = rgb(32, 36, 46);
        Color text = rgb(235, 240, 255);
        Color muted = rgb(128, 136, 152);
        Color accent = rgb(64, 110, 210);
        Color focusRing = rgb(120, 170, 255);
        // Links in read-only content (Markdown/rich text).
        Color link = rgb(120, 170, 255);
        // Hairline rules and quote bars.
        Color divider = rgba(255, 255, 255, 24);

        // Translucent highlight behind a selected String range. Alpha is part of
        // the token: the rasterizer and the GL renderer blend it, so the text
        // stays readable and no second draw command kind is needed.
        Color selection = rgba(120, 170, 255, 64);

        // Corner radius of a button, a string field, a scroll indicator and a
        // row highlight.
        f32 radius = 6.0f;

        // Default inner padding of a Page and of a surface brick.
        f32 padding = 16.0f;

        // Default gap between the children of a Page or a Row.
        f32 gap = 8.0f;

        // Inner padding of a Button/String: horizontal and vertical.
        f32 insetX = 12.0f;
        f32 insetY = 8.0f;

        // Width of the focus ring drawn outside a focused surface.
        f32 focusRingWidth = 2.0f;

        // Width of the scroll indicator bar and the minimum of its length.
        f32 indicatorWidth = 4.0f;
        f32 indicatorMinLength = 24.0f;

        // Nominal em size handed to the text backend. The deterministic stub
        // ignores it; a real backend uses it.
        TextStyle textStyle = defaultTextStyle();
    };

    // The two presets. Both keep every typed token name of `Theme`; the dark
    // preset is the M1 look (flat dark page) and is what the process starts
    // with, the light preset is the same layout on a light page. They only
    // differ in colors, so switching one for the other never changes geometry.
    Theme lightTheme();
    Theme darkTheme();

    // Per-root presentation context. A ViewRoot may own one (created in its
    // arena on first use); views attached to it resolve theme, text backend
    // and clipboard through the root. Unattached views and legacy callers fall
    // back to the process-wide default context below.
    struct BricksContext {
        Theme theme = Theme{};
        ThemeKind kind = ThemeKind::Dark;
        TextBackend* textBackend = nullptr;
        Clipboard* clipboard = nullptr;
    };

    // The process-wide default theme. Kept as a compatibility fallback for
    // unattached views and tests; an app should configure its ViewRoot context
    // instead so each arena owns its presentation state.
    Theme const& bricksTheme();

    // Replaces the process-wide theme with custom values. Values are plain
    // data, so this is a struct copy; the preset kind reported by themeKind()
    // is left unchanged (a custom theme is neither preset).
    void setBricksTheme(Theme const& theme);

    // Installs `lightTheme()` or `darkTheme()` as the process-wide theme and
    // records the kind for themeKind(). Does not invalidate any tree: a caller
    // that changes the theme while a tree is visible calls invalidate() (or
    // waits for the next scheduled frame).
    void setTheme(ThemeKind kind);

    // The preset installed by the last setTheme() call, or Dark before the
    // first one (the bricks' M1 default look).
    ThemeKind themeKind() noexcept;

    // Linear color blend used for hover/pressed/disabled tones. `t` is clamped
    // to [0, 1] and the blend is integer-rounded, so the result is identical on
    // every host and never depends on the locale or a floating-point mode.
    Color blend(Color from, Color to, f32 t) noexcept;

    // The text backend every brick paints through. Defaults to a process-wide
    // StubTextBackend, so bricks work with no font and no SDL dependency.
    TextBackend& bricksTextBackend() noexcept;

    // Installs the backend used by every brick. `nullptr` restores the
    // process-wide stub. The backend must outlive every paint that uses it.
    void setBricksTextBackend(TextBackend* backend) noexcept;
}
