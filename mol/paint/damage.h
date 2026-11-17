#pragma once

#include <mol/paint/geom.h>

#include <std/sys/types.h>

namespace cx {
    // Bounded, allocation-free list of dirty rectangles.
    //
    // A Damage is a small value type (plain members, no heap, no destructor) that
    // both the view tree and the host pass around by value/reference: invalidate()
    // fills it, paint()/rasterize()/present() consume it. It is not another rect
    // type — every entry is the frozen cx::Rect.
    //
    // Canonical form:
    // - empty rectangles (see isEmpty) are ignored;
    // - the stored rectangles are pairwise disjoint (never overlap), and a rect
    //   that would overlap or touch an existing one is united with it, so two
    //   invalidations of overlapping regions always yield one rect;
    // - the list is sorted by y, then x, then extent, so the same add() sequence
    //   produces byte-identical output on every run and host;
    // - at most maxRects entries are kept. A ninth disjoint rectangle collapses
    //   the list into bounds() (the union of everything added so far) and bumps
    //   overflow(). Once collapsed, later rects inside that union are already
    //   covered and add nothing, so overflow() counts collapsing events, not
    //   every later add.
    //
    // Merging is conservative: "touching" includes sharing an edge or only a
    // corner, and a union of two rects is their bounding box, which may cover a
    // small empty area between them. That only ever over-damages, never misses a
    // changed pixel, and it keeps the list a deterministic set of rects.
    struct Damage {
        // Upper bound on the number of stored rectangles. Six or seven disjoint
        // widget rects are normal; a ninth disjoint rect is cheap to collapse
        // into the full bounds.
        static constexpr u32 maxRects = 8;

        // Empty damage: count() == 0, bounds() is an empty rectangle.
        constexpr Damage() noexcept = default;

        // Adds one dirty rectangle, merging it with every rect it overlaps or
        // touches (conservative union) and keeping the canonical order. A ninth
        // disjoint rect collapses the list into bounds() and increments
        // overflow(). Empty/NaN rectangles are ignored.
        void add(Rect rect) noexcept;

        // Forgets every rect, the bounds and the overflow count.
        void clear() noexcept;

        // True when no rect is recorded.
        constexpr bool empty() const noexcept {
            return count_ == 0;
        }

        // Number of stored rectangles, always <= maxRects.
        constexpr u32 count() const noexcept {
            return count_;
        }

        // First of count() rects, sorted by y then x. Always non-null; read at
        // most count() entries.
        constexpr Rect const* rects() const noexcept {
            return rects_;
        }

        // Union of every rect ever added since the last clear(), including rects
        // that were merged away. Empty when no rect was recorded.
        constexpr Rect bounds() const noexcept {
            return bounds_;
        }

        // Number of times the list overflowed its maxRects capacity and
        // collapsed into bounds(). 0 in the normal case.
        constexpr u32 overflow() const noexcept {
            return overflow_;
        }

    private:
        Rect rects_[maxRects]{};
        Rect bounds_{};
        u32 count_ = 0;
        u32 overflow_ = 0;
    };

    // Whole-pixel coverage of `damage` on a width x height canvas.
    //
    // Writes at most Damage::maxRects rectangles to `out` and returns how many:
    // each is a whole-pixel rectangle containing every pixel whose unit square
    // intersects a damage rect (floor left/top, ceil right/bottom), clamped to
    // the canvas. Pixel rectangles that overlap after that outward snapping are
    // united, so a consumer may copy or draw every returned rectangle without
    // touching the same pixel twice. `out` must hold Damage::maxRects entries;
    // empty damage or an empty canvas returns 0.
    //
    // This is the single conversion shared by
    // rasterize(list, canvas, damage) and Host::present(canvas, damage): the
    // rasterizer draws exactly the pixels the damage-limited present copies.
    u32 pixelDamage(Damage const& damage, i32 width, i32 height, Rect* out) noexcept;
}
