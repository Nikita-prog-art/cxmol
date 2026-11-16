#pragma once

#include <mol/paint/geom.h>
#include <mol/text/text.h>

#include <std/sys/types.h>

namespace cx {
    // ---- design tokens ------------------------------------------------------
    //
    // The M1 brick set has exactly one look: a flat dark page with a raised
    // surface, a blue accent and muted secondary text. Every design decision is
    // a typed value in this struct; there are no CSS-like string maps and no
    // per-instance color strings. A component always asks
    // `bricksTheme()`/`bricksTextBackend()`, never a per-instance style.
    //
    // The process-wide theme is a single value so tests and apps can restyle the
    // whole set in one place; mutating it does not invalidate anything by
    // itself, so a caller that changes it while a tree is visible invalidates
    // that tree (or redraws on the next scheduled frame).
    struct Theme {
        Color pageBackground = rgb(18, 20, 26);
        Color surface = rgb(32, 36, 46);
        Color text = rgb(235, 240, 255);
        Color muted = rgb(128, 136, 152);
        Color accent = rgb(64, 110, 210);
        Color focusRing = rgb(120, 170, 255);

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

    // The one process-wide theme. Never null, never reallocated.
    Theme const& bricksTheme();

    // Replaces the process-wide theme. Values are plain data, so this is a
    // struct copy.
    void setBricksTheme(Theme const& theme);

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
