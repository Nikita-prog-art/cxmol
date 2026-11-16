#include <mol/layout/layout.h>

namespace cx {
    namespace {
        // Free space below this is rounding noise, not a layout decision. The
        // redistribute rounds stop on it so a line cannot oscillate.
        constexpr f32 layoutEpsilon = 1.0e-4f;

        // Finite extent in [0, unboundedSize]. Negative, -inf and NaN become
        // zero; +inf and anything above the unbounded sentinel saturate.
        constexpr f32 extent(f32 value) noexcept {
            return value > 0.0f ? (value < unboundedSize ? value : unboundedSize) : 0.0f;
        }

        // Maximum bound: NaN and negative maxes become zero (a max never makes
        // an item bigger), positive values saturate at unboundedSize.
        constexpr f32 maximum(f32 value) noexcept {
            return value >= 0.0f ? (value < unboundedSize ? value : unboundedSize) : 0.0f;
        }

        // Finite coordinate in [-unboundedSize, unboundedSize]; NaN becomes 0.
        constexpr f32 coordinate(f32 value) noexcept {
            if (!(value == value)) {
                return 0.0f;
            }
            if (value > unboundedSize) {
                return unboundedSize;
            }
            if (value < -unboundedSize) {
                return -unboundedSize;
            }

            return value;
        }

        struct Bounds {
            f32 low;
            f32 high;
        };

        constexpr Bounds mainBounds(const FlexStyle& style, FlexAxis axis) noexcept {
            const f32 low = extent(axis == FlexAxis::Row ? style.minWidth : style.minHeight);
            f32 high = maximum(axis == FlexAxis::Row ? style.maxWidth : style.maxHeight);

            if (high < low) {
                high = low;
            }

            return Bounds{low, high};
        }

        constexpr Bounds crossBounds(const FlexStyle& style, FlexAxis axis) noexcept {
            const f32 low = extent(axis == FlexAxis::Row ? style.minHeight : style.minWidth);
            f32 high = maximum(axis == FlexAxis::Row ? style.maxHeight : style.maxWidth);

            if (high < low) {
                high = low;
            }

            return Bounds{low, high};
        }

        constexpr f32 clampTo(f32 value, Bounds bounds) noexcept {
            const f32 lower = value > bounds.low ? value : bounds.low;

            return lower < bounds.high ? lower : bounds.high;
        }

        constexpr f32 mainExtent(Size size, FlexAxis axis) noexcept {
            return axis == FlexAxis::Row ? size.w : size.h;
        }

        constexpr f32 crossExtent(Size size, FlexAxis axis) noexcept {
            return axis == FlexAxis::Row ? size.h : size.w;
        }

        // The flex base size on the main axis: a non-negative basis overrides
        // the measured content, autoBasis (any negative value) uses it.
        constexpr f32 baseMain(const FlexItem& item, FlexAxis axis) noexcept {
            const f32 basis = item.style.basis;

            return extent(basis >= 0.0f ? basis : mainExtent(item.content, axis));
        }

        constexpr f32 clampedBase(const FlexItem& item, FlexAxis axis) noexcept {
            return clampTo(baseMain(item, axis), mainBounds(item.style, axis));
        }

        constexpr void setItemSize(FlexItem& item, f32 main, f32 cross, FlexAxis axis) noexcept {
            if (axis == FlexAxis::Row) {
                item.size = Size{main, cross};
            } else {
                item.size = Size{cross, main};
            }
        }

        Size clampToConstraints(Size size, Constraints constraints) noexcept {
            f32 w = extent(size.w);
            f32 h = extent(size.h);

            if (!constraints.unboundedWidth()) {
                const f32 limit = extent(constraints.maxWidth);

                if (w > limit) {
                    w = limit;
                }
            }
            if (!constraints.unboundedHeight()) {
                const f32 limit = extent(constraints.maxHeight);

                if (h > limit) {
                    h = limit;
                }
            }

            return Size{w, h};
        }

