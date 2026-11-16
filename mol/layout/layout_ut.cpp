#include <mol/layout/layout.h>

#include <std/tst/ut.h>

using namespace stl;
using cx::f32;

namespace {
    // ---- deterministic input generation -----------------------------------

    // xorshift32: fixed seeds in, fixed layouts out. The tests never touch
    // std::random or any ambient state.
    struct Rng {
        u32 state;

        explicit Rng(u32 seed)
            : state(seed) {
        }

        u32 next() noexcept {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;

            return state;
        }

        f32 unit() noexcept {
            return static_cast<f32>(next() >> 8) * (1.0f / 16777216.0f);
        }

        f32 range(f32 low, f32 high) noexcept {
            return low + (high - low) * unit();
        }

        u32 below(u32 n) noexcept {
            return next() % n;
        }

        bool coin() noexcept {
            return (next() & 1u) != 0u;
        }
    };

    f32 absF32(f32 value) {
        return value < 0.0f ? -value : value;
    }

    bool finiteNonNegative(f32 value) {
        return value == value && value >= 0.0f && value <= cx::unboundedSize * 2.0f;
    }

    bool finiteAny(f32 value) {
        return value == value && value >= -cx::unboundedSize * 2.0f && value <= cx::unboundedSize * 2.0f;
    }

    f32 styleMax(f32 value) {
        return value >= 0.0f ? (value < cx::unboundedSize ? value : cx::unboundedSize) : 0.0f;
    }

    f32 mainSize(const cx::FlexItem& item, cx::FlexAxis axis) {
        return axis == cx::FlexAxis::Row ? item.size.w : item.size.h;
    }

    f32 crossSize(const cx::FlexItem& item, cx::FlexAxis axis) {
        return axis == cx::FlexAxis::Row ? item.size.h : item.size.w;
    }

    f32 mainMin(const cx::FlexItem& item, cx::FlexAxis axis) {
        const f32 low = axis == cx::FlexAxis::Row ? item.style.minWidth : item.style.minHeight;

        return low > 0.0f ? low : 0.0f;
    }

    f32 mainMax(const cx::FlexItem& item, cx::FlexAxis axis) {
        const f32 low = mainMin(item, axis);
        const f32 high = styleMax(axis == cx::FlexAxis::Row ? item.style.maxWidth : item.style.maxHeight);

        return high > low ? high : low;
    }

    f32 crossMin(const cx::FlexItem& item, cx::FlexAxis axis) {
        const f32 low = axis == cx::FlexAxis::Row ? item.style.minHeight : item.style.minWidth;

        return low > 0.0f ? low : 0.0f;
    }

    f32 crossMax(const cx::FlexItem& item, cx::FlexAxis axis) {
        const f32 low = crossMin(item, axis);
        const f32 high = styleMax(axis == cx::FlexAxis::Row ? item.style.maxHeight : item.style.maxWidth);

        return high > low ? high : low;
    }

    f32 contentMain(const cx::FlexItem& item, cx::FlexAxis axis) {
        return axis == cx::FlexAxis::Row ? item.content.w : item.content.h;
    }

    f32 contentCross(const cx::FlexItem& item, cx::FlexAxis axis) {
        return axis == cx::FlexAxis::Row ? item.content.h : item.content.w;
    }

    // Base size the module uses before grow/shrink.
    f32 baseMain(const cx::FlexItem& item, cx::FlexAxis axis) {
        const f32 basis = item.style.basis;
        const f32 raw = basis >= 0.0f ? basis : contentMain(item, axis);

        return raw > 0.0f ? raw : 0.0f;
    }

    // Natural main extent as flexMeasure reports it (basis clamped by min/max).
    f32 naturalMain(const cx::FlexItem& item, cx::FlexAxis axis) {
        const f32 value = baseMain(item, axis);

        return value > mainMax(item, axis) ? mainMax(item, axis) : value < mainMin(item, axis) ? mainMin(item, axis) : value;
    }

    f32 naturalCross(const cx::FlexItem& item, cx::FlexAxis axis) {
        const f32 value = contentCross(item, axis);

        return value > crossMax(item, axis) ? crossMax(item, axis) : value < crossMin(item, axis) ? crossMin(item, axis) : value;
    }

    cx::Size axisBox(f32 main, f32 cross, cx::FlexAxis axis) {
        return axis == cx::FlexAxis::Row ? cx::Size{main, cross} : cx::Size{cross, main};
    }

    cx::FlexItem randomItem(Rng& rng, cx::FlexAxis axis) {
        cx::FlexItem item{};
        item.style.axis = axis;
        item.content = cx::Size{rng.range(0.0f, 60.0f), rng.range(0.0f, 60.0f)};
        item.style.grow = rng.below(3) == 0 ? 0.0f : rng.range(0.0f, 3.0f);
        item.style.shrink = rng.below(4) == 0 ? 0.0f : rng.range(0.0f, 3.0f);
        item.style.basis = rng.coin() ? cx::autoBasis : rng.range(0.0f, 80.0f);
        item.style.gap = rng.range(0.0f, 8.0f);
        item.style.align = static_cast<cx::FlexAlign>(rng.below(4));
        item.style.justify = static_cast<cx::FlexJustify>(rng.below(4));
        item.style.minWidth = rng.range(0.0f, 15.0f);
        item.style.minHeight = rng.range(0.0f, 15.0f);
        item.style.maxWidth = rng.coin() ? cx::unboundedSize : rng.range(item.style.minWidth, 100.0f);
        item.style.maxHeight = rng.coin() ? cx::unboundedSize : rng.range(item.style.minHeight, 100.0f);

        return item;
    }

