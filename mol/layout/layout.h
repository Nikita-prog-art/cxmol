#pragma once

#include <mol/paint/geom.h>

#include <std/sys/types.h>

namespace cx {
    // ---- constraints ------------------------------------------------------
    //
    // A flex container has to obey the constraints its parent hands down.
    // mol/layout must not include mol/view/view.h (the module is deliberately
    // below view and bricks), so the small Constraints vocabulary it needs is
    // repeated here. This block is token-for-token the one in
    // mol/view/view.h: when view starts consuming this module it can include
    // this header and drop its copy, and nothing semantic changes. Until that
    // happens a translation unit must not include both headers, because they
    // define the same cx::Constraints class twice.
    inline constexpr f32 unboundedSize = 1.0e9f;

    // Constraints passed down the tree. `maxWidth`/`maxHeight` are the largest
    // outer sizes the parent can afford; `unboundedSize` (or anything larger)
    // means "no limit on this axis".
    struct Constraints {
        f32 maxWidth = unboundedSize;
        f32 maxHeight = unboundedSize;

        constexpr bool unboundedWidth() const noexcept {
            return !(maxWidth < unboundedSize);
        }

        constexpr bool unboundedHeight() const noexcept {
            return !(maxHeight < unboundedSize);
        }
    };

    constexpr Constraints unconstrained() noexcept {
        return Constraints{};
    }

    // Clamps a desired size to the constraints. An unbounded axis keeps the
    // desired extent; NaN extents pass through untouched so a layout bug stays
    // visible to isEmpty() instead of silently becoming zero.
    constexpr Size clampSize(Size size, Constraints constraints) noexcept {
        const f32 w = constraints.unboundedWidth() || !(size.w > constraints.maxWidth) ? size.w : constraints.maxWidth;
        const f32 h = constraints.unboundedHeight() || !(size.h > constraints.maxHeight) ? size.h : constraints.maxHeight;

        return Size{w, h};
    }

    // Constraints available inside a node after reserving `inset` on every
    // side. Over-insetting a bounded axis yields zero (the child has no room);
    // an unbounded axis stays unbounded.
    constexpr f32 shrinkExtent(f32 max, f32 inset) noexcept {
        if (!(max < unboundedSize)) {
            return max;
        }

        return max > inset ? max - inset : 0.0f;
    }

    constexpr Constraints shrinkConstraints(Constraints constraints, f32 inset) noexcept {
        return Constraints{shrinkExtent(constraints.maxWidth, inset), shrinkExtent(constraints.maxHeight, inset)};
    }

    // ---- flex model -------------------------------------------------------

    enum class FlexAxis : u8 {
        Row,
        Column,
    };

    enum class FlexAlign : u8 {
        Start,
        Center,
        End,
        Stretch,
    };

    enum class FlexJustify : u8 {
        Start,
        Center,
        End,
        SpaceBetween,
    };

    // `FlexStyle::basis` value meaning "use the item's measured content size on
    // the main axis". Any negative basis is treated as autoBasis, so callers
    // can leave the default untouched.
    inline constexpr f32 autoBasis = -1.0f;

    // Everything the container needs to know about one item, plus the per-item
    // knobs (grow/shrink/align and min/max). One flex line only: no wrapping.
    //
    // Container-wide fields are read from items[0].style: axis, gap and
    // justify. The remaining fields are read per item: grow, shrink, basis,
    // align and the four min/max values. A count of zero uses no style at all.
    //
    // All extents are clamped on use: negative and NaN become 0, values above
    // unboundedSize become unboundedSize, so no NaN or infinity can leak into
    // an item's size or offset. A max smaller than its min is raised to the
    // min (min wins); a NaN max is treated as 0.
    struct FlexStyle {
        FlexAxis axis = FlexAxis::Row;

        // Share of the positive free space. grow == 0 keeps the basis.
        f32 grow = 0.0f;

        // Share of the negative free space, weighted by shrink * basis.
        f32 shrink = 1.0f;