        f32 usedMain(const FlexItem* items, u32 count, FlexAxis axis, f32 gap) noexcept {
            f32 used = gap * static_cast<f32>(count - 1);

            for (u32 i = 0; i < count; ++i) {
                used += mainExtent(items[i].size, axis);
            }

            return used;
        }
    }

    Size flexMeasure(FlexItem* items, u32 count, Constraints constraints) noexcept {
        if (count == 0) {
            return Size{0.0f, 0.0f};
        }

        const FlexAxis axis = items[0].style.axis;
        const f32 gap = extent(items[0].style.gap);
        f32 main = 0.0f;
        f32 cross = 0.0f;

        for (u32 i = 0; i < count; ++i) {
            const f32 itemMain = clampTo(baseMain(items[i], axis), mainBounds(items[i].style, axis));
            const f32 itemCross = clampTo(extent(crossExtent(items[i].content, axis)), crossBounds(items[i].style, axis));
            setItemSize(items[i], itemMain, itemCross, axis);

            main += itemMain;
            if (i != 0) {
                main += gap;
            }
            if (itemCross > cross) {
                cross = itemCross;
            }
        }

        const Size natural = axis == FlexAxis::Row ? Size{main, cross} : Size{cross, main};

        return clampToConstraints(natural, constraints);
    }

