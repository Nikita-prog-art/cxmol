#pragma once

#include <std/sys/types.h>

namespace cx {
    // stdwin's std/sys/types.h has integer aliases only; the geometry API names
    // its scalar f32.
    using f32 = float;

    // Screen space: x grows right, y grows down, the origin is the top-left
    // corner. Widths and heights of non-empty rectangles are positive.
    struct Size {
        f32 w;
        f32 h;
    };

    struct Point {
        f32 x;
        f32 y;
    };

    struct Rect {
        f32 x;
        f32 y;
        f32 w;
        f32 h;

        constexpr f32 right() const noexcept {
            return x + w;
        }

        constexpr f32 bottom() const noexcept {
            return y + h;
        }

        constexpr Point center() const noexcept {
            return Point{x + w * 0.5f, y + h * 0.5f};
        }

        // Shrinks all four edges by d. Not clamped: over-insetting yields an
        // empty rectangle (use isEmpty), so layout bugs stay visible.
        constexpr Rect inset(f32 d) const noexcept {
            return Rect{x + d, y + d, w - 2.0f * d, h - 2.0f * d};
        }

        // Half-open on the right and bottom edges: [x, right) x [y, bottom).
        constexpr bool contains(Point p) const noexcept {
            return p.x >= x && p.x < right() && p.y >= y && p.y < bottom();
        }
    };

    // True for a zero or negative extent and for NaN extents.
    constexpr bool isEmpty(Rect r) noexcept {
        return !(r.w > 0.0f) || !(r.h > 0.0f);
    }

    // Bounding box. An empty input is ignored, so union with an empty rectangle
    // is the other rectangle; joining two empty rectangles returns b.
    constexpr Rect unite(Rect a, Rect b) noexcept {
        if (isEmpty(a)) {
            return b;
        }
        if (isEmpty(b)) {
            return a;
        }
        const f32 x0 = a.x < b.x ? a.x : b.x;
        const f32 y0 = a.y < b.y ? a.y : b.y;
        const f32 x1 = a.right() > b.right() ? a.right() : b.right();
        const f32 y1 = a.bottom() > b.bottom() ? a.bottom() : b.bottom();
        return Rect{x0, y0, x1 - x0, y1 - y0};
    }

    // Overlap of two rectangles. The result may be empty (negative w or h);
    // callers test it with isEmpty. Disjoint inputs produce an empty result.
    constexpr Rect intersect(Rect a, Rect b) noexcept {
        const f32 x0 = a.x > b.x ? a.x : b.x;
        const f32 y0 = a.y > b.y ? a.y : b.y;
        const f32 x1 = a.right() < b.right() ? a.right() : b.right();
        const f32 y1 = a.bottom() < b.bottom() ? a.bottom() : b.bottom();
        return Rect{x0, y0, x1 - x0, y1 - y0};
    }

    struct Color {
        u8 r;
        u8 g;
        u8 b;
        u8 a;
    };

    constexpr Color rgb(u8 r, u8 g, u8 b) noexcept {
        return Color{r, g, b, static_cast<u8>(255)};
    }

    constexpr Color rgba(u8 r, u8 g, u8 b, u8 a) noexcept {
        return Color{r, g, b, a};
    }

    constexpr Color withAlpha(Color color, u8 alpha) noexcept {
        return Color{color.r, color.g, color.b, alpha};
    }

    constexpr bool operator==(Color l, Color r) noexcept {
        return l.r == r.r && l.g == r.g && l.b == r.b && l.a == r.a;
    }

    constexpr bool operator!=(Color l, Color r) noexcept {
        return !(l == r);
    }
}