        // Main-axis base size; autoBasis (any negative value) means "measured
        // content on the main axis". A non-negative basis overrides content.
        f32 basis = autoBasis;

        // Space between neighbours only (count - 1 gaps); never before the
        // first or after the last item.
        f32 gap = 0.0f;

        FlexAlign align = FlexAlign::Start;
        FlexJustify justify = FlexJustify::Start;

        f32 minWidth = 0.0f;
        f32 maxWidth = unboundedSize;
        f32 minHeight = 0.0f;
        f32 maxHeight = unboundedSize;
    };

    // One child of the flex line.
    //
    // Bottom-up: the caller fills `content` with the child's already measured
    // content size (recursively, before this module runs), then calls
    // flexMeasure() and flexArrange(). The module owns `size` and `offset`:
    //
    //   measure: size = natural clamped size (basis clamped by min/max on the
    //            main axis, content clamped by min/max on the cross axis);
    //   arrange: size = final size after grow/shrink/clamp/align, offset = the
    //            item's top-left corner in the coordinate space of the
    //            `content` rectangle passed to flexArrange().
    //
    // flexMeasure() and flexArrange() never allocate and never touch `content`.
    struct FlexItem {
        FlexStyle style;
        Size content;
        Size size;
        Point offset;
    };

    // ---- algorithm ---------------------------------------------------------
    //
    // Container size for one flex line.
    //
    // For every item:
    //   basisMain = clamp(style.basis >= 0 ? style.basis : content main,
    //                     0, minMain, effectiveMaxMain)
    //   sizeCross = clamp(content cross, minCross, effectiveMaxCross)
    //   item.size = (basisMain, sizeCross) in axis order
    // where min/max are the width pair for a row and the height pair for a
    // column (cross uses the other pair), and effectiveMax = max(min, max).
    //
    //   containerMain  = sum(basisMain) + gap * (count - 1)
    //   containerCross = max(sizeCross)
    //   result         = (containerMain, containerCross) in axis order,
    //                    clamped to `constraints` on both axes.
    //
    // Measure is pure with respect to the styles/content and does not grow or
    // shrink: grow/shrink need a known container and belong to flexArrange().
    // It only writes the natural `size` of each item. `count == 0` returns
    // Size{0, 0} and writes nothing.
    //
    // `items` must point at `count` items and must not be null when count > 0.
    Size flexMeasure(FlexItem* items, u32 count, Constraints constraints) noexcept;

