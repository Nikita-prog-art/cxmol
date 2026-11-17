#include <mol/paint/damage.h>

namespace cx {
    namespace {
        // True when `inner` is completely covered by `outer`, i.e. adding it
        // cannot change the damage.
        bool containsRect(Rect outer, Rect inner) noexcept {
            return inner.x >= outer.x && inner.y >= outer.y && inner.right() <= outer.right() && inner.bottom() <= outer.bottom();
        }

        // Overlapping or touching (edge or corner). A conservative union is
        // always safe here: the merged rectangle may cover a little empty area,
        // which only over-damages.
        bool touches(Rect a, Rect b) noexcept {
            return a.x <= b.right() && b.x <= a.right() && a.y <= b.bottom() && b.y <= a.bottom();
        }

        // Canonical order: y, then x, then extent, so equal y/x rects still sort
        // deterministically (two stored rects cannot have equal y and x and
        // differ in extent: they would overlap and have been merged).
        bool before(Rect a, Rect b) noexcept {
            if (a.y != b.y) {
                return a.y < b.y;
            }
            if (a.x != b.x) {
                return a.x < b.x;
            }
            if (a.w != b.w) {
                return a.w < b.w;
            }

            return a.h < b.h;
        }

        // Whole pixels covered by one rect: floor left/top, ceil right/bottom,
        // clamped to the canvas. Values are clamped to the canvas float range
        // before the integer conversion, so a huge or non-finite rect cannot
        // overflow it.
        Rect pixelRect(Rect rect, i32 width, i32 height) noexcept {
            if (isEmpty(rect)) {
                return Rect{0.0f, 0.0f, 0.0f, 0.0f};
            }

            const f32 canvasWidth = static_cast<f32>(width);
            const f32 canvasHeight = static_cast<f32>(height);

            if (!(rect.x < canvasWidth) || !(rect.right() > 0.0f) || !(rect.y < canvasHeight) || !(rect.bottom() > 0.0f)) {
                return Rect{0.0f, 0.0f, 0.0f, 0.0f};
            }

            const f32 left = rect.x > 0.0f ? rect.x : 0.0f;
            const f32 top = rect.y > 0.0f ? rect.y : 0.0f;
            const f32 right = rect.right() < canvasWidth ? rect.right() : canvasWidth;
            const f32 bottom = rect.bottom() < canvasHeight ? rect.bottom() : canvasHeight;

            // Outward snapping: every pixel the rectangle may partially cover
            // is part of its pixel coverage, so a damaged AA edge is redrawn.
            i32 x0 = static_cast<i32>(left);
            i32 y0 = static_cast<i32>(top);
            i32 x1 = static_cast<i32>(right);
            i32 y1 = static_cast<i32>(bottom);

            if (static_cast<f32>(x0) > left) {
                --x0;
            }
            if (static_cast<f32>(y0) > top) {
                --y0;
            }
            if (static_cast<f32>(x1) < right) {
                ++x1;
            }
            if (static_cast<f32>(y1) < bottom) {
                ++y1;
            }

            if (x0 < 0) {
                x0 = 0;
            }
            if (y0 < 0) {
                y0 = 0;
            }
            if (x1 > width) {
                x1 = width;
            }
            if (y1 > height) {
                y1 = height;
            }

            if (x0 >= x1 || y0 >= y1) {
                return Rect{0.0f, 0.0f, 0.0f, 0.0f};
            }

            return Rect{static_cast<f32>(x0), static_cast<f32>(y0), static_cast<f32>(x1 - x0), static_cast<f32>(y1 - y0)};
        }
    }

    void Damage::add(Rect rect) noexcept {
        if (isEmpty(rect)) {
            return;
        }

        bounds_ = unite(bounds_, rect);

        // Already fully covered by one stored rect: the damage does not change.
        for (u32 i = 0; i < count_; ++i) {
            if (containsRect(rects_[i], rect)) {
                return;
            }
        }

        // Absorb every rect this one overlaps or touches. A merge can make the
        // union touch a rect it did not touch before, so restart after each
        // absorption until the list is stable.
        for (;;) {
            bool merged = false;

            for (u32 i = 0; i < count_; ++i) {
                if (!touches(rect, rects_[i])) {
                    continue;
                }

                rect = unite(rect, rects_[i]);

                for (u32 j = i; j + 1 < count_; ++j) {
                    rects_[j] = rects_[j + 1];
                }
                --count_;
                merged = true;
                break;
            }

            if (!merged) {
                break;
            }
        }

        if (count_ >= maxRects) {
            // Capacity exhausted: one rect that covers everything added so far
            // is exact enough and keeps the contract (bounded, no allocation).
            rects_[0] = bounds_;
            count_ = 1;
            ++overflow_;
            return;
        }

        // Insertion keeping the canonical y/x order.
        u32 at = count_;

        while (at > 0 && before(rect, rects_[at - 1])) {
            rects_[at] = rects_[at - 1];
            --at;
        }
        rects_[at] = rect;
        ++count_;
    }

    void Damage::clear() noexcept {
        for (u32 i = 0; i < count_; ++i) {
            rects_[i] = Rect{0.0f, 0.0f, 0.0f, 0.0f};
        }

        bounds_ = Rect{0.0f, 0.0f, 0.0f, 0.0f};
        count_ = 0;
        overflow_ = 0;
    }

    u32 pixelDamage(Damage const& damage, i32 width, i32 height, Rect* out) noexcept {
        if (out == nullptr || width <= 0 || height <= 0) {
            return 0;
        }

        u32 count = 0;

        for (u32 i = 0; i < damage.count(); ++i) {
            Rect rect = pixelRect(damage.rects()[i], width, height);

            if (isEmpty(rect)) {
                continue;
            }

            // Two damage rects closer than one pixel snap to pixel rectangles
            // that overlap. Unite them so no consumer writes a pixel twice.
            for (;;) {
                bool merged = false;

                for (u32 j = 0; j < count; ++j) {
                    const bool overlap = rect.x < out[j].right() && out[j].x < rect.right() && rect.y < out[j].bottom() && out[j].y < rect.bottom();

                    if (!overlap) {
                        continue;
                    }

                    rect = unite(rect, out[j]);

                    for (u32 k = j; k + 1 < count; ++k) {
                        out[k] = out[k + 1];
                    }
                    --count;
                    merged = true;
                    break;
                }

                if (!merged) {
                    break;
                }
            }

            out[count] = rect;
            ++count;
        }

        return count;
    }
}
