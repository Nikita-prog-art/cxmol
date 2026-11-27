// Inline-expectation tests for M2 damage tracking in mol/view: invalidate()
// records the invalidated view's window-space bounds, overlapping invalidations
// merge, a dirty paint visits only dirty paths and counts what it pruned, and a
// clean paint resets counters and damage.

#include <mol/paint/damage.h>
#include <mol/paint/draw_list.h>
#include <mol/view/view.h>

#include <std/tst/ut.h>

using namespace stl;

namespace {
    const cx::Color paper = cx::rgb(24, 26, 32);
    const cx::Color ink = cx::rgb(200, 40, 40);

    bool sameRect(cx::Rect l, cx::Rect r) {
        return l.x == r.x && l.y == r.y && l.w == r.w && l.h == r.h;
    }

    bool containsRect(cx::Rect outer, cx::Rect inner) {
        return inner.x >= outer.x && inner.y >= outer.y && inner.right() <= outer.right() && inner.bottom() <= outer.bottom();
    }

    // A leaf with a fixed content size that paints one rectangle and counts its
    // paint() calls. `clickable` makes it invalidate itself on a left press,
    // like a counter button.
    struct Ink: public cx::View {
        cx::Size desired{40.0f, 20.0f};
        cx::Color color = ink;
        bool clickable = false;
        mutable int paints = 0;

        cx::Size measureContent(cx::Constraints constraints) const override {
            return cx::clampSize(desired, constraints);
        }

        void paint(cx::DrawList& out) const override {
            ++paints;
            out.rect(bounds(), color);
        }

        bool onEvent(cx::Event const& event) override {
            if (!clickable || event.type != cx::EventType::MouseDown || event.button != cx::MouseButton::Left) {
                return false;
            }

            invalidate();
            return true;
        }
    };

    // Lays children out left to right at their measured size with `gap` between
    // them, so each child gets a distinct, known rectangle. Children keep their
    // `desired` size; a child with children of its own insets them by `inset`.
    struct Shelf: public cx::View {
        cx::f32 gap = 0.0f;
        cx::f32 inset = 0.0f;
        cx::Color color = paper;

        void paint(cx::DrawList& out) const override {
            out.rect(bounds(), color);
        }

        cx::Size measureContent(cx::Constraints constraints) const override {
            cx::f32 width = 0.0f;
            cx::f32 height = 0.0f;

            for (size_t i = 0; i < childCount(); ++i) {
                const cx::Size size = child(i)->measure(cx::Constraints{constraints.maxWidth, constraints.maxHeight});

                width += size.w;
                if (i + 1 < childCount()) {
                    width += gap;
                }
                if (size.h > height) {
                    height = size.h;
                }
            }

            return cx::clampSize(cx::Size{width, height}, constraints);
        }

        void arrangeContent(cx::Rect content) override {
            cx::f32 x = content.x;

            for (size_t i = 0; i < childCount(); ++i) {
                cx::View* view = child(i);
                const cx::Size size = view->measure(cx::Constraints{content.w, content.h});

                view->arrange(cx::Rect{x, content.y, size.w, size.h});
                x += size.w + gap;
            }
        }
    };

    // A container that sizes every child to its content rectangle, optionally
    // inset, so a parent/child pair has nested-but-different bounds.
    struct Box: public cx::View {
        cx::Size desired{80.0f, 40.0f};
        cx::f32 inset = 0.0f;
        cx::Color color = paper;
        bool clickable = false;
        mutable int paints = 0;

        cx::Size measureContent(cx::Constraints constraints) const override {
            return cx::clampSize(desired, constraints);
        }

        void arrangeContent(cx::Rect content) override {
            for (size_t i = 0; i < childCount(); ++i) {
                child(i)->arrange(content.inset(inset));
            }
        }

        void paint(cx::DrawList& out) const override {
            ++paints;
            out.rect(bounds(), color);
        }

        bool onEvent(cx::Event const& event) override {
            if (!clickable || event.type != cx::EventType::MouseDown || event.button != cx::MouseButton::Left) {
                return false;
            }

            invalidate();
            return true;
        }
    };

    cx::Event mouseDown(cx::Point point) {
        cx::Event event;

        event.type = cx::EventType::MouseDown;
        event.button = cx::MouseButton::Left;
        event.pos = point;

        return event;
    }

    // Warm-up paint: attach+arrange mark the tree dirty and the fallback damage
    // may cover the whole tree, so drop it before the test's own invalidations.
    void settle(cx::ViewRoot& root) {
        cx::DrawList list;

        STD_INSIST(root.paint(list));

        cx::Damage scratch;

        root.takeDamage(scratch);
        STD_INSIST(scratch.empty() == false);
    }
}