    struct Snapshot {
        cx::Size size[5];
        cx::Point offset[5];
    };

    Snapshot snapshot(const cx::FlexItem* items, u32 count) {
        Snapshot snap{};

        for (u32 i = 0; i < count; ++i) {
            snap.size[i] = items[i].size;
            snap.offset[i] = items[i].offset;
        }

        return snap;
    }

    bool unchanged(const Snapshot& snap, const cx::FlexItem* items, u32 count) {
        for (u32 i = 0; i < count; ++i) {
            if (snap.size[i].w != items[i].size.w || snap.size[i].h != items[i].size.h) {
                return false;
            }
            if (snap.offset[i].x != items[i].offset.x || snap.offset[i].y != items[i].offset.y) {
                return false;
            }
        }

        return true;
    }

    // A complete arrange input, regenerated from a seed for determinism tests.
    struct Scenario {
        cx::FlexItem items[5];
        u32 count = 0;
        cx::Rect content{};
        cx::Size container{};
    };

    Scenario randomScenario(u32 seed) {
        Rng rng(seed);
        Scenario scenario{};
        const cx::FlexAxis axis = rng.coin() ? cx::FlexAxis::Row : cx::FlexAxis::Column;
        scenario.count = 1 + rng.below(5);

        for (u32 i = 0; i < scenario.count; ++i) {
            scenario.items[i] = randomItem(rng, axis);
        }
        scenario.container = cx::Size{rng.range(0.0f, 250.0f), rng.range(0.0f, 250.0f)};
        scenario.content = cx::Rect{rng.range(-10.0f, 10.0f), rng.range(-10.0f, 10.0f), scenario.container.w, scenario.container.h};

        return scenario;
    }
}

