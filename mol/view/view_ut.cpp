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
}