    void flexArrange(FlexItem* items, u32 count, Rect content, Size container) noexcept {
        if (count == 0) {
            return;
        }

        const FlexAxis axis = items[0].style.axis;
        const f32 gap = extent(items[0].style.gap);
        const Size box{extent(container.w), extent(container.h)};
        const f32 containerMain = mainExtent(box, axis);
        const f32 containerCross = crossExtent(box, axis);
        const Point origin{coordinate(content.x), coordinate(content.y)};

        // Phase 1: natural sizes. Grow and shrink start from these bases.
        f32 crossMax = 0.0f;

        for (u32 i = 0; i < count; ++i) {
            const f32 base = clampedBase(items[i], axis);
            const f32 cross = clampTo(extent(crossExtent(items[i].content, axis)), crossBounds(items[i].style, axis));
            setItemSize(items[i], base, cross, axis);

            if (cross > crossMax) {
                crossMax = cross;
            }
        }

        // Phase 2: grow rounds. Every round either spends the free space or
        // freezes at least one item at its max, so count + 1 rounds suffice.
        for (u32 round = 0; round <= count; ++round) {
            const f32 free = containerMain - usedMain(items, count, axis, gap);

            if (!(free > layoutEpsilon)) {
                break;
            }

            f32 weight = 0.0f;

            for (u32 i = 0; i < count; ++i) {
                const FlexStyle& style = items[i].style;
                const f32 grow = extent(style.grow);
                const Bounds bounds = mainBounds(style, axis);

                if (grow > 0.0f && mainExtent(items[i].size, axis) < bounds.high - layoutEpsilon) {
                    weight += grow;
                }
            }
            if (!(weight > 0.0f)) {
                break;
            }

            for (u32 i = 0; i < count; ++i) {
                const FlexStyle& style = items[i].style;
                const f32 grow = extent(style.grow);
                const Bounds bounds = mainBounds(style, axis);
                const f32 current = mainExtent(items[i].size, axis);

                if (grow > 0.0f && current < bounds.high - layoutEpsilon) {
                    setItemSize(items[i], clampTo(current + free * (grow / weight), bounds), crossExtent(items[i].size, axis), axis);
                }
            }
        }

        // Phase 3: shrink rounds. Same convergence argument, freezing items at
        // their min; the weight is shrink * the original (clamped) basis.
        for (u32 round = 0; round <= count; ++round) {
            const f32 over = usedMain(items, count, axis, gap) - containerMain;

            if (!(over > layoutEpsilon)) {
                break;
            }

            f32 weight = 0.0f;

            for (u32 i = 0; i < count; ++i) {
                const FlexStyle& style = items[i].style;
                const Bounds bounds = mainBounds(style, axis);
                const f32 itemWeight = extent(style.shrink) * clampedBase(items[i], axis);

                if (itemWeight > 0.0f && mainExtent(items[i].size, axis) > bounds.low + layoutEpsilon) {
                    weight += itemWeight;
                }
            }
            if (!(weight > 0.0f)) {
                break;
            }

            for (u32 i = 0; i < count; ++i) {
                const FlexStyle& style = items[i].style;
                const Bounds bounds = mainBounds(style, axis);
                const f32 itemWeight = extent(style.shrink) * clampedBase(items[i], axis);
                const f32 current = mainExtent(items[i].size, axis);

                if (itemWeight > 0.0f && current > bounds.low + layoutEpsilon) {
                    setItemSize(items[i], clampTo(current - over * (itemWeight / weight), bounds), crossExtent(items[i].size, axis), axis);
                }
            }
        }

        // Phase 4: justify the main-axis leftover.
        f32 leftover = containerMain - usedMain(items, count, axis, gap);

        if (!(leftover > 0.0f)) {
            leftover = 0.0f;
        }

        f32 cursor = 0.0f;
        f32 extraGap = 0.0f;

        switch (items[0].style.justify) {
            case FlexJustify::Start:
                break;
            case FlexJustify::Center:
                cursor = leftover * 0.5f;
                break;
            case FlexJustify::End:
                cursor = leftover;
                break;
            case FlexJustify::SpaceBetween:
                if (count > 1) {
                    extraGap = leftover / static_cast<f32>(count - 1);
                }
                break;
        }

        // Phase 5: cross size and alignment, then map main/cross to x/y.
        const f32 lineCross = containerCross > crossMax ? containerCross : crossMax;

        for (u32 i = 0; i < count; ++i) {
            const FlexStyle& style = items[i].style;
            f32 cross = crossExtent(items[i].size, axis);
            f32 crossOffset = 0.0f;

            switch (style.align) {
                case FlexAlign::Start:
                    break;
                case FlexAlign::Center:
                    crossOffset = (lineCross - cross) * 0.5f;
                    break;
                case FlexAlign::End:
                    crossOffset = lineCross - cross;
                    break;
                case FlexAlign::Stretch:
                    cross = clampTo(lineCross, crossBounds(style, axis));
                    break;
            }

            if (!(crossOffset > 0.0f)) {
                crossOffset = 0.0f;
            }

            const f32 main = mainExtent(items[i].size, axis);
            setItemSize(items[i], main, cross, axis);

            if (axis == FlexAxis::Row) {
                items[i].offset = Point{origin.x + cursor, origin.y + crossOffset};
            } else {
                items[i].offset = Point{origin.x + crossOffset, origin.y + cursor};
            }

            cursor += main + gap + extraGap;
        }
    }

    bool MeasureCache::lookup(f32 width, u64 version, Size& size) const noexcept {
        if (valid_ && width_ == width && version_ == version) {
            ++hits_;
            size = size_;

            return true;
        }

        ++misses_;

        return false;
    }

    void MeasureCache::store(f32 width, u64 version, Size size) noexcept {
        width_ = width;
        version_ = version;
        size_ = size;
        valid_ = true;
    }

    void MeasureCache::clear() noexcept {
        width_ = 0.0f;
        version_ = 0;
        size_ = Size{0.0f, 0.0f};
        valid_ = false;
    }

    bool MeasureCache::hasValue() const noexcept {
        return valid_;
    }

    f32 MeasureCache::width() const noexcept {
        return width_;
    }

    u64 MeasureCache::version() const noexcept {
        return version_;
    }

    u64 MeasureCache::hits() const noexcept {
        return hits_;
    }

    u64 MeasureCache::misses() const noexcept {
        return misses_;
    }
}
