#include <mol/view/view.h>

#include <std/lib/buffer.h>
#include <std/str/view.h>
#include <std/tst/ut.h>

using namespace stl;

namespace {
    const cx::Color red = cx::rgb(255, 0, 0);
    const cx::Color green = cx::rgb(0, 255, 0);
    const cx::Color blue = cx::rgb(0, 0, 255);

    bool sameRect(cx::Rect l, cx::Rect r) {
        return l.x == r.x && l.y == r.y && l.w == r.w && l.h == r.h;
    }

    bool sameText(const stl::Buffer& got, const stl::Buffer& want) {
        return stl::StringView(got) == stl::StringView(want);
    }

    // A leaf with a fixed desired content size. It paints one filled rectangle
    // over its whole bounds, so the DrawList order proves the paint order.
    struct Brick: public cx::View {
        cx::Size desired{10.0f, 10.0f};
        cx::Color color = red;
        mutable int paints = 0;
        int binds = 0;
        int events = 0;
        mutable int measures = 0;
        bool handlesEvents = false;

        cx::Size measureContent(cx::Constraints constraints) const override {
            ++measures;
            return cx::clampSize(desired, constraints);
        }

        void paint(cx::DrawList& out) const override {
            ++paints;
            out.rect(bounds(), color);
        }

        bool onEvent(cx::Event const&) override {
            ++events;

            if (!handlesEvents) {
                return false;
            }

            invalidate();
            return true;
        }

        void bind() override {
            ++binds;
        }
    };

    // Horizontal container: places its children left to right inside the
    // content rectangle with `gap` between them, each at its measured size.
    struct Row: public cx::View {
        cx::f32 gap = 0.0f;

