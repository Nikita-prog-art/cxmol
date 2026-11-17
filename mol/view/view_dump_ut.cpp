// Inline-expectation tests for the M3 runtime inspector: cx::dumpViewTree()
// writes one deterministic pre-order line per view, flags track focus/hover/
// clipping, the rounded bounds are stable and a warmed buffer is not grown by a
// second dump. No golden files, no stored output: every expectation is spelled
// out in the test.

#include <mol/view/view.h>

#include <std/lib/buffer.h>
#include <std/str/view.h>
#include <std/tst/ut.h>

using namespace stl;

namespace {
    bool sameText(const Buffer& got, const Buffer& want) {
        return StringView(got) == StringView(want);
    }

    bool contains(const Buffer& dump, StringView text) {
        return StringView(dump).search(text) != nullptr;
    }

    size_t offsetOf(const Buffer& dump, StringView text) {
        const u8* found = StringView(dump).search(text);

        return found != nullptr ? static_cast<size_t>(found - StringView(dump).data()) : static_cast<size_t>(-1);
    }

    // A leaf with a stable inspector kind and a fixed measured size. It does not
    // override dumpProps(), so the dump line has no trailing property token.
    class Named: public cx::View {
    public:
        Named(char const* kind, cx::Size desired) noexcept
            : kind_(kind)
            , desired_(desired) {
        }

        char const* viewKind() const noexcept override {
            return kind_;
        }

    protected:
        cx::Size measureContent(cx::Constraints constraints) const override {
            return cx::clampSize(desired_, constraints);
        }

    private:
        char const* kind_;
        cx::Size desired_;
    };

    // A leaf that dumps all three property encodings, including a text with a
    // quote, a backslash and a newline: the inspector must keep it on one line.
    class Tagged: public cx::View {
    public:
        char const* viewKind() const noexcept override {
            return "tagged";
        }

        void dumpProps(Buffer& out) const override {
            cx::dumpTextProp(out, u8"title", text);
            out.append(u8" ", 1);
            cx::dumpNumberProp(out, u8"rowHeight", height);
            out.append(u8" ", 1);
            cx::dumpIntProp(out, u8"rows", rows);
        }

        StringView text = StringView(u8"a \"b\" \\ c\n");
        cx::f32 height = 16.25f;
        u64 rows = 3;
    };

    cx::Event mouseMove(cx::Point point) {
        cx::Event event;

        event.type = cx::EventType::MouseMove;
        event.pos = point;

        return event;
    }
}