    // Assigns final sizes and offsets for one flex line.
    //
    // `container` is the flex container's inner size and is authoritative for
    // both axes; `content.x`/`content.y` is its origin in parent coordinates.
    // The extents of `content` are ignored for sizing: a View-like caller
    // passes the assigned content rectangle's extent as `container` and the
    // same rectangle as `content`. Offsets come out absolute:
    // offset = content origin + position inside the container.
    //
    // Main axis, starting from the bases defined by flexMeasure:
    //
    //   1. Clamp every basis to [min, effectiveMax] and place it in item.size.
    //   2. Grow. While free space remains and some item still has headroom:
    //        free   = containerMain - (sum(main) + gap * (count - 1))
    //        weight = style.grow for every item with grow > 0 that is not at
    //                 its max yet
    //        main  += free * grow / sum(weights), clamped to [min, max]
    //      Items that hit max are frozen and the next round redistributes the
    //      leftover among the remaining growers. grow == 0 items never move.
    //      At most count + 1 rounds; with no max binding this is one round and
    //      the growth is exactly proportional to grow.
    //   3. Shrink. While the line overflows and some item is above its min:
    //        over   = (sum(main) + gap * (count - 1)) - containerMain
    //        weight = style.shrink * base, where base is the item's clamped
    //                 basis from step 1 (not its current size), for every item
    //                 that can still shrink
    //        main  -= over * weight / sum(weights), clamped to [min, max]
    //      Items that reach min are frozen and the next round redistributes
    //      the remaining overflow. shrink == 0 items never move. Min always
    //      wins over shrink; min is never undershot. When the sum of the mins
    //      plus gaps fits, redistribute rounds remove the whole overflow.
    //   4. Justify the leftover on the main axis (leftover is clamped to >= 0;
    //      an overflowing line is left at Start):
    //        Start         first item at the container start
    //        Center        first item at leftover / 2
    //        End           first item at leftover
    //        SpaceBetween  first item at the start, leftover / (count - 1)
    //                      added to every gap (count == 1 behaves like Start)
    //      The cursor advances by main size + gap (+ extra gap), so the base
    //      gap appears exactly count - 1 times.
    //   5. Cross axis. lineCross = max(containerCross, largest base cross size).
    //      For every item, cross size is the clamped content cross, or
    //      clamp(lineCross, min, effectiveMax) for Stretch. The cross offset is
    //      0 for Start/Stretch, (lineCross - cross) / 2 for Center and
    //      lineCross - cross for End, clamped to >= 0 so an oversized item
    //      overflows to the right/bottom instead of starting before the origin.
    //
    // Every written size is finite and >= 0; every offset is finite. The
    // arithmetic is branch-stable and uses only +, -, *, /, so identical
    // inputs produce bit-identical outputs. Arrange reads only styles,
    // `content`, `container` and the item's `content` field, never the
    // previous `size`/`offset`, so calling it twice with the same arguments is
    // idempotent. No allocation.
    //
    // `count == 0` is a no-op. `items` must not be null when count > 0.
    void flexArrange(FlexItem* items, u32 count, Rect content, Size container) noexcept;

    // ---- measure cache -----------------------------------------------------

    // Per-node single-entry cache for a view's measured size.
    //
    // The key is (width, version): `width` is the constraint width the node was
    // measured with and `version` is the node's own change counter (bumped
    // whenever its content/style changes). A lookup is a hit only when both
    // match the stored entry and an entry exists. Height is not part of the key
    // because a flex measure only depends on the available width (height is
    // reported, not constrained); the version covers every other input.
    //
    // Hit semantics: `lookup`/`get` return the stored Size and never call the
    // measure function. A changed width or a changed version is a miss that
    // recomputes and replaces the entry. The cache never allocates, before or
    // during a hit. Width is compared with float equality, so a NaN width never
    // hits. Hot path: lookup then maybe measure.
    //
    // Typical use:
    //
    //     MeasureCache cache;
    //     Size measureNow(Constraints c) {
    //         return cache.get(c.maxWidth, node.version(), [&] {
    //             return computeSize(c);
    //         });
    //     }
    class MeasureCache {
    public:
        MeasureCache() noexcept = default;

        // True when an entry exists for exactly this width and version; writes
        // the stored size to `size`. Counts a hit or a miss.
        bool lookup(f32 width, u64 version, Size& size) const noexcept;

        // Replaces the entry and stops calling this cache "empty". Counts
        // nothing (only lookups are hits/misses).
        void store(f32 width, u64 version, Size size) noexcept;

        // Hit: returns the cached size without calling `measure`. Miss: calls
        // `measure()` once, stores and returns its result. `measure` is a
        // nullary callable returning Size.
        template <typename Measure>
        Size get(f32 width, u64 version, Measure&& measure) noexcept {
            Size cached{};

            if (lookup(width, version, cached)) {
                return cached;
            }

            const Size size = measure();
            store(width, version, size);

            return size;
        }

        // Drops the entry; the counters are kept.
        void clear() noexcept;

        bool hasValue() const noexcept;
        f32 width() const noexcept;
        u64 version() const noexcept;

        // Diagnostic counters, monotonic until clear() (which keeps them).
        u64 hits() const noexcept;
        u64 misses() const noexcept;

    private:
        f32 width_ = 0.0f;
        u64 version_ = 0;
        Size size_{};
        bool valid_ = false;
        mutable u64 hits_ = 0;
        mutable u64 misses_ = 0;
    };
}