        cx::Size measureContent(cx::Constraints constraints) const override {
            cx::Size res{0.0f, 0.0f};

            for (size_t i = 0; i < childCount(); ++i) {
                const cx::Size size = child(i)->measure(cx::Constraints{constraints.maxWidth, constraints.maxHeight});
                res.w += size.w;

                if (i != 0) {
                    res.w += gap;
                }
                if (size.h > res.h) {
                    res.h = size.h;
                }
            }

            return cx::clampSize(res, constraints);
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

    // Interactive leaf for the routing tests: it records every hook it sees and
    // can be told to handle (and therefore invalidate on) any of them, so
    // bubbling and frame cost are observable without inspecting internals.
    struct Probe: public cx::View {
        cx::Size desired{20.0f, 20.0f};
        cx::Color color = red;
        mutable int paints = 0;
        int downs = 0;
        int ups = 0;
        int wheelEvents = 0;
        int keyDowns = 0;
        int keyUps = 0;
        int focusChanges = 0;
        bool focusedFlag = false;
        bool handlesDown = false;
        bool handlesWheel = false;
        bool handlesKeys = false;
        cx::Cursor requestedCursor = cx::Cursor::Arrow;

        cx::Size measureContent(cx::Constraints constraints) const override {
            return cx::clampSize(desired, constraints);
        }

        void paint(cx::DrawList& out) const override {
            ++paints;
            out.rect(bounds(), color);
        }

        bool onEvent(cx::Event const& event) override {
            if (event.type == cx::EventType::MouseDown) {
                ++downs;
            } else if (event.type == cx::EventType::MouseUp) {
                ++ups;
            } else {
                return false;
            }

            if (!handlesDown) {
                return false;
            }

            invalidate();
            return true;
        }

        bool onKeyDown(cx::Event const&) override {
            ++keyDowns;

            if (!handlesKeys) {
                return false;
            }

            invalidate();
            return true;
        }

        bool onKeyUp(cx::Event const&) override {
            ++keyUps;

            if (!handlesKeys) {
                return false;
            }

            invalidate();
            return true;
        }

        bool onWheel(cx::Event const&) override {
            ++wheelEvents;

            if (!handlesWheel) {
                return false;
            }

            invalidate();
            return true;
        }

        void onFocusChanged(bool focus) override {
            ++focusChanges;
            focusedFlag = focus;
        }

        cx::Cursor cursor() const override {
            return requestedCursor;
        }
    };

    // Paints once and asserts the frame cost: a change is exactly one frame, a
    // no-op is zero frames and no pending work afterwards.
    void expectPaint(cx::ViewRoot& root, bool want) {
        cx::DrawList list;
        const u64 before = root.frame().frames();
        const bool painted = root.paint(list);

        STD_INSIST(painted == want);
        STD_INSIST(root.frame().frames() == before + (want ? 1u : 0u));
        STD_INSIST(!root.frameNeeded());
    }

    cx::Event mouseEvent(cx::EventType type, cx::Point pos) {
        cx::Event event;

        event.type = type;
        event.pos = pos;
        event.button = cx::MouseButton::Left;

        return event;
    }

    // Counts its own destruction, so a test can prove the root's pool owns the
    // nodes it made.
    struct Pooled: public cx::View {
        int* destroyed = nullptr;

        explicit Pooled(int* counter)
            : destroyed(counter) {
        }

        ~Pooled() override {
            ++*destroyed;
        }
    };

    // Action body that records how many times it ran.
    struct Ticker {
        int* calls = nullptr;

        void operator()() const {
            ++*calls;
        }
    };
}

STD_TEST_SUITE(MolView) {
    STD_TEST(MeasureAddsPaddingAndClamps) {
        cx::View container;
        container.setPadding(5.0f);

        // Even an empty padded container reserves its padding: 5 + 0 + 5.
        STD_INSIST(container.measure(cx::unconstrained()).w == 10.0f);
        STD_INSIST(container.measure(cx::unconstrained()).h == 10.0f);

        Brick wide;
        wide.desired = cx::Size{60.0f, 30.0f};
        Brick narrow;
        narrow.desired = cx::Size{40.0f, 20.0f};
        container.addChild(&narrow);
        container.addChild(&wide);

        // Largest child plus the padding on both sides.
        const cx::Size natural = container.measure(cx::unconstrained());
        STD_INSIST(natural.w == 70.0f);
        STD_INSIST(natural.h == 40.0f);

        // The child sees the box reduced by the padding, and the result is
        // clamped to the constraint.
        const cx::Size cramped = container.measure(cx::Constraints{55.0f, 25.0f});
        STD_INSIST(cramped.w == 55.0f);
        STD_INSIST(cramped.h == 25.0f);

        // A padded leaf reserves its padding too: 40 content + 5 + 5.
        Brick leaf;
        leaf.desired = cx::Size{40.0f, 20.0f};
        leaf.setPadding(5.0f);
        STD_INSIST(leaf.measure(cx::unconstrained()).w == 50.0f);
        STD_INSIST(leaf.measure(cx::unconstrained()).h == 30.0f);
        STD_INSIST(leaf.measure(cx::Constraints{20.0f, 100.0f}).w == 20.0f);
    }

    STD_TEST(ArrangeInsetsPaddingForChildren) {
        cx::View container;
        container.setPadding(5.0f);
        Brick first;
        Brick second;
        container.addChild(&first);
        container.addChild(&second);

        container.arrange(cx::Rect{0.0f, 0.0f, 100.0f, 50.0f});

        const cx::Rect content = container.contentBounds();
        STD_INSIST(sameRect(content, cx::Rect{5.0f, 5.0f, 90.0f, 40.0f}));
        STD_INSIST(sameRect(first.bounds(), content));
        STD_INSIST(sameRect(second.bounds(), content));
        STD_INSIST(container.arranged());
    }

    STD_TEST(CustomLayoutOffsetsChildren) {
        Row row;
        row.setPadding(4.0f);
        row.gap = 6.0f;

        Brick label;
        label.desired = cx::Size{10.0f, 10.0f};
        Brick value;
        value.desired = cx::Size{20.0f, 30.0f};
        row.addChild(&label);
        row.addChild(&value);

        // 10 + 6 + 20 wide, 30 high, plus the padding.
        const cx::Size natural = row.measure(cx::unconstrained());
        STD_INSIST(natural.w == 44.0f);
        STD_INSIST(natural.h == 38.0f);

        row.arrange(cx::Rect{10.0f, 20.0f, 100.0f, 100.0f});

        // content = {14, 24, 92, 92}
        STD_INSIST(sameRect(label.bounds(), cx::Rect{14.0f, 24.0f, 10.0f, 10.0f}));
        STD_INSIST(sameRect(value.bounds(), cx::Rect{30.0f, 24.0f, 20.0f, 30.0f}));
    }

    STD_TEST(ArrangeIsIdempotent) {
        Row row;
        row.gap = 3.0f;
        Brick first;
        first.desired = cx::Size{10.0f, 12.0f};
        Brick second;
        second.desired = cx::Size{17.0f, 9.0f};
        row.addChild(&first);
        row.addChild(&second);

        const cx::Rect frame{1.0f, 2.0f, 200.0f, 100.0f};
        row.arrange(frame);
        const cx::Rect firstOnce = first.bounds();
        const cx::Rect secondOnce = second.bounds();

        row.arrange(frame);
        STD_INSIST(sameRect(first.bounds(), firstOnce));
        STD_INSIST(sameRect(second.bounds(), secondOnce));
        STD_INSIST(sameRect(row.bounds(), frame));
    }

    STD_TEST(PaintAppendsInTreeOrder) {
        Brick parent;
        parent.color = red;
        Brick first;
        first.color = green;
        Brick second;
        second.color = blue;
        parent.addChild(&first);
        parent.addChild(&second);

        cx::ViewRoot root;
        root.setRoot(&parent);
        parent.arrange(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f});

        cx::DrawList painted;
        STD_INSIST(root.paint(painted));

        cx::DrawList expected;
        expected.rect(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f}, red);
        expected.rect(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f}, green);
        expected.rect(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f}, blue);

        stl::Buffer paintedText;
        stl::Buffer expectedText;
        painted.toText(paintedText);
        expected.toText(expectedText);
        STD_INSIST(sameText(paintedText, expectedText));
        STD_INSIST(parent.paints == 1);
        STD_INSIST(first.paints == 1);
        STD_INSIST(second.paints == 1);

        // A clean tree paints nothing at all.
        painted.clear();
        STD_INSIST(!root.paint(painted));
        STD_INSIST(painted.empty());
        STD_INSIST(parent.paints == 1);
        STD_INSIST(second.paints == 1);
    }

    STD_TEST(HitTestHalfOpenAndLastChildOnTop) {
        cx::View parent;
        Brick lower;
        Brick upper;
        Brick outside;
        parent.addChild(&lower);
        parent.addChild(&upper);
        parent.addChild(&outside);

        parent.arrange(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f});

        // Override the default stacking with explicit overlapping rectangles.
        lower.arrange(cx::Rect{10.0f, 10.0f, 50.0f, 50.0f}); // [10, 60) x [10, 60)
        upper.arrange(cx::Rect{30.0f, 30.0f, 50.0f, 50.0f}); // [30, 80) x [30, 80)
        outside.arrange(cx::Rect{120.0f, 0.0f, 10.0f, 10.0f});

        // Overlap: the last child is on top.
        STD_INSIST(parent.hitTest(cx::Point{35.0f, 35.0f}) == &upper);

        // Only the lower child covers this point.
        STD_INSIST(parent.hitTest(cx::Point{15.0f, 15.0f}) == &lower);

        // lower's right edge 60 is excluded, upper still covers 60.
        STD_INSIST(parent.hitTest(cx::Point{60.0f, 40.0f}) == &upper);

        // Right/bottom edges of both children are half-open: the parent wins.
        STD_INSIST(parent.hitTest(cx::Point{80.0f, 40.0f}) == &parent);
        STD_INSIST(parent.hitTest(cx::Point{15.0f, 60.0f}) == &parent);

        // A child outside its parent's bounds is not hittable, and the
        // parent's own right edge is excluded.
        STD_INSIST(parent.hitTest(cx::Point{125.0f, 5.0f}) == nullptr);
        STD_INSIST(parent.hitTest(cx::Point{100.0f, 50.0f}) == nullptr);
    }

    STD_TEST(EventBubblesToParent) {
        Brick parent;
        Brick child;
        parent.addChild(&child);

        cx::ViewRoot root;
        root.setRoot(&parent);
        parent.arrange(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f});

        // Settle the first paint caused by setRoot().
        cx::DrawList painted;
        STD_INSIST(root.paint(painted));
        STD_INSIST(root.frame().frames() == 1);
        STD_INSIST(!root.frameNeeded());

        cx::Event down;
        down.type = cx::EventType::MouseDown;
        down.button = cx::MouseButton::Left;
        down.pos = cx::Point{50.0f, 50.0f};

        // Nobody handles it: the child saw it, then the parent.
        STD_INSIST(!root.handle(down));
        STD_INSIST(child.events == 1);
        STD_INSIST(parent.events == 1);
        STD_INSIST(!root.frameNeeded());

        // The parent now handles it and invalidates itself: one change, one
        // frame, and the bubble stops at the parent.
        parent.handlesEvents = true;
        const u64 changesBefore = root.changedCount();
        STD_INSIST(root.handle(down));
        STD_INSIST(child.events == 2);
        STD_INSIST(parent.events == 2);
        STD_INSIST(root.changedCount() == changesBefore + 1);
        STD_INSIST(root.dirty());
        STD_INSIST(root.frameNeeded());

        cx::DrawList repainted;
        STD_INSIST(root.paint(repainted));
        STD_INSIST(root.frame().frames() == 2);
        STD_INSIST(!root.frameNeeded());

        // A hit outside the tree reaches no view and changes nothing.
        cx::Event miss = down;
        miss.pos = cx::Point{500.0f, 500.0f};
        STD_INSIST(!root.handle(miss));
        STD_INSIST(child.events == 2);
        STD_INSIST(parent.events == 2);
        STD_INSIST(root.changedCount() == changesBefore + 1);
        STD_INSIST(!root.dirty());
        STD_INSIST(!root.frameNeeded());
    }

    STD_TEST(OneFramePerChangeEpoch) {
        cx::ViewRoot root;
        STD_INSIST(!root.dirty());
        STD_INSIST(!root.frameNeeded());
        STD_INSIST(root.changedCount() == 0);
        STD_INSIST(root.root() == nullptr);

        Brick view;
        root.setRoot(&view);
        STD_INSIST(root.root() == &view);
        STD_INSIST(view.root() == &root);
        STD_INSIST(view.parent() == nullptr);
        STD_INSIST(root.changedCount() == 1);
        STD_INSIST(root.dirty());
        STD_INSIST(root.frameNeeded());

        cx::DrawList list;
        STD_INSIST(root.paint(list));
        STD_INSIST(list.size() == 1);
        STD_INSIST(view.paints == 1);
        STD_INSIST(root.frame().frames() == 1);
        STD_INSIST(!root.dirty());
        STD_INSIST(!root.frameNeeded());

        // Five invalidations inside one epoch are one more frame.
        for (int i = 0; i < 5; ++i) {
            view.invalidate();
        }
        STD_INSIST(root.changedCount() == 6);
        STD_INSIST(root.frameNeeded());
        STD_INSIST(root.paint(list));
        STD_INSIST(list.size() == 2);
        STD_INSIST(view.paints == 2);
        STD_INSIST(root.frame().frames() == 2);
        STD_INSIST(!root.frameNeeded());

        // A structural edit is a change too, and still a single frame.
        Brick extra;
        root.root()->addChild(&extra);
        STD_INSIST(root.changedCount() == 7);
        STD_INSIST(extra.root() == &root);
        STD_INSIST(root.frameNeeded());
        STD_INSIST(root.paint(list));
        STD_INSIST(root.frame().frames() == 3);
        STD_INSIST(view.paints == 3);
        STD_INSIST(extra.paints == 1);

        // Clean: no paint, no frame, no counter movement.
        list.clear();
        STD_INSIST(!root.paint(list));
        STD_INSIST(list.empty());
        STD_INSIST(root.frame().frames() == 3);
        STD_INSIST(root.changedCount() == 7);
        STD_INSIST(!root.frameNeeded());
    }

    // A root that dies while attached leaves a latched Frame request behind
    // (View dtor -> forgetRoot()). paint() must consume that request as the
    // epoch's single frame pass without painting or presenting a phantom frame,
    // otherwise the documented host loop spins on frameNeeded() forever.
    STD_TEST(PaintConsumesLatchedFrameAfterRootDied) {
        cx::ViewRoot root;

        {
            Brick view;
            root.setRoot(&view);
            view.invalidate();
            STD_INSIST(root.frameNeeded());
        }

        STD_INSIST(root.root() == nullptr);
        STD_INSIST(root.frameNeeded());
        STD_INSIST(root.frame().frames() == 0u);

        cx::DrawList painted;
        STD_INSIST(!root.paint(painted));
        STD_INSIST(painted.empty());
        STD_INSIST(root.frame().frames() == 1u);
        STD_INSIST(!root.frameNeeded());
        STD_INSIST(!root.dirty());

        // Settled: the host loop sleeps instead of spinning.
        STD_INSIST(!root.paint(painted));
        STD_INSIST(root.frame().frames() == 1u);
    }

    // A post()/schedule() on a clean tree latches Frame work without marking
    // the tree dirty: paint() returns false, runs the action exactly once and
    // leaves frameNeeded() false. Nothing is repainted.
    STD_TEST(PaintConsumesPostedActionOnCleanTree) {
        cx::ViewRoot root;
        Brick view;
        int calls = 0;
        Ticker ticker{&calls};

        root.setRoot(&view);
        cx::DrawList painted;
        STD_INSIST(root.paint(painted));
        STD_INSIST(view.paints == 1);

        painted.clear();
        const u64 frames = root.frame().frames();
        root.frame().post(cx::makeAction(ticker));

        STD_INSIST(root.frameNeeded());
        STD_INSIST(!root.dirty());
        STD_INSIST(!root.paint(painted));
        STD_INSIST(painted.empty());
        STD_INSIST(view.paints == 1);
        STD_INSIST(calls == 1);
        STD_INSIST(root.frame().frames() == frames + 1u);
        STD_INSIST(!root.frameNeeded());

        // A second call has nothing left to do: no spin, no double action.
        STD_INSIST(!root.paint(painted));
        STD_INSIST(calls == 1);
        STD_INSIST(root.frame().frames() == frames + 1u);
    }

    STD_TEST(ChangingTheTreeMarksDirty) {
        cx::ViewRoot root;
        cx::View container;
        root.setRoot(&container);
        STD_INSIST(root.changedCount() == 1);

        Brick first;
        container.addChild(&first);
        STD_INSIST(first.parent() == &container);
        STD_INSIST(first.root() == &root);
        STD_INSIST(root.changedCount() == 2);

        container.removeChild(&first);
        STD_INSIST(first.parent() == nullptr);
        STD_INSIST(first.root() == nullptr);
        STD_INSIST(root.changedCount() == 3);
        STD_INSIST(!container.removeChild(&first));

        // Re-rooting detaches the old tree from the root without destroying it.
        Brick top;
        root.setRoot(&top);
        STD_INSIST(container.root() == nullptr);
        STD_INSIST(top.root() == &root);
        STD_INSIST(root.root() == &top);

        root.setRoot(nullptr);
        STD_INSIST(root.root() == nullptr);
        STD_INSIST(top.root() == nullptr);
    }

    STD_TEST(BindRunsOncePerAttach) {
        Brick parent;
        Brick child;
        parent.addChild(&child);

        cx::ViewRoot root;
        root.setRoot(&parent);
        STD_INSIST(parent.binds == 1);
        STD_INSIST(child.binds == 1);

        // Manual binding on demand is allowed and simply runs the hooks again.
        parent.bindTree();
        STD_INSIST(parent.binds == 2);
        STD_INSIST(child.binds == 2);
    }

    // A view attached after setRoot joins the live tree and must be bound, or a
    // reactive late child would never install its subscription. Only the new
    // subtree is bound; nodes that were already attached are not rebound.
    STD_TEST(AddChildAfterSetRootBindsTheNewSubtreeOnce) {
        Brick parent;
        cx::ViewRoot root;
        root.setRoot(&parent);
        STD_INSIST(parent.binds == 1);
        STD_INSIST(root.changedCount() == 1u);

        Brick late;
        Brick grandchild;
        late.addChild(&grandchild);
        STD_INSIST(late.binds == 0);
        STD_INSIST(grandchild.binds == 0);

        parent.addChild(&late);
        STD_INSIST(late.root() == &root);
        STD_INSIST(grandchild.root() == &root);
        STD_INSIST(late.binds == 1);
        STD_INSIST(grandchild.binds == 1);
        STD_INSIST(parent.binds == 1);
        STD_INSIST(root.changedCount() == 2u);

        // The binder must not have run a second time behind the change latch.
        cx::DrawList list;
        STD_INSIST(root.paint(list));
        STD_INSIST(late.binds == 1);
        STD_INSIST(grandchild.binds == 1);
    }

    STD_TEST(PoolOwnsTheNodesItMade) {
        int destroyed = 0;

        {
            cx::ViewRoot root;
            Pooled* top = root.make<Pooled>(&destroyed);
            Pooled* kid = root.make<Pooled>(&destroyed);
            top->addChild(kid);
            STD_INSIST(kid->parent() == top);

            root.setRoot(top);
            const cx::Size natural = top->measure(cx::Constraints{10.0f, 5.0f});
            STD_INSIST(natural.w == 0.0f);
            STD_INSIST(natural.h == 0.0f);

            cx::DrawList list;
            STD_INSIST(root.paint(list));
            STD_INSIST(destroyed == 0);
        }

        STD_INSIST(destroyed == 2);
    }

    // A press focuses the nearest focusable view at or above the hit target.
    // Focus is opt-in, so the plain containers around the target never take it,
    // and a press with no focusable ancestor changes nothing.
    STD_TEST(ClickFocusesNearestFocusableTarget) {
        // A detached view cannot take focus: there is no root to hold it.
        Probe detached;
        detached.setCanFocus(true);
        STD_INSIST(!detached.focus());
        STD_INSIST(!detached.focused());

        cx::ViewRoot root;
        Row row;
        row.gap = 10.0f;
        Probe button;
        Probe label;
        Probe plain;
        button.setCanFocus(true);
        button.addChild(&label);
        row.addChild(&button);
        row.addChild(&plain);
        root.setRoot(&row);
        row.arrange(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f});
        expectPaint(root, true);

        // Focusability is off by default.
        STD_INSIST(!row.canFocus());
        STD_INSIST(!label.canFocus());
        STD_INSIST(!plain.canFocus());
        STD_INSIST(root.focused() == nullptr);

        // The label covers the button; the press bubbles up to the button.
        const cx::Event hitLabel = mouseEvent(cx::EventType::MouseDown, label.bounds().center());
        STD_INSIST(root.handle(hitLabel));
        STD_INSIST(root.focused() == &button);
        STD_INSIST(button.focused());
        STD_INSIST(!label.focused());
        STD_INSIST(button.focusChanges == 1);
        STD_INSIST(button.focusedFlag);
        STD_INSIST(label.downs == 1);
        expectPaint(root, true);

        // A press on a non-focusable view with no focusable ancestor changes
        // nothing and costs no frame.
        const cx::Event hitPlain = mouseEvent(cx::EventType::MouseDown, plain.bounds().center());
        STD_INSIST(!root.handle(hitPlain));
        STD_INSIST(plain.downs == 1);
        STD_INSIST(root.focused() == &button);
        expectPaint(root, false);

        // Re-pressing the focused view is not a change either.
        STD_INSIST(!root.handle(hitLabel));
        STD_INSIST(button.focusChanges == 1);
        expectPaint(root, false);

        // Clearing canFocus on the focused view blurs it immediately.
        button.setCanFocus(false);
        STD_INSIST(root.focused() == nullptr);
        STD_INSIST(!button.focused());
        STD_INSIST(button.focusChanges == 2);
        STD_INSIST(!button.focusedFlag);
        expectPaint(root, true);
        STD_INSIST(!button.focus());
    }

    // Tab walks the focusables in depth-first tree order and wraps both ways;
    // non-focusable nodes are stepped over, and a view may consume Tab itself.
    STD_TEST(TabCyclesFocusablesInTreeOrderAndWraps) {
        cx::ViewRoot root;
        cx::View top;
        Probe first;
        cx::View middle;
        Probe second;
        Probe skipped;
        Probe third;
        first.setCanFocus(true);
        second.setCanFocus(true);
        third.setCanFocus(true);
        middle.addChild(&second);
        middle.addChild(&skipped);
        top.addChild(&first);
        top.addChild(&middle);
        top.addChild(&third);
        root.setRoot(&top);
        top.arrange(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f});
        expectPaint(root, true);

        cx::Event tab;
        tab.type = cx::EventType::KeyDown;
        tab.key = cx::Key::Tab;

        // Tree order: first, second, third. `middle` and `skipped` never focus.
        STD_INSIST(root.handle(tab));
        STD_INSIST(root.focused() == &first);
        expectPaint(root, true);
        STD_INSIST(root.handle(tab));
        STD_INSIST(root.focused() == &second);
        expectPaint(root, true);
        STD_INSIST(root.handle(tab));
        STD_INSIST(root.focused() == &third);
        expectPaint(root, true);
        STD_INSIST(root.handle(tab));
        STD_INSIST(root.focused() == &first);
        expectPaint(root, true);

        // Shift+Tab walks the same order backwards and wraps too.
        cx::Event back = tab;
        back.mods = cx::Mods::Shift;
        STD_INSIST(root.handle(back));
        STD_INSIST(root.focused() == &third);
        expectPaint(root, true);
        STD_INSIST(root.handle(back));
        STD_INSIST(root.focused() == &second);
        expectPaint(root, true);
        STD_INSIST(root.handle(back));
        STD_INSIST(root.focused() == &first);
        expectPaint(root, true);
        STD_INSIST(root.handle(back));
        STD_INSIST(root.focused() == &third);
        expectPaint(root, true);

        // Tab up never moves focus.
        cx::Event up = tab;
        up.type = cx::EventType::KeyUp;
        STD_INSIST(!root.handle(up));
        STD_INSIST(root.focused() == &third);
        expectPaint(root, false);

        // The focused view can consume Tab and stop the cycle.
        third.handlesKeys = true;
        STD_INSIST(root.handle(tab));
        STD_INSIST(root.focused() == &third);
        STD_INSIST(third.keyDowns == 3);
        expectPaint(root, true);
    }

    // `enabled` is one state source on View, not a per-brick flag: a disabled
    // view reports a11yEnabled() false, is never focusable, is stepped over by
    // Tab, blurs when it is disabled while focused, and is not a wheel target.
    // Bricks (Button, String, List/Scroll) get their input rules from this seam
    // instead of keeping a second copy of the state.
    STD_TEST(DisabledViewsAreNotFocusableOrWheelTargets) {
        cx::ViewRoot root;
        cx::View top;
        Probe first;
        Probe disabled;
        Probe last;
        first.setCanFocus(true);
        disabled.setCanFocus(true);
        last.setCanFocus(true);
        top.addChild(&first);
        top.addChild(&disabled);
        top.addChild(&last);
        root.setRoot(&top);
        top.arrange(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f});
        expectPaint(root, true);

        // The base default: every view starts enabled, and the state is shared.
        STD_INSIST(!disabled.Disabled());
        STD_INSIST(disabled.a11yEnabled());
        STD_INSIST(disabled.canFocus());

        disabled.setDisabled(true);
        STD_INSIST(disabled.Disabled());
        STD_INSIST(!disabled.a11yEnabled());
        STD_INSIST(!disabled.canFocus());
        STD_INSIST(!disabled.focus());
        STD_INSIST(root.focused() == nullptr);
        expectPaint(root, true);

        // Tab order is first, last: the disabled probe in the middle is gone
        // from the cycle even though canFocus_ is still true underneath.
        cx::Event tab;
        tab.type = cx::EventType::KeyDown;
        tab.key = cx::Key::Tab;
        STD_INSIST(root.handle(tab));
        STD_INSIST(root.focused() == &first);
        expectPaint(root, true);
        STD_INSIST(root.handle(tab));
        STD_INSIST(root.focused() == &last);
        expectPaint(root, true);

        // Disabling the focused view blurs it in the same change: a disabled
        // view never keeps the keyboard (its a11y state is not focusable).
        last.setDisabled(true);
        STD_INSIST(root.focused() == nullptr);
        STD_INSIST(!last.focused());
        expectPaint(root, true);

        // Re-enabling restores focusability without moving focus by itself.
        last.setDisabled(false);
        STD_INSIST(last.canFocus());
        STD_INSIST(root.focused() == nullptr);
        expectPaint(root, true);

        // Wheel routing: a disabled scrollable is not a target. The notch goes
        // to an enabled scrollable ancestor; with none it is left unhandled.
        cx::View outer;
        Probe scroller;
        Probe innerDisabled;
        scroller.setClipsChildren(true);
        scroller.setContentSize(cx::Size{100.0f, 200.0f});
        innerDisabled.setClipsChildren(true);
        innerDisabled.setContentSize(cx::Size{100.0f, 200.0f});
        innerDisabled.setDisabled(true);
        scroller.addChild(&innerDisabled);
        outer.addChild(&scroller);
        root.setRoot(&outer);
        outer.arrange(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f});
        expectPaint(root, true);

        cx::Event wheel;
        wheel.type = cx::EventType::Wheel;
        wheel.pos = cx::Point{50.0f, 50.0f};
        wheel.wheel = cx::Point{0.0f, -1.0f};

        STD_INSIST(root.handle(wheel));
        STD_INSIST(innerDisabled.scrollOffset().y == 0.0f);
        STD_INSIST(scroller.scrollOffset().y == cx::wheelScrollStep);
        expectPaint(root, true);

        // The whole chain disabled: the wheel is not swallowed, it is unhandled.
        scroller.setDisabled(true);
        STD_INSIST(!scroller.scrollable());
        STD_INSIST(!root.handle(wheel));
        STD_INSIST(scroller.scrollOffset().y == cx::wheelScrollStep);
        expectPaint(root, true);
    }

    // Key events use focus, not the pointer: the focused view sees them first
    // and the bubble walks its ancestors; unhandled Tab is the only root-level
    // key shortcut.
    STD_TEST(KeyRoutingReachesFocusedViewAndBubbles) {
        cx::ViewRoot root;
        Probe top;
        Probe child;
        Probe sibling;
        top.addChild(&child);
        top.addChild(&sibling);
        root.setRoot(&top);
        top.arrange(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f});
        expectPaint(root, true);

        child.setCanFocus(true);
        STD_INSIST(child.focus());
        expectPaint(root, true);

        cx::Event down;
        down.type = cx::EventType::KeyDown;
        down.key = cx::Key::A;
        // Outside the tree on purpose: key routing ignores the pointer.
        down.pos = cx::Point{-10.0f, -10.0f};

        STD_INSIST(!root.handle(down));
        STD_INSIST(child.keyDowns == 1);
        STD_INSIST(top.keyDowns == 1);
        STD_INSIST(sibling.keyDowns == 0);
        expectPaint(root, false);

        // When the focused child handles the event the bubble stops there.
        child.handlesKeys = true;
        STD_INSIST(root.handle(down));
        STD_INSIST(child.keyDowns == 2);
        STD_INSIST(top.keyDowns == 1);
        expectPaint(root, true);

        // Key up takes the same path through onKeyUp().
        cx::Event up = down;
        up.type = cx::EventType::KeyUp;
        STD_INSIST(root.handle(up));
        STD_INSIST(child.keyUps == 1);
        STD_INSIST(top.keyUps == 0);
        expectPaint(root, true);

        // With nothing focused a plain key is dropped.
        child.blur();
        expectPaint(root, true);
        STD_INSIST(!root.handle(down));
        STD_INSIST(child.keyDowns == 2);
        STD_INSIST(top.keyDowns == 1);
        expectPaint(root, false);
    }

    // Hover changes only when the hit-tested view changes, so moving inside one
    // view costs no frame; the cursor follows the same chain.
    STD_TEST(HoverChangesOnlyOnEnterAndLeave) {
        cx::ViewRoot root;
        Row row;
        row.gap = 10.0f;
        Probe left;
        Probe right;
        left.requestedCursor = cx::Cursor::Hand;
        row.addChild(&left);
        row.addChild(&right);
        root.setRoot(&row);
        row.arrange(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f});
        expectPaint(root, true);
        STD_INSIST(root.hovered() == nullptr);
        STD_INSIST(root.cursor() == cx::Cursor::Arrow);

        // Entering the left view: one change, one frame, its cursor.
        STD_INSIST(root.handle(mouseEvent(cx::EventType::MouseMove, left.bounds().center())));
        STD_INSIST(root.hovered() == &left);
        STD_INSIST(root.cursor() == cx::Cursor::Hand);
        expectPaint(root, true);

        // Moving inside it is not a change: no dirty flag, no frame.
        STD_INSIST(!root.handle(mouseEvent(cx::EventType::MouseMove, cx::Point{1.0f, 1.0f})));
        STD_INSIST(root.hovered() == &left);
        STD_INSIST(!root.dirty());
        expectPaint(root, false);

        // Crossing into the other view is a change; its default cursor wins.
        STD_INSIST(root.handle(mouseEvent(cx::EventType::MouseMove, right.bounds().center())));
        STD_INSIST(root.hovered() == &right);
        STD_INSIST(root.cursor() == cx::Cursor::Arrow);
        expectPaint(root, true);

        // Leaving the tree is one change; staying outside is none.
        STD_INSIST(root.handle(mouseEvent(cx::EventType::MouseMove, cx::Point{200.0f, 200.0f})));
        STD_INSIST(root.hovered() == nullptr);
        expectPaint(root, true);
        STD_INSIST(!root.handle(mouseEvent(cx::EventType::MouseMove, cx::Point{-5.0f, -5.0f})));
        STD_INSIST(root.hovered() == nullptr);
        expectPaint(root, false);

        // A removed hovered view cannot leave a dangling pointer.
        STD_INSIST(root.handle(mouseEvent(cx::EventType::MouseMove, right.bounds().center())));
        expectPaint(root, true);
        STD_INSIST(row.removeChild(&right));
        STD_INSIST(root.hovered() == nullptr);
        expectPaint(root, true);
    }

    // The wheel walks from the hit view to the nearest scrollable ancestor,
    // clamps to [0, max content] and consumes the event even at a limit. A
    // clamped notch must not request a frame.
    STD_TEST(WheelScrollsNearestScrollableAncestorAndClamps) {
        cx::ViewRoot root;
        cx::View outer;
        Probe scroller;
        Probe middle;
        Probe leaf;
        scroller.setClipsChildren(true);
        scroller.setContentSize(cx::Size{100.0f, 200.0f});
        middle.addChild(&leaf);
        scroller.addChild(&middle);
        outer.addChild(&scroller);
        root.setRoot(&outer);
        outer.arrange(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f});
        expectPaint(root, true);

        STD_INSIST(!outer.scrollable());
        STD_INSIST(scroller.scrollable());
        STD_INSIST(!middle.scrollable());
        STD_INSIST(scroller.maxScroll().y == 100.0f);
        STD_INSIST(scroller.maxScroll().x == 0.0f);

        cx::Event wheel;
        wheel.type = cx::EventType::Wheel;
        wheel.pos = leaf.bounds().center();

        // One notch down is +40 px, delivered to the scroller two levels up.
        wheel.wheel = cx::Point{0.0f, -1.0f};
        STD_INSIST(root.handle(wheel));
        STD_INSIST(leaf.wheelEvents == 1);
        STD_INSIST(middle.wheelEvents == 1);
        STD_INSIST(scroller.wheelEvents == 1);
        STD_INSIST(scroller.scrollOffset().y == 40.0f);
        STD_INSIST(outer.scrollOffset().y == 0.0f);
        expectPaint(root, true);

        // A big notch clamps at the content end.
        wheel.wheel = cx::Point{0.0f, -5.0f};
        STD_INSIST(root.handle(wheel));
        STD_INSIST(scroller.scrollOffset().y == 100.0f);
        expectPaint(root, true);

        // Already at the end: consumed, clamped to a no-op, no frame.
        wheel.wheel = cx::Point{0.0f, -1.0f};
        STD_INSIST(root.handle(wheel));
        STD_INSIST(scroller.scrollOffset().y == 100.0f);
        expectPaint(root, false);

        // The other direction clamps at 0, then stays there without a frame.
        wheel.wheel = cx::Point{0.0f, 3.0f};
        STD_INSIST(root.handle(wheel));
        STD_INSIST(scroller.scrollOffset().y == 0.0f);
        expectPaint(root, true);
        wheel.wheel = cx::Point{0.0f, 1.0f};
        STD_INSIST(root.handle(wheel));
        STD_INSIST(scroller.scrollOffset().y == 0.0f);
        expectPaint(root, false);

        // Horizontal notches map to +x and clamp at the new content width.
        scroller.setContentSize(cx::Size{300.0f, 200.0f});
        wheel.wheel = cx::Point{1.0f, 0.0f};
        STD_INSIST(root.handle(wheel));
        STD_INSIST(scroller.scrollOffset().x == 40.0f);
        wheel.wheel = cx::Point{10.0f, 0.0f};
        STD_INSIST(root.handle(wheel));
        STD_INSIST(scroller.scrollOffset().x == 200.0f);
        expectPaint(root, true);

        // Scrolled fully sideways the leaf is no longer under the pointer, so
        // the wheel reaches the scroller itself; use it to scroll back.
        wheel.wheel = cx::Point{-10.0f, 0.0f};
        STD_INSIST(root.handle(wheel));
        STD_INSIST(scroller.scrollOffset().x == 0.0f);
        expectPaint(root, true);

        // A nearer scrollable ancestor wins over a farther one.
        middle.setContentSize(cx::Size{100.0f, 120.0f});
        const cx::Point before = scroller.scrollOffset();
        wheel.wheel = cx::Point{0.0f, -10.0f};
        STD_INSIST(root.handle(wheel));
        STD_INSIST(middle.scrollOffset().y == 20.0f);
        STD_INSIST(scroller.scrollOffset().x == before.x);
        STD_INSIST(scroller.scrollOffset().y == before.y);
        expectPaint(root, true);
    }

    // A clipping parent wraps its children in clip/unclip and scrolls them
    // inside that fixed clip, without rewriting stored geometry.
    STD_TEST(ClipWrapsChildrenAndFollowsScroll) {
        cx::ViewRoot root;
        Probe host;
        Brick first;
        Brick second;
        host.color = red;
        first.color = green;
        second.color = blue;
        host.setClipsChildren(true);
        host.setContentSize(cx::Size{100.0f, 100.0f});
        host.addChild(&first);
        host.addChild(&second);
        root.setRoot(&host);
        host.arrange(cx::Rect{10.0f, 20.0f, 100.0f, 50.0f});

        cx::DrawList painted;
        STD_INSIST(root.paint(painted));

        cx::DrawList expected;
        expected.rect(cx::Rect{10.0f, 20.0f, 100.0f, 50.0f}, red);
        expected.clip(cx::Rect{10.0f, 20.0f, 100.0f, 50.0f});
        expected.rect(cx::Rect{10.0f, 20.0f, 100.0f, 50.0f}, green);
        expected.rect(cx::Rect{10.0f, 20.0f, 100.0f, 50.0f}, blue);
        expected.unclip();

        stl::Buffer got;
        stl::Buffer want;
        painted.toText(got);
        expected.toText(want);
        STD_INSIST(sameText(got, want));
        STD_INSIST(painted.size() == 5u);
        STD_INSIST(painted.commands()[1].kind == cx::DrawCommandKind::Clip);
        STD_INSIST(painted.commands()[4].kind == cx::DrawCommandKind::Unclip);

        // Scrolling moves only the children; the clip and the parent stay put.
        host.scrollBy(0.0f, 15.0f);
        painted.clear();
        STD_INSIST(root.paint(painted));
        expected.clear();
        expected.rect(cx::Rect{10.0f, 20.0f, 100.0f, 50.0f}, red);
        expected.clip(cx::Rect{10.0f, 20.0f, 100.0f, 50.0f});
        expected.rect(cx::Rect{10.0f, 5.0f, 100.0f, 50.0f}, green);
        expected.rect(cx::Rect{10.0f, 5.0f, 100.0f, 50.0f}, blue);
        expected.unclip();
        got.reset();
        want.reset();
        painted.toText(got);
        expected.toText(want);
        STD_INSIST(sameText(got, want));

        // Painting is scratch-only: arranged geometry is back after the walk.
        STD_INSIST(sameRect(host.bounds(), cx::Rect{10.0f, 20.0f, 100.0f, 50.0f}));
        STD_INSIST(sameRect(first.bounds(), cx::Rect{10.0f, 20.0f, 100.0f, 50.0f}));
        STD_INSIST(sameRect(second.bounds(), cx::Rect{10.0f, 20.0f, 100.0f, 50.0f}));
    }

    // Every interaction above is one frame at most and an idle tree is zero:
    // the "no change, no frame" latch is what keeps the host loop asleep.
    STD_TEST(EachInteractionCostsAtMostOneFrameAndIdleIsZero) {
        cx::ViewRoot root;
        Probe scroller;
        Probe plain;
        Probe button;
        scroller.setClipsChildren(true);
        scroller.setContentSize(cx::Size{100.0f, 200.0f});
        plain.setCanFocus(true);
        button.setCanFocus(true);
        scroller.addChild(&plain);
        scroller.addChild(&button);
        root.setRoot(&scroller);
        scroller.arrange(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f});
        expectPaint(root, true);

        const cx::Point center = button.bounds().center();

        // Hover in is one frame; the same hit again is none.
        STD_INSIST(root.handle(mouseEvent(cx::EventType::MouseMove, center)));
        expectPaint(root, true);
        STD_INSIST(!root.handle(mouseEvent(cx::EventType::MouseMove, center)));
        expectPaint(root, false);

        // Press focuses: one frame. Pressing the focused view again: none.
        STD_INSIST(root.handle(mouseEvent(cx::EventType::MouseDown, center)));
        STD_INSIST(root.focused() == &button);
        expectPaint(root, true);
        STD_INSIST(!root.handle(mouseEvent(cx::EventType::MouseDown, center)));
        expectPaint(root, false);

        // An unhandled key costs no frame.
        cx::Event key;
        key.type = cx::EventType::KeyDown;
        key.key = cx::Key::A;
        STD_INSIST(!root.handle(key));
        expectPaint(root, false);

        // A wheel notch scrolls: one frame. The next notch at the clamp: none.
        cx::Event wheel;
        wheel.type = cx::EventType::Wheel;
        wheel.pos = center;
        wheel.wheel = cx::Point{0.0f, -5.0f};
        STD_INSIST(root.handle(wheel));
        STD_INSIST(scroller.scrollOffset().y == 100.0f);
        expectPaint(root, true);
        STD_INSIST(root.handle(wheel));
        expectPaint(root, false);

        // Tab moves to the next focusable: one frame each way.
        cx::Event tab;
        tab.type = cx::EventType::KeyDown;
        tab.key = cx::Key::Tab;
        STD_INSIST(root.handle(tab));
        STD_INSIST(root.focused() == &plain);
        expectPaint(root, true);
        STD_INSIST(root.handle(tab));
        STD_INSIST(root.focused() == &button);
        expectPaint(root, true);

        // Idle: nothing pending, zero frames, the host would sleep forever.
        STD_INSIST(!root.frameNeeded());
        STD_INSIST(root.frame().nextDeadline() == cx::foreverUs);
        expectPaint(root, false);
    }

    // A focused view that is destroyed (or removed with its subtree) must not
    // leave a dangling pointer; focus falls back to "none" and the next Tab
    // starts from the first focusable in tree order.
    STD_TEST(FocusedViewDestroyedClearsFocusDeterministically) {
        cx::ViewRoot root;
        cx::View top;
        Probe first;
        Probe second;
        first.setCanFocus(true);
        second.setCanFocus(true);
        top.addChild(&first);
        top.addChild(&second);
        root.setRoot(&top);
        top.arrange(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f});
        expectPaint(root, true);

        {
            Probe doomed;
            doomed.setCanFocus(true);
            top.addChild(&doomed);
            expectPaint(root, true);
            STD_INSIST(doomed.focus());
            STD_INSIST(root.focused() == &doomed);
            expectPaint(root, true);
            STD_INSIST(doomed.focusChanges == 1);
        }

        // No dangling pointer, no crash and one frame for the removal.
        STD_INSIST(root.focused() == nullptr);
        STD_INSIST(first.focusChanges == 0);
        expectPaint(root, true);

        // Deterministic fallback: tree order from no focus.
        cx::Event tab;
        tab.type = cx::EventType::KeyDown;
        tab.key = cx::Key::Tab;
        STD_INSIST(root.handle(tab));
        STD_INSIST(root.focused() == &first);
        expectPaint(root, true);

        // The top node itself dying while focused is the same story: the root
        // drops the pointer and consumes the latched frame without painting.
        cx::ViewRoot survivor;
        {
            Probe topNode;
            topNode.setCanFocus(true);
            survivor.setRoot(&topNode);
            topNode.arrange(cx::Rect{0.0f, 0.0f, 10.0f, 10.0f});
            cx::DrawList list;
            STD_INSIST(survivor.paint(list));
            STD_INSIST(topNode.focus());
            STD_INSIST(survivor.focused() == &topNode);
            STD_INSIST(survivor.paint(list));
        }
        STD_INSIST(survivor.focused() == nullptr);
        STD_INSIST(survivor.root() == nullptr);
        cx::DrawList empty;
        STD_INSIST(!survivor.paint(empty));
        STD_INSIST(!survivor.frameNeeded());
    }
}