STD_TEST_SUITE(MolViewDump) {
    // One line per node, parent first, children in insertion order; the bounds
    // are rounded, the flags are the arranged/dirty pair and the child count is
    // exact. The selectors run in pre-order offsets, so a wrong order fails even
    // when every token exists somewhere.
    STD_TEST(DeterministicPreOrderWithRoundedBoundsAndFlags) {
        cx::View root;
        Named first("first", cx::Size{10.0f, 10.0f});
        Named leaf("leaf", cx::Size{10.0f, 10.0f});
        Named second("second", cx::Size{10.0f, 10.0f});

        first.addChild(&leaf);
        root.addChild(&first);
        root.addChild(&second);
        root.arrange(cx::Rect{10.5f, 20.5f, 30.0f, 40.0f});

        Buffer dump;
        cx::dumpViewTree(root, dump);

        // 10.5 -> 11, 20.5 -> 21 (half away from zero); the default container
        // gives every child the whole content rectangle, so all four lines carry
        // the same rounded bounds. `arranged` comes from the arrange walk,
        // `dirty` from the initial state (nothing painted this tree).
        const Buffer expected(u8"view bounds=11,21,30,40 arranged dirty children=2\n"
                              "  first bounds=11,21,30,40 arranged dirty children=1\n"
                              "    leaf bounds=11,21,30,40 arranged dirty children=0\n"
                              "  second bounds=11,21,30,40 arranged dirty children=0\n");
        STD_INSIST(sameText(dump, expected));

        // Deterministic across calls.
        Buffer again;
        cx::dumpViewTree(root, again);
        STD_INSIST(sameText(dump, again));

        // Pre-order is observable in the byte offsets.
        STD_INSIST(offsetOf(dump, u8"view bounds=") < offsetOf(dump, u8"first bounds="));
        STD_INSIST(offsetOf(dump, u8"first bounds=") < offsetOf(dump, u8"leaf bounds="));
        STD_INSIST(offsetOf(dump, u8"leaf bounds=") < offsetOf(dump, u8"second bounds="));

        // A warmed buffer is never grown again: once its capacity covers the
        // dump, repeated dumps append in place (the encoding allocates nothing
        // beyond the Buffer's own growth).
        Buffer warm;
        warm.grow(4096);
        const size_t capacity = warm.capacity();
        for (int pass = 0; pass < 5; ++pass) {
            cx::dumpViewTree(root, warm);
        }
        STD_INSIST(warm.capacity() == capacity);
        STD_INSIST(StringView(warm).length() == StringView(expected).length() * 5u);

        // No addresses, no platform words.
        STD_INSIST(!contains(dump, u8"0x"));
        STD_INSIST(!contains(dump, u8"SDL"));
        STD_INSIST(!contains(dump, u8"EGL"));
    }

    // The flag words are the live state: focus, hover and clipping appear and
    // disappear with the tree state, always in the documented order.
    STD_TEST(FocusHoverDirtyAndClippingFlagsTrackState) {
        cx::ViewRoot owner;
        cx::View page;
        Named field("field", cx::Size{40.0f, 20.0f});

        field.setCanFocus(true);
        page.addChild(&field);
        owner.setRoot(&page);
        page.arrange(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f});

        Buffer idle;
        cx::dumpViewTree(page, idle);
        STD_INSIST(contains(idle, u8"view bounds=0,0,100,100 arranged dirty children=1"));
        STD_INSIST(!contains(idle, u8"focused"));
        STD_INSIST(!contains(idle, u8"hovered"));
        STD_INSIST(!contains(idle, u8"clipping"));

        // Focus: the flag lands on the focused node only, after arranged/dirty.
        STD_INSIST(field.focus());
        Buffer focused;
        cx::dumpViewTree(page, focused);
        STD_INSIST(contains(focused, u8"  field bounds=0,0,100,100 arranged dirty focused children=0"));
        STD_INSIST(offsetOf(focused, u8"focused") < offsetOf(focused, u8"children=0"));

        // Hover: a mouse move inside adds the word after focused.
        STD_INSIST(owner.handle(mouseMove(cx::Point{5.0f, 5.0f})));
        Buffer hovered;
        cx::dumpViewTree(page, hovered);
        STD_INSIST(contains(hovered, u8"arranged dirty focused hovered children=0"));

        // Leaving the tree clears hover, keeps focus.
        STD_INSIST(owner.handle(mouseMove(cx::Point{200.0f, 200.0f})));
        Buffer left;
        cx::dumpViewTree(page, left);
        STD_INSIST(!contains(left, u8"hovered"));
        STD_INSIST(contains(left, u8"arranged dirty focused children=0"));

        // Clipping is the last flag and comes from clipsChildren().
        field.setClipsChildren(true);
        Buffer clipping;
        cx::dumpViewTree(page, clipping);
        STD_INSIST(contains(clipping, u8"arranged dirty focused clipping children=0"));

        // A paint clears the dirty flags of the visited subtree.
        cx::DrawList list;
        STD_INSIST(owner.paint(list));
        Buffer painted;
        cx::dumpViewTree(page, painted);
        STD_INSIST(!contains(painted, u8"dirty"));
        STD_INSIST(contains(painted, u8"arranged focused clipping children=0"));
    }

    // A property value is one quoted token: quotes, backslashes and control
    // bytes are escaped so a value can never break the one-line-per-view format,
    // and the number encodings are fixed-decimal/base-10, never locale-dependent.
    STD_TEST(PropsStayOnOneLineAndUseFixedEncodings) {
        Tagged tagged;

        Buffer dump;
        cx::dumpViewTree(tagged, dump);

        const Buffer expected(u8"tagged bounds=0,0,0,0 dirty children=0 title=\"a \\\"b\\\" \\\\ c\\n\" rowHeight=16.25 rows=3\n");
        STD_INSIST(sameText(dump, expected));
        STD_INSIST(!contains(dump, u8"0x"));

        // A second call is byte-identical, so the escaping itself is stable.
        Buffer again;
        cx::dumpViewTree(tagged, again);
        STD_INSIST(sameText(dump, again));
    }
}
