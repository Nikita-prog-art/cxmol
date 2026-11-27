// Inline-expectation tests for cx::Damage: bounds, merge rules, canonical
// order, overflow and the shared pixel conversion used by raster and present.

#include <mol/paint/damage.h>

#include <std/tst/ut.h>

using namespace stl;

namespace {
    bool sameRect(cx::Rect l, cx::Rect r) {
        return l.x == r.x && l.y == r.y && l.w == r.w && l.h == r.h;
    }

    cx::Rect box(cx::f32 x, cx::f32 y, cx::f32 w, cx::f32 h) {
        return cx::Rect{x, y, w, h};
    }

    cx::f32 area(cx::Rect rect) {
        return rect.w * rect.h;
    }

    // Total damaged area: the pixel count a consumer leaves untouched is the
    // canvas minus this. Rects are disjoint, so the areas simply add up.
    cx::f32 storedArea(cx::Damage const& damage) {
        cx::f32 total = 0.0f;

        for (u32 i = 0; i < damage.count(); ++i) {
            total += area(damage.rects()[i]);
        }

        return total;
    }

    // True when no stored rect is empty and no two stored rects overlap or
    // touch: raster scissors, GL scissors and present copies blend each pixel
    // at most once exactly because of this.
    bool pairwiseSeparated(cx::Damage const& damage) {
        for (u32 i = 0; i < damage.count(); ++i) {
            const cx::Rect a = damage.rects()[i];

            if (cx::isEmpty(a)) {
                return false;
            }

            for (u32 j = i + 1; j < damage.count(); ++j) {
                const cx::Rect b = damage.rects()[j];

                if (a.x <= b.right() && b.x <= a.right() && a.y <= b.bottom() && b.y <= a.bottom()) {
                    return false;
                }
            }
        }

        return true;
    }

    // Canonical order: y, then x, then extent.
    bool canonicalOrder(cx::Damage const& damage) {
        for (u32 i = 1; i < damage.count(); ++i) {
            const cx::Rect a = damage.rects()[i - 1];
            const cx::Rect b = damage.rects()[i];
            const bool ordered = a.y < b.y || (a.y == b.y && (a.x < b.x || (a.x == b.x && (a.w < b.w || (a.w == b.w && a.h <= b.h)))));

            if (!ordered) {
                return false;
            }
        }

        return true;
    }

    // True when one stored rect completely contains `rect`: the coverage
    // invariant, checked against every rectangle ever added.
    bool covers(cx::Damage const& damage, cx::Rect rect) {
        for (u32 i = 0; i < damage.count(); ++i) {
            const cx::Rect outer = damage.rects()[i];

            if (rect.x >= outer.x && rect.y >= outer.y && rect.right() <= outer.right() && rect.bottom() <= outer.bottom()) {
                return true;
            }
        }

        return false;
    }

    bool hasNan(cx::Rect rect) {
        return __builtin_isnan(rect.x) || __builtin_isnan(rect.y) || __builtin_isnan(rect.w) || __builtin_isnan(rect.h);
    }
}