STD_TEST_SUITE(MolViewDamage) {
    // A click on a button-like view damages exactly the button's arranged
    // bounds: the label child is inside it, so the union of the repainted
    // subtree is the button rectangle, and the clean sibling subtree is pruned.
    STD_TEST(ClickDamagesExactlyTheButtonBounds) {
        cx::ViewRoot root;
        Shelf shelf;
        Box button;
        Ink label;
        Ink sibling;

        button.desired = cx::Size{80.0f, 40.0f};
        button.inset = 10.0f;
        button.color = cx::rgb(64, 110, 210);
        button.clickable = true;
        label.desired = cx::Size{60.0f, 20.0f};
        sibling.desired = cx::Size{60.0f, 40.0f};
        button.addChild(&label);
        button.setCanFocus(true);
        shelf.addChild(&button);
        shelf.addChild(&sibling);
        root.setRoot(&shelf);
        shelf.arrange(cx::Rect{0.0f, 0.0f, 300.0f, 100.0f});
        settle(root);

        const cx::Rect buttonBounds = button.bounds();
        const cx::Rect labelBounds = label.bounds();

        STD_INSIST(containsRect(buttonBounds, labelBounds));
        STD_INSIST(labelBounds.w > 0.0f && labelBounds.h > 0.0f);

        const u64 framesBefore = root.frame().frames();
        const u64 actionsBefore = root.frame().actionsRun();

        STD_INSIST(root.handle(mouseDown(labelBounds.center())));
        STD_INSIST(root.focused() == &button);
        STD_INSIST(root.frameNeeded());

        // Exactly the button: the label is part of it, the sibling is not.
        STD_INSIST(root.damage().count() == 1);
        STD_INSIST(sameRect(root.damage().rects()[0], buttonBounds));
        STD_INSIST(sameRect(root.damage().bounds(), buttonBounds));
        STD_INSIST(root.damage().overflow() == 0);

        cx::DrawList painted;

        STD_INSIST(root.paint(painted));
        STD_INSIST(root.frame().frames() == framesBefore + 1u);
        STD_INSIST(root.frame().actionsRun() == actionsBefore);

        // The dirty button force-paints its label; the clean sibling subtree is
        // pruned and counted once.
        STD_INSIST(root.drawnNodes() == 2u);
        STD_INSIST(root.skippedNodes() == 1u);
        STD_INSIST(label.paints == 2);
        STD_INSIST(sibling.paints == 1);
        STD_INSIST(painted.size() == 2u);

        // The host consumes the damage and clears it.
        cx::Damage taken;

        root.takeDamage(taken);
        STD_INSIST(root.damage().empty());
        STD_INSIST(taken.count() == 1);
        STD_INSIST(sameRect(taken.rects()[0], buttonBounds));
        STD_INSIST(!root.dirty());
        STD_INSIST(!root.frameNeeded());

        // A clean frame paints nothing, resets the counters and leaves no
        // damage; idle stays 0 frames / 0 actions.
        painted.clear();

        const u64 frames = root.frame().frames();

        STD_INSIST(!root.paint(painted));
        STD_INSIST(painted.empty());
        STD_INSIST(root.drawnNodes() == 0u);
        STD_INSIST(root.skippedNodes() == 0u);
        STD_INSIST(root.damage().empty());
        STD_INSIST(root.frame().frames() == frames);
        STD_INSIST(root.frame().actionsRun() == actionsBefore);
        STD_INSIST(!root.frameNeeded());
        STD_INSIST(root.frame().nextDeadline() == cx::foreverUs);
    }

    // Two invalidations of overlapping views coalesce into the union rectangle.
    STD_TEST(OverlappingInvalidationsMergeToOneRect) {
        cx::ViewRoot root;
        cx::View top;
        Ink first;
        Ink second;

        first.desired = cx::Size{30.0f, 30.0f};
        second.desired = cx::Size{30.0f, 30.0f};
        top.addChild(&first);
        top.addChild(&second);
        root.setRoot(&top);
        top.arrange(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f});

        // Override the default stacked layout with overlapping rectangles.
        first.arrange(cx::Rect{10.0f, 10.0f, 30.0f, 30.0f});
        second.arrange(cx::Rect{20.0f, 20.0f, 30.0f, 30.0f});
        settle(root);

        first.invalidate();
        second.invalidate();

        cx::Damage damage;

        root.takeDamage(damage);
        STD_INSIST(damage.count() == 1);
        STD_INSIST(sameRect(damage.rects()[0], cx::Rect{10.0f, 10.0f, 40.0f, 40.0f}));
        STD_INSIST(sameRect(damage.bounds(), cx::Rect{10.0f, 10.0f, 40.0f, 40.0f}));
    }

    // Nine disjoint invalidations hit the bounded list's capacity; the cheapest
    // pair is merged and overflow() is bumped, but the damage stays local (much
    // smaller than the whole bounds) and every dirty view is still repainted.
    STD_TEST(NineInvalidationsOverflowButStillRepaint) {
        cx::ViewRoot root;
        Shelf shelf;

        shelf.gap = 10.0f;

        Ink cells[9];

        for (u32 i = 0; i < 9; ++i) {
            cells[i].desired = cx::Size{10.0f, 10.0f};
            shelf.addChild(&cells[i]);
        }

        root.setRoot(&shelf);
        shelf.arrange(cx::Rect{0.0f, 0.0f, 200.0f, 20.0f});
        settle(root);

        for (Ink& cell : cells) {
            cell.invalidate();
        }

        cx::Damage damage;

        root.takeDamage(damage);
        STD_INSIST(damage.overflow() == 1);

        cx::f32 storedArea = 0.0f;

        for (u32 i = 0; i < damage.count(); ++i) {
            storedArea += damage.rects()[i].w * damage.rects()[i].h;
        }

        // The old overflow collapsed to bounds() (1700 px²); the refined list is
        // strictly smaller and still far below the 200x20 window.
        STD_INSIST(storedArea < 170.0f * 10.0f);
        STD_INSIST(storedArea < 200.0f * 20.0f);

        STD_INSIST(damage.count() == cx::Damage::maxRects);
        STD_INSIST(sameRect(damage.bounds(), cx::Rect{0.0f, 0.0f, 170.0f, 10.0f}));

        // Coverage: every invalidated cell is inside one damage rect, so a
        // damage-limited present cannot miss a dirty view.
        for (Ink& cell : cells) {
            bool covered = false;

            for (u32 i = 0; i < damage.count(); ++i) {
                covered = covered || containsRect(damage.rects()[i], cell.bounds());
            }

            STD_INSIST(covered);
        }

        cx::DrawList painted;

        STD_INSIST(root.paint(painted));
        STD_INSIST(root.drawnNodes() == 9u);
        STD_INSIST(root.skippedNodes() == 0u);

        for (Ink& cell : cells) {
            STD_INSIST(cell.paints == 2);
        }
    }

    // Damage is recorded in window space: a scrolled ancestor's offset is
    // subtracted, so the host repaints where the view actually appears.
    STD_TEST(InvalidationRecordsWindowSpaceTranslatedBounds) {
        cx::ViewRoot root;
        cx::View scroller;
        Ink sheet;

        sheet.desired = cx::Size{100.0f, 50.0f};
        scroller.setContentSize(cx::Size{100.0f, 200.0f});
        scroller.addChild(&sheet);
        root.setRoot(&scroller);
        scroller.arrange(cx::Rect{10.0f, 20.0f, 100.0f, 50.0f});
        settle(root);

        // Scrolling invalidates the viewport itself; drop that damage so the
        // assertion below sees only the sheet's own rectangle.
        scroller.scrollBy(0.0f, 15.0f);
        STD_INSIST(scroller.scrollOffset().y == 15.0f);

        cx::Damage scrolled;

        root.takeDamage(scrolled);
        STD_INSIST(!scrolled.empty());

        sheet.invalidate();

        cx::Damage damage;

        root.takeDamage(damage);
        STD_INSIST(damage.count() == 1);

        // Stored bounds are still {10, 20, 100, 50}; window space is 15 px up.
        STD_INSIST(sameRect(sheet.bounds(), cx::Rect{10.0f, 20.0f, 100.0f, 50.0f}));
        STD_INSIST(sameRect(damage.rects()[0], cx::Rect{10.0f, 5.0f, 100.0f, 50.0f}));
    }

    // Hover and focus changes damage the views that paint differently, so a
    // tone/focus ring is actually repainted when the tree is dirty.
    STD_TEST(HoverAndFocusDamageTheirViews) {
        cx::ViewRoot root;
        Shelf shelf;
        Ink left;
        Ink right;

        left.clickable = true;
        left.setCanFocus(true);
        shelf.gap = 10.0f;
        shelf.addChild(&left);
        shelf.addChild(&right);
        root.setRoot(&shelf);
        shelf.arrange(cx::Rect{0.0f, 0.0f, 200.0f, 50.0f});
        settle(root);

        cx::Event move;

        move.type = cx::EventType::MouseMove;
        move.pos = left.bounds().center();
        STD_INSIST(root.handle(move));

        cx::Damage hovered;

        root.takeDamage(hovered);
        STD_INSIST(hovered.count() == 1);
        STD_INSIST(sameRect(hovered.rects()[0], left.bounds()));

        STD_INSIST(root.handle(mouseDown(left.bounds().center())));

        cx::Damage clicked;

        root.takeDamage(clicked);
        STD_INSIST(clicked.count() == 1);
        STD_INSIST(sameRect(clicked.rects()[0], left.bounds()));
    }
}
