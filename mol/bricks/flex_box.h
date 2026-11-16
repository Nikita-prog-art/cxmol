#pragma once

#include <mol/layout/layout.h>
#include <mol/view/view.h>

#include <std/lib/vector.h>

namespace cx {
    // Shared flex plumbing for the container bricks (Page, Row).
    //
    // The scratch buffer is owned by the container and only grows when the
    // child count grows: measure and arrange of a settled tree allocate
    // nothing. Both calls are pure with respect to the scratch contents, so
    // arranging twice with the same rectangle is idempotent.
    //
    // Containers pass their own FlexStyle (axis, gap, align, justify, shrink);
    // the per-child difference is derived here: a child whose growsInFlex() is
    // true gets `grow = 1` and a zero basis, so the leftover main-axis space
    // sizes it instead of its (possibly huge, virtualized) content.
    class FlexScratch {
    public:
        FlexScratch() noexcept = default;

        FlexScratch(const FlexScratch&) = delete;
        FlexScratch& operator=(const FlexScratch&) = delete;

        // Measures the container's children, then returns the container size.
        // Each child is measured once with `constraints`.
        Size measure(View const& parent, Constraints constraints, FlexStyle const& container) const;

        // Arranges the children inside `content` for `container` extents. The
        // children are measured again (flexArrange needs their content cross
        // size); no state is written outside the scratch.
        void arrange(View const& parent, Rect content, Size container, FlexStyle const& containerStyle) const;

        // Number of flex items currently in the scratch (a diagnostic).
        u32 count() const noexcept;

    private:
        static FlexStyle childStyle(FlexStyle const& container, View const& child) noexcept;
        void ensure(u32 count) const;

        // Mutable so the const measure/arrange path can reuse one buffer.
        mutable stl::Vector<FlexItem> items_;
    };

    // ---- helpers shared by the bricks -------------------------------------

    // Rounds a positive ratio up, treating values within `flexEpsilon` of an
    // integer as that integer. Used by the List virtualization so a 160 px
    // viewport with 16 px rows is exactly ten rows, never eleven floats of
    // rounding slack. Deterministic float arithmetic only.
    inline constexpr f32 flexEpsilon = 1.0e-3f;

    inline u32 ceilCount(f32 extent, f32 unit) noexcept {
        if (!(unit > 0.0f) || !(extent > 0.0f)) {
            return 0;
        }

        const f32 ratio = extent / unit;
        const u32 whole = static_cast<u32>(ratio);

        return ratio - static_cast<f32>(whole) > flexEpsilon ? whole + 1 : whole;
    }
}