STD_TEST_SUITE(PaintDamage) {
    STD_TEST(EmptyDamageIgnoresEmptyRects) {
        cx::Damage damage;

        STD_INSIST(damage.empty());
        STD_INSIST(damage.count() == 0);
        STD_INSIST(damage.overflow() == 0);
        STD_INSIST(sameRect(damage.bounds(), cx::Rect{0.0f, 0.0f, 0.0f, 0.0f}));

        damage.add(cx::Rect{0.0f, 0.0f, 0.0f, 0.0f});
        damage.add(cx::Rect{4.0f, 4.0f, -1.0f, 5.0f});
        damage.add(cx::Rect{5.0f, 5.0f, __builtin_nanf(""), 5.0f});

        STD_INSIST(damage.empty());
        STD_INSIST(sameRect(damage.bounds(), cx::Rect{0.0f, 0.0f, 0.0f, 0.0f}));

        // A contained rect adds nothing: the list is a union, not a history.
        damage.add(box(10.0f, 10.0f, 20.0f, 20.0f));
        STD_INSIST(damage.count() == 1);
        damage.add(box(12.0f, 12.0f, 3.0f, 3.0f));
        STD_INSIST(damage.count() == 1);
        STD_INSIST(sameRect(damage.bounds(), box(10.0f, 10.0f, 20.0f, 20.0f)));

        damage.clear();
        STD_INSIST(damage.empty());
        STD_INSIST(damage.overflow() == 0);
        STD_INSIST(sameRect(damage.bounds(), cx::Rect{0.0f, 0.0f, 0.0f, 0.0f}));
    }

    // The list is a fixed-size value: eight rects, bounds and two counters,
    // inline. Refinement must not add a heap member or per-edit growth.
    STD_TEST(FixedSizeValueKeepsEightRectsInline) {
        STD_INSIST(sizeof(cx::Damage) == cx::Damage::maxRects * sizeof(cx::Rect) + sizeof(cx::Rect) + 2 * sizeof(u32));
    }

    STD_TEST(OverlappingAndAdjacentRectsMergeToTheUnion) {
        cx::Damage damage;

        // Overlap: one rect, the bounding union.
        damage.add(box(0.0f, 0.0f, 10.0f, 10.0f));
        damage.add(box(5.0f, 5.0f, 10.0f, 10.0f));
        STD_INSIST(damage.count() == 1);
        STD_INSIST(sameRect(damage.rects()[0], box(0.0f, 0.0f, 15.0f, 15.0f)));
        STD_INSIST(sameRect(damage.bounds(), box(0.0f, 0.0f, 15.0f, 15.0f)));

        // Edge-adjacent: still one rect (a shared edge has no gap to present).
        damage.add(box(15.0f, 0.0f, 5.0f, 10.0f));
        STD_INSIST(damage.count() == 1);
        STD_INSIST(sameRect(damage.rects()[0], box(0.0f, 0.0f, 20.0f, 15.0f)));

        // A bridge rect fuses two separated rects into their union.
        cx::Damage chained;

        chained.add(box(0.0f, 0.0f, 10.0f, 10.0f));
        chained.add(box(20.0f, 0.0f, 10.0f, 10.0f));
        STD_INSIST(chained.count() == 2);
        chained.add(box(10.0f, 0.0f, 10.0f, 10.0f));
        STD_INSIST(chained.count() == 1);
        STD_INSIST(sameRect(chained.rects()[0], box(0.0f, 0.0f, 30.0f, 10.0f)));

        // A corner touch is merged conservatively (the bounding union covers an
        // empty gap: over-damage is always safe).
        cx::Damage corner;

        corner.add(box(0.0f, 0.0f, 10.0f, 10.0f));
        corner.add(box(10.0f, 10.0f, 10.0f, 10.0f));
        STD_INSIST(corner.count() == 1);
        STD_INSIST(sameRect(corner.rects()[0], box(0.0f, 0.0f, 20.0f, 20.0f)));
    }

    STD_TEST(RectsAreSortedByYThenX) {
        cx::Damage damage;

        damage.add(box(50.0f, 10.0f, 10.0f, 10.0f));
        damage.add(box(0.0f, 30.0f, 10.0f, 10.0f));
        damage.add(box(0.0f, 10.0f, 10.0f, 10.0f));

        STD_INSIST(damage.count() == 3);
        STD_INSIST(sameRect(damage.rects()[0], box(0.0f, 10.0f, 10.0f, 10.0f)));
        STD_INSIST(sameRect(damage.rects()[1], box(50.0f, 10.0f, 10.0f, 10.0f)));
        STD_INSIST(sameRect(damage.rects()[2], box(0.0f, 30.0f, 10.0f, 10.0f)));
        STD_INSIST(sameRect(damage.bounds(), box(0.0f, 10.0f, 60.0f, 30.0f)));
    }

    // B12 gate: a ninth disjoint rect evicts the pair whose union adds the
    // least area instead of collapsing the list into bounds(). Bounds stay
    // observable, every registered rect stays covered, and the damaged area is
    // strictly smaller than the old whole-bounds collapse.
    STD_TEST(NinthDisjointRectEvictsCheapestPairNotTheWindow) {
        cx::Damage damage;

        // Nine disjoint 10x10 rects with a 10px gap: none merges.
        for (u32 i = 0; i < 9; ++i) {
            damage.add(box(static_cast<cx::f32>(i) * 20.0f, 0.0f, 10.0f, 10.0f));
        }

        STD_INSIST(damage.overflow() == 1);

        // Acceptance criterion first: the old collapse repainted exactly
        // bounds() (1700 px²); the refined list repaints the nine edits plus one
        // 100 px² gap. This is the assertion the old code fails.
        STD_INSIST(storedArea(damage) < area(damage.bounds()));
        STD_INSIST(storedArea(damage) < 200.0f * 20.0f);

        STD_INSIST(damage.count() == cx::Damage::maxRects);
        STD_INSIST(pairwiseSeparated(damage));
        STD_INSIST(canonicalOrder(damage));

        // Deterministic tie-break: every adjacent pair adds the same 100 px²,
        // so the first pair (x = 0 and x = 20) is the one that merges.
        STD_INSIST(sameRect(damage.rects()[0], box(0.0f, 0.0f, 30.0f, 10.0f)));

        // bounds() still reports the union of everything ever added.
        STD_INSIST(sameRect(damage.bounds(), box(0.0f, 0.0f, 170.0f, 10.0f)));

        // No hole: all nine edits are covered by the remaining rects.
        for (u32 i = 0; i < 9; ++i) {
            STD_INSIST(covers(damage, box(static_cast<cx::f32>(i) * 20.0f, 0.0f, 10.0f, 10.0f)));
        }

        // Covered by an existing rect: no new rect, no extra overflow.
        damage.add(box(40.0f, 0.0f, 10.0f, 10.0f));
        STD_INSIST(damage.overflow() == 1);
        STD_INSIST(damage.count() == cx::Damage::maxRects);

        damage.clear();
        STD_INSIST(damage.overflow() == 0);
        STD_INSIST(damage.count() == 0);
    }

    // A deep edit storm stays bounded, covered and cheaper than a full repaint:
    // forty simultaneous edits of a 320x240 window never damage the window.
    STD_TEST(FortyEditsStayBoundedCoveredAndCheaperThanTheWindow) {
        constexpr cx::f32 width = 320.0f;
        constexpr cx::f32 height = 240.0f;

        cx::Damage damage;
        cx::Rect added[40];

        for (u32 i = 0; i < 40; ++i) {
            const u32 column = i % 8;
            const u32 row = i / 8;
            const cx::Rect rect = box(static_cast<cx::f32>(column) * 40.0f + 2.0f, static_cast<cx::f32>(row) * 48.0f + 3.0f, 12.0f, 9.0f);

            added[i] = rect;
            damage.add(rect);

            STD_INSIST(damage.count() <= cx::Damage::maxRects);
            STD_INSIST(pairwiseSeparated(damage));
            STD_INSIST(canonicalOrder(damage));
            STD_INSIST(storedArea(damage) <= area(damage.bounds()));

            for (u32 k = 0; k <= i; ++k) {
                STD_INSIST(covers(damage, added[k]));
            }
        }

        STD_INSIST(damage.overflow() > 0);
        STD_INSIST(sameRect(damage.bounds(), box(2.0f, 3.0f, 292.0f, 201.0f)));

        // A window-sized repaint would be 76800 px²; the list stays far below.
        STD_INSIST(storedArea(damage) < width * height);

        // The shared pixel conversion keeps that bound and stays disjoint.
        cx::Rect pixels[cx::Damage::maxRects];
        const u32 count = cx::pixelDamage(damage, static_cast<i32>(width), static_cast<i32>(height), pixels);

        STD_INSIST(count <= cx::Damage::maxRects);

        cx::f32 pixelArea = 0.0f;

        for (u32 i = 0; i < count; ++i) {
            pixelArea += area(pixels[i]);

            for (u32 j = i + 1; j < count; ++j) {
                STD_INSIST(pixels[i].x >= pixels[j].right() || pixels[j].x >= pixels[i].right() || pixels[i].y >= pixels[j].bottom() || pixels[j].y >= pixels[i].bottom());
            }
        }

        STD_INSIST(pixelArea < width * height);
    }

    // Property gate: 200 seeded sequences of up to 48 edits each. After every
    // single add the list is bounded, covered, disjoint, canonically ordered,
    // never worse than the old bounds() collapse, and identical for a second
    // Damage fed the same sequence (determinism, bit for bit).
    STD_TEST(SeededSequencesKeepCoverageDisjointnessAndDeterminism) {
        struct Rng {
            u32 state = 0x9e3779b9u;

            u32 next() {
                state = state * 1664525u + 1013904223u;
                return state;
            }

            i32 pick(i32 lo, i32 hi) {
                return lo + static_cast<i32>(next() % static_cast<u32>(hi - lo + 1));
            }
        } rng;

        const cx::f32 nan = __builtin_nanf("");

        for (u32 iteration = 0; iteration < 200; ++iteration) {
            cx::Damage damage;
            cx::Damage twin;
            cx::Rect added[64];
            u32 addedCount = 0;
            cx::Rect expectedBounds{0.0f, 0.0f, 0.0f, 0.0f};
            const u32 edits = 1u + rng.next() % 48u;

            for (u32 k = 0; k < edits; ++k) {
                // A coarse 5 px grid makes touching and overlapping edits
                // common; one add in six is degenerate (empty, negative, NaN).
                cx::Rect rect = box(static_cast<cx::f32>(rng.pick(0, 40) * 5), static_cast<cx::f32>(rng.pick(0, 30) * 5), static_cast<cx::f32>(rng.pick(1, 8) * 5), static_cast<cx::f32>(rng.pick(1, 6) * 5));

                switch (rng.next() % 6u) {
                    case 0:
                        rect.w = 0.0f;
                        break;
                    case 1:
                        rect.h = -5.0f;
                        break;
                    case 2:
                        rect.x = nan;
                        break;
                    case 3:
                        rect.y = nan;
                        break;
                    case 4:
                        rect.w = nan;
                        break;
                    default:
                        break;
                }

                damage.add(rect);
                twin.add(rect);

                if (!cx::isEmpty(rect) && !hasNan(rect)) {
                    added[addedCount] = rect;
                    ++addedCount;
                    expectedBounds = cx::unite(expectedBounds, rect);
                }

                STD_INSIST(damage.count() <= cx::Damage::maxRects);
                STD_INSIST(pairwiseSeparated(damage));
                STD_INSIST(canonicalOrder(damage));
                STD_INSIST(sameRect(damage.bounds(), expectedBounds));
                // Bounded over-damage: the refined list never covers more than
                // the old whole-bounds collapse did.
                STD_INSIST(storedArea(damage) <= area(damage.bounds()));

                for (u32 i = 0; i < addedCount; ++i) {
                    STD_INSIST(covers(damage, added[i]));
                }

                STD_INSIST(damage.count() == twin.count());
                STD_INSIST(damage.overflow() == twin.overflow());
                STD_INSIST(sameRect(damage.bounds(), twin.bounds()));

                for (u32 i = 0; i < damage.count(); ++i) {
                    STD_INSIST(sameRect(damage.rects()[i], twin.rects()[i]));
                }
            }
        }
    }

    // Boundaries: touching rects merge, degenerate and NaN rects are ignored
    // (they must not occupy a slot or corrupt bounds), and a huge rect still
    // clamps to the canvas in the shared pixel conversion.
    STD_TEST(TouchingEmptyAndNanRectsStayBounded) {
        cx::Damage damage;

        damage.add(box(0.0f, 0.0f, 10.0f, 10.0f));
        damage.add(box(10.0f, 0.0f, 10.0f, 10.0f)); // shared edge
        STD_INSIST(damage.count() == 1);
        damage.add(box(20.0f, 10.0f, 10.0f, 10.0f)); // corner touch
        STD_INSIST(damage.count() == 1);
        STD_INSIST(sameRect(damage.rects()[0], box(0.0f, 0.0f, 30.0f, 20.0f)));

        const cx::f32 nan = __builtin_nanf("");
        const cx::Rect ignored[] = {
            box(0.0f, 0.0f, 0.0f, 10.0f),
            box(0.0f, 0.0f, 10.0f, -1.0f),
            box(5.0f, 5.0f, nan, 5.0f),
            box(nan, 5.0f, 5.0f, 5.0f),
            box(5.0f, nan, 5.0f, 5.0f),
            box(5.0f, 5.0f, 5.0f, nan),
        };

        for (const cx::Rect& rect : ignored) {
            damage.add(rect);
        }

        STD_INSIST(damage.count() == 1);
        STD_INSIST(sameRect(damage.bounds(), box(0.0f, 0.0f, 30.0f, 20.0f)));
        STD_INSIST(pairwiseSeparated(damage));
        STD_INSIST(canonicalOrder(damage));

        // A finite but absurdly large rect: whole width, its own height.
        cx::Damage huge;

        huge.add(box(0.0f, 0.0f, 1e30f, 10.0f));

        cx::Rect pixels[cx::Damage::maxRects];

        STD_INSIST(cx::pixelDamage(huge, 32, 16, pixels) == 1);
        STD_INSIST(sameRect(pixels[0], box(0.0f, 0.0f, 32.0f, 10.0f)));

        // The eviction heuristic stays finite and deterministic for huge rects
        // too: nine more of them still leave a bounded, disjoint list.
        for (u32 i = 0; i < 9; ++i) {
            huge.add(box(static_cast<cx::f32>(i) * 3e20f, 20.0f, 1e20f, 5.0f));
        }

        STD_INSIST(huge.count() == cx::Damage::maxRects);
        STD_INSIST(pairwiseSeparated(huge));
        STD_INSIST(canonicalOrder(huge));
        // Ten rects total: the ninth and tenth adds hit the capacity.
        STD_INSIST(huge.overflow() == 2);
    }

    STD_TEST(PixelDamageSnapsOutwardAndClamps) {
        cx::Damage damage;
        cx::Rect rects[cx::Damage::maxRects];

        // Empty damage: no pixel coverage.
        STD_INSIST(cx::pixelDamage(damage, 100, 100, rects) == 0);

        damage.add(box(10.0f, 10.0f, 10.0f, 10.0f));
        STD_INSIST(cx::pixelDamage(damage, 100, 100, rects) == 1);
        STD_INSIST(sameRect(rects[0], box(10.0f, 10.0f, 10.0f, 10.0f)));

        // Fractional edges: every partially covered pixel is included (floor
        // left/top, ceil right/bottom), so a damaged AA edge is redrawn.
        cx::Damage fractional;

        fractional.add(box(9.5f, 9.5f, 10.0f, 10.0f));
        STD_INSIST(cx::pixelDamage(fractional, 100, 100, rects) == 1);
        STD_INSIST(sameRect(rects[0], box(9.0f, 9.0f, 11.0f, 11.0f)));

        // Clamped to the canvas.
        cx::Damage clipped;

        clipped.add(box(95.0f, 95.0f, 10.0f, 10.0f));
        STD_INSIST(cx::pixelDamage(clipped, 100, 100, rects) == 1);
        STD_INSIST(sameRect(rects[0], box(95.0f, 95.0f, 5.0f, 5.0f)));

        cx::Damage outside;

        outside.add(box(200.0f, 200.0f, 10.0f, 10.0f));
        STD_INSIST(cx::pixelDamage(outside, 100, 100, rects) == 0);

        // Two rects closer than one pixel snap to overlapping pixel rects; the
        // conversion unites them so no consumer copies the shared pixel twice.
        cx::Damage near;

        near.add(box(0.0f, 0.0f, 10.2f, 10.0f));
        near.add(box(10.3f, 0.0f, 10.0f, 10.0f));
        STD_INSIST(near.count() == 2);
        const u32 count = cx::pixelDamage(near, 100, 100, rects);
        STD_INSIST(count == 1);
        STD_INSIST(sameRect(rects[0], box(0.0f, 0.0f, 21.0f, 10.0f)));
    }
}