STD_TEST_SUITE(MolLayout) {
    // ---- measure ----------------------------------------------------------

    STD_TEST(MeasureSumsBasisAndGaps) {
        cx::FlexItem items[3]{};
        items[0].style.gap = 5.0f;
        items[0].style.basis = 20.0f;
        items[0].content = cx::Size{30.0f, 10.0f};
        items[1].content = cx::Size{40.0f, 20.0f};
        items[2].content = cx::Size{10.0f, 5.0f};

        const cx::Size container = cx::flexMeasure(items, 3, cx::Constraints{500.0f, 200.0f});

        STD_INSIST(container.w == 80.0f);
        STD_INSIST(container.h == 20.0f);
        STD_INSIST(items[0].size.w == 20.0f && items[0].size.h == 10.0f);
        STD_INSIST(items[1].size.w == 40.0f && items[1].size.h == 20.0f);
        STD_INSIST(items[2].size.w == 10.0f && items[2].size.h == 5.0f);
    }

    STD_TEST(BasisOverridesContentOnlyOnMainAxis) {
        cx::FlexItem row{};
        row.style.basis = 25.0f;
        row.content = cx::Size{100.0f, 12.0f};

        STD_INSIST(cx::flexMeasure(&row, 1, cx::unconstrained()).w == 25.0f);
        STD_INSIST(row.size.w == 25.0f);
        STD_INSIST(row.size.h == 12.0f);

        cx::FlexItem column{};
        column.style.axis = cx::FlexAxis::Column;
        column.style.basis = 25.0f;
        column.content = cx::Size{12.0f, 100.0f};

        STD_INSIST(cx::flexMeasure(&column, 1, cx::unconstrained()).h == 25.0f);
        STD_INSIST(column.size.h == 25.0f);
        STD_INSIST(column.size.w == 12.0f);

        cx::FlexItem automatic{};
        automatic.content = cx::Size{100.0f, 12.0f};

        STD_INSIST(cx::flexMeasure(&automatic, 1, cx::unconstrained()).w == 100.0f);
        STD_INSIST(automatic.size.w == 100.0f);
    }

    STD_TEST(MeasureClampsTheContainerToConstraints) {
        cx::FlexItem items[2]{};
        items[0].content = cx::Size{100.0f, 50.0f};
        items[1].content = cx::Size{100.0f, 60.0f};

        const cx::Size container = cx::flexMeasure(items, 2, cx::Constraints{120.0f, 40.0f});

        STD_INSIST(container.w == 120.0f);
        STD_INSIST(container.h == 40.0f);

        const cx::Size unbounded = cx::flexMeasure(items, 2, cx::unconstrained());
        STD_INSIST(unbounded.w == 200.0f);
        STD_INSIST(unbounded.h == 60.0f);
    }

    STD_TEST(MeasureNeverTouchesContent) {
        cx::FlexItem items[2]{};
        items[0].content = cx::Size{13.0f, 7.0f};
        items[1].content = cx::Size{29.0f, 3.0f};

        cx::flexMeasure(items, 2, cx::Constraints{50.0f, 20.0f});
        cx::flexMeasure(items, 2, cx::unconstrained());

        STD_INSIST(items[0].content.w == 13.0f && items[0].content.h == 7.0f);
        STD_INSIST(items[1].content.w == 29.0f && items[1].content.h == 3.0f);
    }

    STD_TEST(EmptyLineIsEmpty) {
        const cx::Size empty = cx::flexMeasure(nullptr, 0, cx::unconstrained());
        STD_INSIST(empty.w == 0.0f && empty.h == 0.0f);

        cx::FlexItem item{};
        item.content = cx::Size{5.0f, 5.0f};
        cx::flexArrange(nullptr, 0, cx::Rect{1.0f, 2.0f, 3.0f, 4.0f}, cx::Size{3.0f, 4.0f});
        STD_INSIST(item.size.w == 0.0f && item.offset.x == 0.0f);
    }

    // ---- grow / shrink ----------------------------------------------------

    STD_TEST(GrowIsProportionalToFactors) {
        cx::FlexItem items[3]{};
        const f32 grows[3] = {1.0f, 2.0f, 0.0f};

        for (u32 i = 0; i < 3; ++i) {
            items[i].content = cx::Size{10.0f, 10.0f};
            items[i].style.basis = 10.0f;
            items[i].style.grow = grows[i];
            items[i].style.shrink = 0.0f;
        }

        cx::flexMeasure(items, 3, cx::unconstrained());
        cx::flexArrange(items, 3, cx::Rect{0.0f, 0.0f, 70.0f, 10.0f}, cx::Size{70.0f, 10.0f});

        STD_INSIST(absF32(items[0].size.w - (10.0f + 40.0f / 3.0f)) < 0.001f);
        STD_INSIST(absF32(items[1].size.w - (10.0f + 80.0f / 3.0f)) < 0.001f);
        STD_INSIST(items[2].size.w == 10.0f);
        STD_INSIST(absF32(items[0].size.w + items[1].size.w + items[2].size.w - 70.0f) < 0.01f);
    }

    STD_TEST(GrowRedistributesAroundMax) {
        cx::FlexItem items[2]{};

        for (u32 i = 0; i < 2; ++i) {
            items[i].content = cx::Size{10.0f, 10.0f};
            items[i].style.basis = 10.0f;
            items[i].style.grow = 1.0f;
            items[i].style.shrink = 0.0f;
        }
        items[0].style.maxWidth = 15.0f;

        cx::flexMeasure(items, 2, cx::unconstrained());
        cx::flexArrange(items, 2, cx::Rect{0.0f, 0.0f, 40.0f, 10.0f}, cx::Size{40.0f, 10.0f});

        STD_INSIST(items[0].size.w == 15.0f);
        STD_INSIST(items[1].size.w == 25.0f);
        STD_INSIST(items[0].size.w + items[1].size.w == 40.0f);
    }

    STD_TEST(GrowZeroKeepsTheBasis) {
        cx::FlexItem items[2]{};
        items[0].content = cx::Size{10.0f, 10.0f};
        items[0].style.basis = 17.0f;
        items[0].style.grow = 0.0f;
        items[0].style.shrink = 0.0f;
        items[1].style = items[0].style;
        items[1].style.grow = 1.0f;

        cx::flexMeasure(items, 2, cx::unconstrained());
        cx::flexArrange(items, 2, cx::Rect{0.0f, 0.0f, 70.0f, 10.0f}, cx::Size{70.0f, 10.0f});

        STD_INSIST(items[0].size.w == 17.0f);
        STD_INSIST(items[1].size.w == 53.0f);
    }

    STD_TEST(ShrinkIsProportionalToWeight) {
        cx::FlexItem items[3]{};
        const f32 bases[3] = {40.0f, 20.0f, 20.0f};

        for (u32 i = 0; i < 3; ++i) {
            items[i].content = cx::Size{bases[i], 10.0f};
            items[i].style.basis = bases[i];
            items[i].style.shrink = 1.0f;
        }

        cx::flexMeasure(items, 3, cx::unconstrained());
        cx::flexArrange(items, 3, cx::Rect{0.0f, 0.0f, 40.0f, 10.0f}, cx::Size{40.0f, 10.0f});

        STD_INSIST(absF32(items[0].size.w - 20.0f) < 0.001f);
        STD_INSIST(absF32(items[1].size.w - 10.0f) < 0.001f);
        STD_INSIST(absF32(items[2].size.w - 10.0f) < 0.001f);
        STD_INSIST(absF32(items[0].size.w + items[1].size.w + items[2].size.w - 40.0f) < 0.01f);
    }

    STD_TEST(ShrinkStopsAtMinAndKeepsShrinkingOthers) {
        cx::FlexItem items[2]{};

        for (u32 i = 0; i < 2; ++i) {
            items[i].content = cx::Size{50.0f, 10.0f};
            items[i].style.basis = 50.0f;
            items[i].style.shrink = 1.0f;
        }
        items[0].style.minWidth = 40.0f;

        cx::flexMeasure(items, 2, cx::unconstrained());
        cx::flexArrange(items, 2, cx::Rect{0.0f, 0.0f, 60.0f, 10.0f}, cx::Size{60.0f, 10.0f});

        STD_INSIST(items[0].size.w == 40.0f);
        STD_INSIST(items[1].size.w == 20.0f);
        STD_INSIST(items[0].size.w + items[1].size.w == 60.0f);
    }

    // ---- gap / justify / align -------------------------------------------

    STD_TEST(GapAppearsOnlyBetweenItems) {
        cx::FlexItem items[3]{};

        for (u32 i = 0; i < 3; ++i) {
            items[i].content = cx::Size{10.0f, 10.0f};
            items[i].style.gap = 10.0f;
            items[i].style.grow = 0.0f;
            items[i].style.shrink = 0.0f;
        }

        STD_INSIST(cx::flexMeasure(items, 3, cx::unconstrained()).w == 50.0f);

        cx::flexArrange(items, 3, cx::Rect{0.0f, 0.0f, 50.0f, 10.0f}, cx::Size{50.0f, 10.0f});

        STD_INSIST(items[0].offset.x == 0.0f);
        STD_INSIST(items[1].offset.x == 20.0f);
        STD_INSIST(items[2].offset.x == 40.0f);
        STD_INSIST(items[0].offset.x + items[0].size.w == 10.0f);
        STD_INSIST(items[2].offset.x + items[2].size.w == 50.0f);
    }

    STD_TEST(JustifyPlacesTheLeftover) {
        cx::FlexItem items[2]{};

        for (u32 i = 0; i < 2; ++i) {
            items[i].content = cx::Size{20.0f, 10.0f};
            items[i].style.grow = 0.0f;
            items[i].style.shrink = 0.0f;
        }

        const cx::FlexJustify modes[4] = {cx::FlexJustify::Start, cx::FlexJustify::Center, cx::FlexJustify::End, cx::FlexJustify::SpaceBetween};
        const f32 starts[4][2] = {{0.0f, 20.0f}, {30.0f, 50.0f}, {60.0f, 80.0f}, {0.0f, 80.0f}};

        for (u32 mode = 0; mode < 4; ++mode) {
            items[0].style.justify = modes[mode];
            items[1].style.justify = modes[mode];
            cx::flexArrange(items, 2, cx::Rect{0.0f, 0.0f, 100.0f, 10.0f}, cx::Size{100.0f, 10.0f});

            STD_INSIST(absF32(items[0].offset.x - starts[mode][0]) < 0.001f);
            STD_INSIST(absF32(items[1].offset.x - starts[mode][1]) < 0.001f);
        }

        // A gap is still reserved first; SpaceBetween only distributes the
        // leftover after it.
        items[0].style.gap = 5.0f;
        items[0].style.justify = cx::FlexJustify::SpaceBetween;
        items[1].style.justify = cx::FlexJustify::SpaceBetween;
        cx::flexArrange(items, 2, cx::Rect{0.0f, 0.0f, 100.0f, 10.0f}, cx::Size{100.0f, 10.0f});

        STD_INSIST(items[0].offset.x == 0.0f);
        STD_INSIST(items[1].offset.x == 80.0f);
    }

    STD_TEST(AlignPositionsAndStretch) {
        cx::FlexItem items[2]{};
        items[0].content = cx::Size{10.0f, 20.0f};
        items[1].content = cx::Size{10.0f, 40.0f};

        for (u32 i = 0; i < 2; ++i) {
            items[i].style.grow = 0.0f;
            items[i].style.shrink = 0.0f;
        }

        const cx::FlexAlign modes[4] = {cx::FlexAlign::Start, cx::FlexAlign::Center, cx::FlexAlign::End, cx::FlexAlign::Stretch};
        const f32 ys[4][2] = {{0.0f, 0.0f}, {40.0f, 30.0f}, {80.0f, 60.0f}, {0.0f, 0.0f}};
        const f32 heights[4][2] = {{20.0f, 40.0f}, {20.0f, 40.0f}, {20.0f, 40.0f}, {100.0f, 100.0f}};

        for (u32 mode = 0; mode < 4; ++mode) {
            for (u32 i = 0; i < 2; ++i) {
                items[i].style.align = modes[mode];
            }
            cx::flexArrange(items, 2, cx::Rect{0.0f, 0.0f, 100.0f, 100.0f}, cx::Size{100.0f, 100.0f});

            STD_INSIST(absF32(items[0].offset.y - ys[mode][0]) < 0.001f);
            STD_INSIST(absF32(items[1].offset.y - ys[mode][1]) < 0.001f);
            STD_INSIST(absF32(items[0].size.h - heights[mode][0]) < 0.001f);
            STD_INSIST(absF32(items[1].size.h - heights[mode][1]) < 0.001f);
        }
    }

    STD_TEST(StretchHonoursMaxAndOversizedItemsStayInside) {
        cx::FlexItem item{};
        item.content = cx::Size{10.0f, 20.0f};
        item.style.maxHeight = 30.0f;
        item.style.align = cx::FlexAlign::Stretch;
        item.style.grow = 0.0f;
        item.style.shrink = 0.0f;

        cx::flexArrange(&item, 1, cx::Rect{0.0f, 0.0f, 100.0f, 100.0f}, cx::Size{100.0f, 100.0f});
        STD_INSIST(item.size.h == 30.0f);
        STD_INSIST(item.offset.y == 0.0f);

        // A cross size larger than the container still starts at the content
        // origin instead of moving to a negative offset.
        item.content = cx::Size{10.0f, 40.0f};
        item.style.maxHeight = cx::unboundedSize;
        item.style.align = cx::FlexAlign::End;
        cx::flexArrange(&item, 1, cx::Rect{0.0f, 0.0f, 100.0f, 10.0f}, cx::Size{100.0f, 10.0f});
        STD_INSIST(item.size.h == 40.0f);
        STD_INSIST(item.offset.y == 0.0f);
    }

    STD_TEST(ArrangeAddsContentOriginAndIsIdempotent) {
        cx::FlexItem item{};
        item.content = cx::Size{30.0f, 40.0f};
        item.style.grow = 0.0f;
        item.style.shrink = 0.0f;
        item.style.align = cx::FlexAlign::End;
        item.style.justify = cx::FlexJustify::End;

        const cx::Rect content{10.0f, 20.0f, 200.0f, 100.0f};
        const cx::Size container{200.0f, 100.0f};

        cx::flexArrange(&item, 1, content, container);

        STD_INSIST(item.offset.x == 180.0f);
        STD_INSIST(item.offset.y == 80.0f);
        STD_INSIST(item.size.w == 30.0f);
        STD_INSIST(item.size.h == 40.0f);

        const Snapshot first = snapshot(&item, 1);
        cx::flexArrange(&item, 1, content, container);
        STD_INSIST(unchanged(first, &item, 1));
        STD_INSIST(item.content.w == 30.0f && item.content.h == 40.0f);
    }

    // ---- symmetry ---------------------------------------------------------

    STD_TEST(RowAndColumnAreSymmetric) {
        const u32 seeds[] = {5u, 61u, 808u, 90210u};

        for (u32 seed : seeds) {
            Rng rng(seed);
            const u32 count = 1 + rng.below(5);

            cx::FlexItem row[5]{};
            cx::FlexItem column[5]{};

            for (u32 i = 0; i < count; ++i) {
                row[i] = randomItem(rng, cx::FlexAxis::Row);
                row[i].size = cx::Size{0.0f, 0.0f};
                row[i].offset = cx::Point{0.0f, 0.0f};

                column[i] = row[i];
                column[i].style.axis = cx::FlexAxis::Column;
                column[i].style.minWidth = row[i].style.minHeight;
                column[i].style.minHeight = row[i].style.minWidth;
                column[i].style.maxWidth = row[i].style.maxHeight;
                column[i].style.maxHeight = row[i].style.maxWidth;
                column[i].content = cx::Size{row[i].content.h, row[i].content.w};
            }

            const cx::Constraints rowConstraints{rng.range(0.0f, 300.0f), rng.range(0.0f, 300.0f)};
            const cx::Constraints columnConstraints{rowConstraints.maxHeight, rowConstraints.maxWidth};

            const cx::Size rowNatural = cx::flexMeasure(row, count, rowConstraints);
            const cx::Size columnNatural = cx::flexMeasure(column, count, columnConstraints);
            STD_INSIST(rowNatural.w == columnNatural.h);
            STD_INSIST(rowNatural.h == columnNatural.w);

            const f32 width = rng.range(0.0f, 250.0f);
            const f32 height = rng.range(0.0f, 250.0f);
            const cx::Rect rowContent{3.0f, 5.0f, width, height};
            const cx::Rect columnContent{5.0f, 3.0f, height, width};

            cx::flexArrange(row, count, rowContent, cx::Size{width, height});
            cx::flexArrange(column, count, columnContent, cx::Size{height, width});

            for (u32 i = 0; i < count; ++i) {
                STD_INSIST(row[i].size.w == column[i].size.h);
                STD_INSIST(row[i].size.h == column[i].size.w);
                STD_INSIST(row[i].offset.x == column[i].offset.y);
                STD_INSIST(row[i].offset.y == column[i].offset.x);
            }
        }
    }

    // ---- randomized invariants -------------------------------------------

    STD_TEST(RandomMeasureRespectsBoundsAndConstraints) {
        const u32 seeds[] = {1u, 17u, 4242u};

        for (u32 seed : seeds) {
            Rng rng(seed);

            for (u32 iteration = 0; iteration < 150; ++iteration) {
                const cx::FlexAxis axis = rng.coin() ? cx::FlexAxis::Row : cx::FlexAxis::Column;
                const u32 count = 1 + rng.below(5);
                cx::FlexItem items[5]{};

                for (u32 i = 0; i < count; ++i) {
                    items[i] = randomItem(rng, axis);
                }

                const cx::Constraints constraints{rng.range(0.0f, 300.0f), rng.range(0.0f, 300.0f)};
                const cx::Size container = cx::flexMeasure(items, count, constraints);

                STD_INSIST(finiteNonNegative(container.w));
                STD_INSIST(finiteNonNegative(container.h));
                STD_INSIST(container.w <= constraints.maxWidth + 0.001f);
                STD_INSIST(container.h <= constraints.maxHeight + 0.001f);

                for (u32 i = 0; i < count; ++i) {
                    const f32 main = mainSize(items[i], axis);
                    const f32 cross = crossSize(items[i], axis);

                    STD_INSIST(finiteNonNegative(main));
                    STD_INSIST(finiteNonNegative(cross));
                    STD_INSIST(main >= mainMin(items[i], axis) - 0.001f);
                    STD_INSIST(main <= mainMax(items[i], axis) + 0.001f);
                    STD_INSIST(cross >= crossMin(items[i], axis) - 0.001f);
                    STD_INSIST(cross <= crossMax(items[i], axis) + 0.001f);
                    STD_INSIST(absF32(main - naturalMain(items[i], axis)) < 0.001f);
                    STD_INSIST(absF32(cross - naturalCross(items[i], axis)) < 0.001f);
                }
            }
        }
    }

    STD_TEST(RandomArrangeRespectsBoundsAndIsIdempotent) {
        const u32 seeds[] = {2u, 33u, 5150u};

        for (u32 seed : seeds) {
            Rng rng(seed);

            for (u32 iteration = 0; iteration < 150; ++iteration) {
                const cx::FlexAxis axis = rng.coin() ? cx::FlexAxis::Row : cx::FlexAxis::Column;
                const u32 count = 1 + rng.below(5);
                cx::FlexItem items[5]{};

                for (u32 i = 0; i < count; ++i) {
                    items[i] = randomItem(rng, axis);
                }

                const cx::Size natural = cx::flexMeasure(items, count, cx::unconstrained());
                const cx::Size container{rng.range(0.0f, natural.w * 1.5f + 10.0f), rng.range(0.0f, natural.h * 1.5f + 10.0f)};
                const cx::Rect content{rng.range(-20.0f, 20.0f), rng.range(-20.0f, 20.0f), container.w, container.h};

                cx::flexArrange(items, count, content, container);

                const f32 containerCross = axis == cx::FlexAxis::Row ? container.h : container.w;
                f32 lineCross = containerCross;

                for (u32 i = 0; i < count; ++i) {
                    if (naturalCross(items[i], axis) > lineCross) {
                        lineCross = naturalCross(items[i], axis);
                    }
                }

                for (u32 i = 0; i < count; ++i) {
                    const f32 main = mainSize(items[i], axis);
                    const f32 cross = crossSize(items[i], axis);

                    STD_INSIST(finiteNonNegative(main));
                    STD_INSIST(finiteNonNegative(cross));
                    STD_INSIST(main >= mainMin(items[i], axis) - 0.001f);
                    STD_INSIST(main <= mainMax(items[i], axis) + 0.001f);
                    STD_INSIST(cross >= crossMin(items[i], axis) - 0.001f);
                    STD_INSIST(cross <= crossMax(items[i], axis) + 0.001f);
                    STD_INSIST(cross <= lineCross + 0.001f);
                    STD_INSIST(finiteAny(items[i].offset.x));
                    STD_INSIST(finiteAny(items[i].offset.y));

                    const f32 mainOffset = axis == cx::FlexAxis::Row ? items[i].offset.x - content.x : items[i].offset.y - content.y;
                    const f32 crossOffset = axis == cx::FlexAxis::Row ? items[i].offset.y - content.y : items[i].offset.x - content.x;
                    STD_INSIST(mainOffset >= -0.001f);
                    STD_INSIST(crossOffset >= -0.001f);
                }

                const Snapshot first = snapshot(items, count);
                cx::flexArrange(items, count, content, container);
                STD_INSIST(unchanged(first, items, count));
            }
        }
    }

    STD_TEST(RandomShrinkableLineFitsItsContainer) {
        const u32 seeds[] = {3u, 91u, 7777u};

        for (u32 seed : seeds) {
            Rng rng(seed);

            for (u32 iteration = 0; iteration < 100; ++iteration) {
                const cx::FlexAxis axis = rng.coin() ? cx::FlexAxis::Row : cx::FlexAxis::Column;
                const u32 count = 2 + rng.below(4);
                cx::FlexItem items[5]{};
                f32 basisSum = 0.0f;

                for (u32 i = 0; i < count; ++i) {
                    items[i].content = cx::Size{rng.range(1.0f, 60.0f), rng.range(1.0f, 60.0f)};
                    items[i].style.axis = axis;
                    items[i].style.basis = rng.range(1.0f, 50.0f);
                    items[i].style.grow = 0.0f;
                    items[i].style.shrink = 1.0f;
                    items[i].style.gap = rng.range(0.0f, 5.0f);
                    items[i].style.align = static_cast<cx::FlexAlign>(rng.below(4));
                    items[i].style.justify = static_cast<cx::FlexJustify>(rng.below(4));
                    basisSum += items[i].style.basis;
                }

                const f32 gap = items[0].style.gap;
                const f32 gapTotal = gap * static_cast<f32>(count - 1);
                const f32 total = basisSum + gapTotal;
                const f32 containerMain = rng.range(gapTotal, total);
                const cx::Size container = axisBox(containerMain, 60.0f, axis);

                cx::flexMeasure(items, count, cx::unconstrained());
                cx::flexArrange(items, count, cx::Rect{0.0f, 0.0f, container.w, container.h}, container);

                f32 used = gapTotal;

                for (u32 i = 0; i < count; ++i) {
                    used += mainSize(items[i], axis);
                }

                STD_INSIST(used <= containerMain + 0.01f);
                STD_INSIST(used >= containerMain - 0.01f);
            }
        }
    }

    STD_TEST(RandomGrowFillsTheFreeSpace) {
        const u32 seeds[] = {4u, 123u, 6060u};

        for (u32 seed : seeds) {
            Rng rng(seed);

            for (u32 iteration = 0; iteration < 100; ++iteration) {
                const cx::FlexAxis axis = rng.coin() ? cx::FlexAxis::Row : cx::FlexAxis::Column;
                const u32 count = 2 + rng.below(4);
                cx::FlexItem items[5]{};
                f32 basisSum = 0.0f;
                f32 totalGrow = 0.0f;

                for (u32 i = 0; i < count; ++i) {
                    items[i].content = cx::Size{rng.range(4.0f, 60.0f), rng.range(4.0f, 60.0f)};
                    items[i].style.axis = axis;
                    items[i].style.basis = rng.range(4.0f, 40.0f);
                    items[i].style.grow = i == 0 ? 1.0f : rng.range(0.0f, 3.0f);
                    items[i].style.shrink = 0.0f;
                    items[i].style.gap = rng.range(0.0f, 3.0f);
                    items[i].style.align = static_cast<cx::FlexAlign>(rng.below(4));
                    items[i].style.justify = static_cast<cx::FlexJustify>(rng.below(4));
                    basisSum += items[i].style.basis;
                    totalGrow += items[i].style.grow;
                }

                const f32 gap = items[0].style.gap;
                const f32 gapTotal = gap * static_cast<f32>(count - 1);
                const f32 free = rng.range(0.5f, 80.0f);
                const f32 containerMain = basisSum + gapTotal + free;
                const cx::Size container = axisBox(containerMain, 60.0f, axis);

                cx::flexMeasure(items, count, cx::unconstrained());
                cx::flexArrange(items, count, cx::Rect{0.0f, 0.0f, container.w, container.h}, container);

                f32 used = gapTotal;

                for (u32 i = 0; i < count; ++i) {
                    used += mainSize(items[i], axis);
                }

                STD_INSIST(absF32(used - containerMain) < 0.01f);

                for (u32 i = 0; i < count; ++i) {
                    const f32 basis = items[i].style.basis;

                    if (items[i].style.grow == 0.0f) {
                        STD_INSIST(mainSize(items[i], axis) == basis);
                    } else {
                        const f32 expected = basis + free * (items[i].style.grow / totalGrow);
                        STD_INSIST(absF32(mainSize(items[i], axis) - expected) < 0.01f);
                    }
                }
            }
        }
    }

    STD_TEST(RandomShrinkIsProportional) {
        const u32 seeds[] = {6u, 515u, 8080u};

        for (u32 seed : seeds) {
            Rng rng(seed);

            for (u32 iteration = 0; iteration < 100; ++iteration) {
                const cx::FlexAxis axis = rng.coin() ? cx::FlexAxis::Row : cx::FlexAxis::Column;
                const u32 count = 2 + rng.below(4);
                const f32 shrink = rng.range(0.5f, 2.0f);
                cx::FlexItem items[5]{};
                f32 basisSum = 0.0f;

                for (u32 i = 0; i < count; ++i) {
                    items[i].content = cx::Size{rng.range(1.0f, 60.0f), rng.range(1.0f, 60.0f)};
                    items[i].style.axis = axis;
                    items[i].style.basis = rng.range(5.0f, 40.0f);
                    items[i].style.grow = 0.0f;
                    items[i].style.shrink = shrink;
                    items[i].style.gap = rng.range(0.0f, 2.0f);
                    items[i].style.align = static_cast<cx::FlexAlign>(rng.below(4));
                    items[i].style.justify = static_cast<cx::FlexJustify>(rng.below(4));
                    basisSum += items[i].style.basis;
                }

                const f32 gapTotal = items[0].style.gap * static_cast<f32>(count - 1);
                const f32 deficit = rng.range(1.0f, basisSum - 1.0f);
                const f32 containerMain = basisSum + gapTotal - deficit;
                const cx::Size container = axisBox(containerMain, 60.0f, axis);

                cx::flexMeasure(items, count, cx::unconstrained());
                cx::flexArrange(items, count, cx::Rect{0.0f, 0.0f, container.w, container.h}, container);

                f32 used = gapTotal;

                for (u32 i = 0; i < count; ++i) {
                    const f32 expected = items[i].style.basis * (1.0f - deficit / basisSum);
                    STD_INSIST(absF32(mainSize(items[i], axis) - expected) < 0.01f);
                    used += mainSize(items[i], axis);
                }

                STD_INSIST(absF32(used - containerMain) < 0.01f);
            }
        }
    }

    STD_TEST(RandomLayoutIsDeterministic) {
        const u32 seeds[] = {7u, 2048u, 65535u};

        for (u32 seed : seeds) {
            Scenario a = randomScenario(seed);
            Scenario b = randomScenario(seed);

            const cx::Size measuredA = cx::flexMeasure(a.items, a.count, cx::unconstrained());
            const cx::Size measuredB = cx::flexMeasure(b.items, b.count, cx::unconstrained());

            STD_INSIST(measuredA.w == measuredB.w && measuredA.h == measuredB.h);

            cx::flexArrange(a.items, a.count, a.content, a.container);
            cx::flexArrange(b.items, b.count, b.content, b.container);

            for (u32 i = 0; i < a.count; ++i) {
                STD_INSIST(a.items[i].size.w == b.items[i].size.w);
                STD_INSIST(a.items[i].size.h == b.items[i].size.h);
                STD_INSIST(a.items[i].offset.x == b.items[i].offset.x);
                STD_INSIST(a.items[i].offset.y == b.items[i].offset.y);
            }
        }
    }

    STD_TEST(NonFiniteInputsAreClamped) {
        cx::FlexItem items[2]{};
        items[0].content = cx::Size{__builtin_nanf(""), __builtin_inff()};
        items[0].style.gap = __builtin_nanf("");
        items[0].style.grow = __builtin_inff();
        items[0].style.shrink = __builtin_nanf("");
        items[0].style.basis = __builtin_nanf("");
        items[0].style.minWidth = __builtin_nanf("");
        items[0].style.maxWidth = __builtin_nanf("");
        items[0].style.minHeight = -__builtin_inff();
        items[0].style.maxHeight = __builtin_inff();
        items[1] = items[0];

        const cx::Size container = cx::flexMeasure(items, 2, cx::Constraints{__builtin_nanf(""), __builtin_inff()});

        STD_INSIST(finiteNonNegative(container.w));
        STD_INSIST(finiteNonNegative(container.h));
        STD_INSIST(container.w == 0.0f);
        STD_INSIST(container.h <= cx::unboundedSize);

        for (u32 i = 0; i < 2; ++i) {
            STD_INSIST(finiteNonNegative(items[i].size.w));
            STD_INSIST(finiteNonNegative(items[i].size.h));
        }

        cx::flexArrange(items, 2, cx::Rect{__builtin_nanf(""), __builtin_inff(), 50.0f, 50.0f}, container);

        for (u32 i = 0; i < 2; ++i) {
            STD_INSIST(finiteNonNegative(items[i].size.w));
            STD_INSIST(finiteNonNegative(items[i].size.h));
            STD_INSIST(finiteAny(items[i].offset.x));
            STD_INSIST(finiteAny(items[i].offset.y));
        }
    }

    // ---- measure cache ----------------------------------------------------

    STD_TEST(MeasureCacheHitReturnsWithoutMeasuring) {
        cx::MeasureCache cache;
        int calls = 0;
        const auto measure = [&calls] {
            ++calls;

            return cx::Size{30.0f, 40.0f};
        };

        STD_INSIST(!cache.hasValue());

        const cx::Size first = cache.get(120.0f, 7, measure);
        STD_INSIST(calls == 1);
        STD_INSIST(first.w == 30.0f && first.h == 40.0f);
        STD_INSIST(cache.hasValue());
        STD_INSIST(cache.hits() == 0);
        STD_INSIST(cache.misses() == 1);

        const cx::Size second = cache.get(120.0f, 7, measure);
        STD_INSIST(calls == 1);
        STD_INSIST(second.w == first.w && second.h == first.h);
        STD_INSIST(cache.hits() == 1);

        // A changed width misses and replaces the entry.
        cache.get(121.0f, 7, measure);
        STD_INSIST(calls == 2);
        STD_INSIST(cache.misses() == 2);

        // A changed version misses even at the same width.
        cache.get(121.0f, 8, measure);
        STD_INSIST(calls == 3);
        STD_INSIST(cache.misses() == 3);

        // ... and the new pair is a hit again.
        cache.get(121.0f, 8, measure);
        STD_INSIST(calls == 3);
        STD_INSIST(cache.hits() == 2);
    }

    STD_TEST(MeasureCacheLookupStoreAndClear) {
        cx::MeasureCache cache;
        cx::Size out{1.0f, 2.0f};

        STD_INSIST(!cache.lookup(10.0f, 1, out));
        STD_INSIST(out.w == 1.0f && out.h == 2.0f);
        STD_INSIST(cache.misses() == 1);

        cache.store(10.0f, 1, cx::Size{5.0f, 6.0f});
        STD_INSIST(cache.hasValue());
        STD_INSIST(cache.width() == 10.0f);
        STD_INSIST(cache.version() == 1);

        STD_INSIST(cache.lookup(10.0f, 1, out));
        STD_INSIST(out.w == 5.0f && out.h == 6.0f);
        STD_INSIST(cache.hits() == 1);

        STD_INSIST(!cache.lookup(10.0f, 2, out));
        STD_INSIST(!cache.lookup(11.0f, 1, out));

        cache.clear();
        STD_INSIST(!cache.hasValue());
        STD_INSIST(!cache.lookup(10.0f, 1, out));
    }

    // ---- View-like caller ------------------------------------------------

    // This test intentionally includes no mol/view header: it proves that the
    // module is usable exactly the way a View's measureContent/arrangeContent
    // would use it. Two columns, the left one grows, the right one is fixed.
    STD_TEST(TwoColumnViewLikeCaller) {
        cx::FlexItem columns[2]{};

        columns[0].style.axis = cx::FlexAxis::Row;
        columns[0].style.grow = 1.0f;
        columns[0].style.basis = cx::autoBasis;
        columns[0].style.align = cx::FlexAlign::Stretch;
        columns[0].content = cx::Size{80.0f, 40.0f};

        columns[1].style = columns[0].style;
        columns[1].style.grow = 0.0f;
        columns[1].style.basis = 60.0f;
        columns[1].content = cx::Size{60.0f, 40.0f};

        const cx::Size measured = cx::flexMeasure(columns, 2, cx::Constraints{200.0f, 100.0f});
        STD_INSIST(measured.w == 140.0f);
        STD_INSIST(measured.h == 40.0f);

        // The caller decides the final box (200 x 100) and hands its origin as
        // the content rectangle; the hand-computed layout below is what a
        // parent would pass to child->arrange().
        const cx::Rect content{10.0f, 20.0f, 200.0f, 100.0f};
        const cx::Size container{content.w, content.h};

        cx::flexArrange(columns, 2, content, container);

        STD_INSIST(columns[0].size.w == 140.0f);
        STD_INSIST(columns[1].size.w == 60.0f);
        STD_INSIST(columns[0].size.h == 100.0f);
        STD_INSIST(columns[1].size.h == 100.0f);

        STD_INSIST(columns[0].offset.x == 10.0f);
        STD_INSIST(columns[0].offset.y == 20.0f);
        STD_INSIST(columns[1].offset.x == 150.0f);
        STD_INSIST(columns[1].offset.y == 20.0f);

        // A View-like caller sets bounds = {offset, size}; the two columns tile
        // the content rectangle exactly.
        STD_INSIST(columns[0].offset.x + columns[0].size.w == columns[1].offset.x);
        STD_INSIST(columns[1].offset.x + columns[1].size.w == content.right());
        STD_INSIST(columns[0].offset.y + columns[0].size.h == content.bottom());
    }
}
