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

    STD_TEST(NinthDisjointRectCollapsesWithOverflow) {
        cx::Damage damage;

        // Nine disjoint 10x10 rects with a 10px gap: none merges.
        for (u32 i = 0; i < 9; ++i) {
            damage.add(box(static_cast<cx::f32>(i) * 20.0f, 0.0f, 10.0f, 10.0f));
        }

        STD_INSIST(damage.overflow() == 1);
        STD_INSIST(damage.count() == 1);
        STD_INSIST(sameRect(damage.rects()[0], box(0.0f, 0.0f, 170.0f, 10.0f)));
        STD_INSIST(sameRect(damage.bounds(), box(0.0f, 0.0f, 170.0f, 10.0f)));

        // Covered by the collapsed bounds: no new rect, no extra overflow.
        damage.add(box(40.0f, 0.0f, 10.0f, 10.0f));
        STD_INSIST(damage.overflow() == 1);
        STD_INSIST(damage.count() == 1);

        damage.clear();
        STD_INSIST(damage.overflow() == 0);
        STD_INSIST(damage.count() == 0);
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
