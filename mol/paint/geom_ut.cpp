#include <mol/paint/geom.h>

#include <std/tst/ut.h>

using namespace stl;

static_assert(cx::isEmpty(cx::Rect{0, 0, 0, 10}));
static_assert(cx::Rect{0, 0, 10, 10}.right() == 10.0f);
static_assert(cx::rgb(1, 2, 3) == cx::rgba(1, 2, 3, 255));

STD_TEST_SUITE(PaintGeom) {
    STD_TEST(RectEdges) {
        cx::Rect rect{10, 20, 30, 40};
        STD_INSIST(rect.right() == 40.0f);
        STD_INSIST(rect.bottom() == 60.0f);
        STD_INSIST(rect.center().x == 25.0f);
        STD_INSIST(rect.center().y == 40.0f);
    }

    STD_TEST(RectContainsIsHalfOpen) {
        cx::Rect rect{10, 20, 30, 40};
        STD_INSIST(rect.contains(cx::Point{10, 20}));
        STD_INSIST(rect.contains(cx::Point{39.5f, 59.5f}));
        STD_INSIST(!rect.contains(cx::Point{40, 30}));
        STD_INSIST(!rect.contains(cx::Point{20, 60}));
        STD_INSIST(!rect.contains(cx::Point{9.5f, 30}));
    }

    STD_TEST(RectInsetDoesNotClamp) {
        cx::Rect rect{0, 0, 100, 50};
        cx::Rect inner = rect.inset(10);
        STD_INSIST(inner.x == 10.0f);
        STD_INSIST(inner.y == 10.0f);
        STD_INSIST(inner.w == 80.0f);
        STD_INSIST(inner.h == 30.0f);
        STD_INSIST(!cx::isEmpty(inner));
        STD_INSIST(cx::isEmpty(rect.inset(30)));
    }

    STD_TEST(UniteIsBoundingBox) {
        cx::Rect a{0, 0, 10, 10};
        cx::Rect b{20, 20, 10, 10};
        cx::Rect both = cx::unite(a, b);
        STD_INSIST(both.x == 0.0f);
        STD_INSIST(both.y == 0.0f);
        STD_INSIST(both.w == 30.0f);
        STD_INSIST(both.h == 30.0f);

        cx::Rect empty{5, 5, -2, -2};
        cx::Rect ignoredEmpty = cx::unite(a, empty);
        STD_INSIST(ignoredEmpty.x == a.x);
        STD_INSIST(ignoredEmpty.y == a.y);
        STD_INSIST(ignoredEmpty.w == a.w);
        STD_INSIST(ignoredEmpty.h == a.h);
        cx::Rect ignoredFirst = cx::unite(empty, a);
        STD_INSIST(ignoredFirst.x == a.x);
        STD_INSIST(ignoredFirst.y == a.y);
        STD_INSIST(ignoredFirst.w == a.w);
        STD_INSIST(ignoredFirst.h == a.h);
    }

    STD_TEST(IntersectOverlapAndDisjoint) {
        cx::Rect a{0, 0, 10, 10};
        cx::Rect b{5, 5, 10, 10};
        cx::Rect overlap = cx::intersect(a, b);
        STD_INSIST(overlap.x == 5.0f);
        STD_INSIST(overlap.y == 5.0f);
        STD_INSIST(overlap.w == 5.0f);
        STD_INSIST(overlap.h == 5.0f);

        cx::Rect far{20, 20, 10, 10};
        STD_INSIST(cx::isEmpty(cx::intersect(a, far)));
        STD_INSIST(cx::isEmpty(cx::intersect(a, cx::Rect{10, 0, 5, 5})));
    }

    STD_TEST(ColorHelpers) {
        STD_INSIST(cx::rgb(1, 2, 3) == cx::rgba(1, 2, 3, 255));
        STD_INSIST(cx::withAlpha(cx::rgb(1, 2, 3), 7) == cx::rgba(1, 2, 3, 7));
        STD_INSIST(cx::rgb(1, 2, 3) != cx::rgb(1, 2, 4));
        STD_INSIST(cx::rgba(1, 2, 3, 4) != cx::rgba(1, 2, 3, 5));
    }
}
