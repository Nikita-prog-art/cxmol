// Inline-expectation tests for the M1 brick set: Page, Button, String, Row,
// Scroll and the virtualized List. Every number is an arithmetic expectation
// computed in the test; there are no golden files, no images and no fixture
// directories. Frame counts come from the real cx::Frame inside ViewRoot::paint,
// so "one interaction, one frame" is asserted on production counters.

#include <mol/bricks/bricks.h>

#include <mol/frame/frame.h>
#include <mol/host/clipboard.h>
#include <mol/host/host.h>
#include <mol/layout/layout.h>
#include <mol/mem/mem.h>
#include <mol/paint/draw_list.h>
#include <mol/text/text.h>
#include <mol/view/view.h>

#include <std/lib/buffer.h>
#include <std/str/fmt.h>
#include <std/str/view.h>
#include <std/tst/ut.h>

using namespace stl;

namespace {
    // ---- test views --------------------------------------------------------

    // A leaf with a fixed measured size and no painting.
    class SizedLeaf final: public cx::View {
    public:
        explicit SizedLeaf(cx::Size size) noexcept
            : size_(size) {
        }

        cx::Size measureContent(cx::Constraints constraints) const override {
            return cx::clampSize(size_, constraints);
        }

    private:
        cx::Size size_;
    };

    // A leaf that wants the container's leftover main-axis space. The default
    // View is not a grower, so this also pins the additive growsInFlex() hook.
    class GrowingLeaf final: public cx::View {
    public:
        cx::Size measureContent(cx::Constraints constraints) const override {
            return cx::clampSize(cx::Size{0.0f, 20.0f}, constraints);
        }

        bool growsInFlex() const override {
            return true;
        }
    };

    // A text backend with a 20 px advance, so a test can prove a brick measures
    // and paints through bricksTextBackend() instead of the stub metrics.
    class WideBackend final: public cx::TextBackend {
    public:
        bool match(StringView family) const noexcept override {
            (void)family;
            return true;
        }

        cx::ShapedText shape(StringView text, cx::TextStyle style, cx::Glyph* glyphs, size_t capacity) const noexcept override {
            (void)style;
            (void)glyphs;
            (void)capacity;

            return cx::ShapedText{nullptr, 0, static_cast<cx::f32>(text.length()) * advance, 10.0f, 4.0f, text.length(), false};
        }

        bool rasterize(const cx::ShapedText& shaped, cx::Point origin, u8* mask, i32 width, i32 height, i32 stride) const noexcept override {
            (void)shaped;
            (void)origin;
            (void)mask;
            (void)width;
            (void)height;
            (void)stride;
            return false;
        }

        cx::TextMetrics metrics(cx::TextStyle style) const noexcept override {
            (void)style;
            return cx::TextMetrics{advance, 10.0f, 4.0f, 16.0f};
        }

        static constexpr cx::f32 advance = 20.0f;
    };

    // ---- a pool-backed row -------------------------------------------------

    class TestRow final: public cx::ListRow {
    public:
        void bindRow(u32 index) override {
            bound_ = index;
        }

        cx::Size measureContent(cx::Constraints constraints) const override {
            return cx::clampSize(cx::Size{0.0f, 16.0f}, constraints);
        }

        void paint(cx::DrawList& out) const override {
            if (rowIndex() == cx::ListRow::noRow) {
                return;
            }

            u8* end = static_cast<u8*>(stl::formatU64Base10(rowIndex(), digits_));
            text_ = StringView(digits_, static_cast<size_t>(end - digits_));
            out.text(cx::Point{bounds().x + 2.0f, bounds().y + 12.0f}, text_, cx::bricksTheme().text);
        }

        u32 bound() const noexcept {
            return bound_;
        }

    private:
        u32 bound_ = cx::ListRow::noRow;
        mutable u8 digits_[16]{};
        mutable StringView text_{};
    };

    struct RowPool {
        u32 created = 0;
    };

    cx::ListRow* makeTestRow(void* ctx, cx::ViewRoot& root) {
        auto* pool = static_cast<RowPool*>(ctx);

        ++pool->created;
        return root.make<TestRow>();
    }

    // ---- harness -----------------------------------------------------------

    // Owns the node pool/root, the frame's DrawList and one Mem pool. `paint()`
    // mirrors the host loop: clear the list, run one frame body.
    struct Bench {
        cx::Pool mem;
        cx::ViewRoot root;
        cx::DrawList list;
        cx::View* top = nullptr;

        void attach(cx::View* view) {
            top = view;
            root.setRoot(view);
        }

        void layout(cx::Rect bounds) {
            top->arrange(bounds);
        }

        bool paint() {
            list.clear();
            return root.paint(list);
        }

        u64 frames() const {
            return root.frame().frames();
        }

        bool handle(cx::Event const& event) {
            return root.handle(event);
        }

        Buffer dump() {
            Buffer out;

            list.toText(out);
            return out;
        }
    };

    cx::Event mouseDownEvent(cx::Point point) {
        cx::Event event;

        event.type = cx::EventType::MouseDown;
        event.button = cx::MouseButton::Left;
        event.pos = point;

        return event;
    }

    cx::Event mouseMoveEvent(cx::Point point) {
        cx::Event event;

        event.type = cx::EventType::MouseMove;
        event.pos = point;

        return event;
    }

    cx::Event wheelEvent(cx::Point point, cx::f32 x, cx::f32 y) {
        cx::Event event;

        event.type = cx::EventType::Wheel;
        event.pos = point;
        event.wheel = cx::Point{x, y};

        return event;
    }

    cx::Event keyEvent(cx::Key code, cx::Mods mods = cx::Mods::None) {
        cx::Event event;

        event.type = cx::EventType::KeyDown;
        event.key = code;
        event.mods = mods;

        return event;
    }

    bool hasText(const Buffer& dump, StringView text) {
        return StringView(dump).search(text) != nullptr;
    }

    // Row indices painted into the [top, bottom) viewport. TestRow paints its
    // index at rowTop + 12, so the row rectangle is recovered from the text
    // origin; a row counts when it intersects the viewport at all. The check
    // reads the live display list, which is the "only visible rows are painted"
    // inspection.
    constexpr cx::f32 testRowHeight = 16.0f;
    constexpr cx::f32 testRowBaseline = 12.0f;

    u32 paintedRows(cx::DrawList const& list, cx::f32 top, cx::f32 bottom, u32& minIndex, u32& maxIndex) {
        u32 count = 0;

        minIndex = cx::ListRow::noRow;
        maxIndex = 0;

        for (const cx::DrawCommand& command : list.commands()) {
            if (command.kind != cx::DrawCommandKind::Text) {
                continue;
            }

            const cx::f32 rowTop = command.point.y - testRowBaseline;

            if (!(rowTop < bottom && rowTop + testRowHeight > top)) {
                continue;
            }

            const u32 index = static_cast<u32>(command.text.stou());

            if (index < minIndex) {
                minIndex = index;
            }
            if (index > maxIndex) {
                maxIndex = index;
            }
            ++count;
        }

        return count;
    }

    // ---- actions -----------------------------------------------------------

    struct ClickCounter {
        int* count = nullptr;

        void operator()() const {
            ++*count;
        }
    };
}


namespace {
    // A scroll whose content extent is set by the test, to drive the sticky
    // bottom pin through growth without a real child layout.
    class StickyProbe final: public cx::Scroll {
    public:
        void setExtent(cx::f32 height) noexcept {
            height_ = height;
        }

    protected:
        void arrangeChildren(cx::Rect content) override {
            setContentSize(cx::Size{content.w, height_});
        }

    private:
        cx::f32 height_ = 0.0f;
    };
}

STD_TEST_SUITE(BricksPage) {
    STD_TEST(PadsGapsAndGivesTheLeftoverHeightToTheGrowingList) {
        Bench bench;
        auto* page = bench.root.make<cx::Page>();
        auto* first = bench.root.make<SizedLeaf>(cx::Size{100.0f, 20.0f});
        auto* second = bench.root.make<SizedLeaf>(cx::Size{100.0f, 30.0f});
        auto* list = bench.root.make<cx::List>();
        auto* rows = bench.mem.atom<u32>(10'000u);

        page->setPadding(10.0f);
        page->setGap(6.0f);
        list->setRowHeight(10.0f);
        list->bindRows(rows);

        page->addChild(first);
        page->addChild(second);
        page->addChild(list);
        bench.attach(page);

        // Measured: 100 wide, title-less column of 20 + 30 + growing 0 + 2 gaps,
        // plus the page's own padding. The list contributes no basis, so its
        // 100 000 px of virtual content never inflates the page.
        const cx::Size measured = page->measure(cx::Constraints{200.0f, 200.0f});
        STD_INSIST(measured.w == 120.0f);
        STD_INSIST(measured.h == 82.0f);

        bench.layout(cx::Rect{0.0f, 0.0f, 200.0f, 200.0f});

        // Content rect: 180 x 180 at (10, 10).
        STD_INSIST(first->bounds().x == 10.0f);
        STD_INSIST(first->bounds().y == 10.0f);
        STD_INSIST(first->bounds().w == 180.0f);
        STD_INSIST(first->bounds().h == 20.0f);

        STD_INSIST(second->bounds().y == 36.0f);
        STD_INSIST(second->bounds().h == 30.0f);

        STD_INSIST(list->bounds().y == 72.0f);
        STD_INSIST(list->bounds().w == 180.0f);
        STD_INSIST(list->bounds().h == 118.0f);
        STD_INSIST(list->contentSize().h == 100'000.0f);
        STD_INSIST(list->scrollable());
        STD_INSIST(list->growsInFlex());

        // Arrange is idempotent: a second call keeps every rectangle.
        bench.layout(cx::Rect{0.0f, 0.0f, 200.0f, 200.0f});
        STD_INSIST(list->bounds().y == 72.0f);
        STD_INSIST(list->bounds().h == 118.0f);
    }

    STD_TEST(ReservesATitleLineAndPaintsItThroughTheActiveBackend) {
        WideBackend wide;

        cx::setBricksTextBackend(&wide);

        Bench bench;
        auto* page = bench.root.make<cx::Page>();
        auto* leaf = bench.root.make<SizedLeaf>(cx::Size{50.0f, 20.0f});

        page->setTitle(StringView(u8"Bricks"));
        page->setPadding(0.0f);
        page->setGap(4.0f);
        page->addChild(leaf);
        bench.attach(page);

        // One 16 px title line plus the 4 px gap, then the child.
        bench.layout(cx::Rect{0.0f, 0.0f, 200.0f, 100.0f});
        STD_INSIST(leaf->bounds().y == 20.0f);

        // The measured title width follows the installed backend: 6 * 20 px.
        STD_INSIST(page->measure(cx::Constraints{300.0f, 300.0f}).w == 120.0f);

        bench.paint();
        const Buffer dump = bench.dump();
        STD_INSIST(hasText(dump, u8"Bricks"));

        // The title is painted one ascent below the content origin.
        bool titleFound = false;
        for (const cx::DrawCommand& command : bench.list.commands()) {
            if (command.kind == cx::DrawCommandKind::Text && command.text == StringView(u8"Bricks")) {
                STD_INSIST(command.point.x == 0.0f);
                STD_INSIST(command.point.y == 10.0f);
                titleFound = true;
            }
        }
        STD_INSIST(titleFound);

        // Back to the process-wide stub for the rest of the suite.
        cx::setBricksTextBackend(nullptr);
        STD_INSIST(cx::bricksTextBackend().metrics(cx::TextStyle{16.0f}).advance == cx::stubTextMetrics.advance);
    }
}

STD_TEST_SUITE(BricksButton) {
    STD_TEST(ActivatesOnInsideClicksAndOnSpaceOrEnter) {
        Bench bench;
        auto* page = bench.root.make<cx::Page>();
        auto* button = bench.root.make<cx::Button>();
        int clicks = 0;
        ClickCounter counter{&clicks};

        page->setPadding(0.0f);
        page->setGap(0.0f);
        button->setLabel(StringView(u8"add"));
        button->setClick(cx::makeAction(counter));
        page->addChild(button);
        bench.attach(page);
        bench.layout(cx::Rect{0.0f, 0.0f, 200.0f, 100.0f});
        bench.paint();

        const cx::Point center = button->bounds().center();
        u64 frames = bench.frames();

        STD_INSIST(bench.handle(mouseDownEvent(center)));
        STD_INSIST(clicks == 1);
        bench.paint();
        STD_INSIST(bench.frames() - frames == 1);

        // Hover reports the hand cursor (cursor is view-side in M1).
        STD_INSIST(button->cursor() == cx::Cursor::Hand);
        STD_INSIST(bench.handle(mouseMoveEvent(center)));
        STD_INSIST(bench.root.cursor() == cx::Cursor::Hand);
        bench.paint();

        // A press that misses the button hits the page and must not activate it.
        frames = bench.frames();
        bench.handle(mouseDownEvent(cx::Point{10.0f, 90.0f}));
        STD_INSIST(clicks == 1);
        STD_INSIST(bench.frames() == frames);

        // Keyboard activation goes through focus (the click above already moved
        // it here, so focus() is a no-op that must keep it focused).
        button->focus();
        STD_INSIST(button->focused());
        bench.paint();
        frames = bench.frames();
        STD_INSIST(bench.handle(keyEvent(cx::Key::Space)));
        STD_INSIST(bench.handle(keyEvent(cx::Key::Enter)));
        STD_INSIST(clicks == 3);
        bench.paint();
        STD_INSIST(bench.frames() - frames == 1);

        // Unfocused keys do not activate.
        button->blur();
        bench.paint();
        STD_INSIST(!bench.handle(keyEvent(cx::Key::Enter)));
        STD_INSIST(clicks == 3);
    }

    STD_TEST(DisabledIgnoresEveryInputPath) {
        Bench bench;
        auto* button = bench.root.make<cx::Button>();
        int clicks = 0;
        ClickCounter counter{&clicks};

        button->setLabel(StringView(u8"add"));
        button->setClick(cx::makeAction(counter));
        bench.attach(button);
        bench.layout(cx::Rect{0.0f, 0.0f, 200.0f, 40.0f});
        button->setDisabled(true);
        bench.paint();

        bench.handle(mouseDownEvent(button->bounds().center()));
        STD_INSIST(clicks == 0);

        button->focus();
        bench.paint();
        STD_INSIST(!bench.handle(keyEvent(cx::Key::Space)));
        STD_INSIST(!bench.handle(keyEvent(cx::Key::Enter)));
        STD_INSIST(clicks == 0);

        // Re-enabling restores the click path; the tone and label are painted
        // for both states without changing the geometry.
        const cx::Rect box = button->bounds();
        button->setDisabled(false);
        STD_INSIST(bench.handle(mouseDownEvent(box.center())));
        STD_INSIST(clicks == 1);
        STD_INSIST(button->bounds().w == box.w && button->bounds().h == box.h);
    }

    STD_TEST(PaintsARoundedSurfaceAndACenteredLabel) {
        Bench bench;
        auto* button = bench.root.make<cx::Button>();

        button->setLabel(StringView(u8"ok"));
        bench.attach(button);
        bench.layout(cx::Rect{0.0f, 0.0f, 120.0f, 40.0f});
        bench.paint();

        u32 rounds = 0;
        bool label = false;

        for (const cx::DrawCommand& command : bench.list.commands()) {
            if (command.kind == cx::DrawCommandKind::Round) {
                ++rounds;
            }
            if (command.kind == cx::DrawCommandKind::Text && command.text == StringView(u8"ok")) {
                label = true;
                // Centered: 2 chars * 8 px in a 120 px box, one line box high.
                STD_INSIST(command.point.x == 52.0f);
                STD_INSIST(command.point.y == 22.0f);
            }
        }

        STD_INSIST(rounds == 1);
        STD_INSIST(label);
    }
}

STD_TEST_SUITE(BricksString) {
    STD_TEST(TypesDeletesSubmitsAndBlurs) {
        Bench bench;
        auto* field = bench.root.make<cx::String>();
        int submits = 0;
        ClickCounter counter{&submits};

        field->setHint(StringView(u8"name"));
        field->setSubmit(cx::makeAction(counter));
        bench.attach(field);
        bench.layout(cx::Rect{0.0f, 0.0f, 200.0f, 40.0f});
        bench.paint();

        STD_INSIST(field->focus());
        bench.paint();

        // Hint + caret are painted while focused and empty.
        u32 carets = 0;
        for (const cx::DrawCommand& command : bench.list.commands()) {
            if (command.kind == cx::DrawCommandKind::Rect && command.rect.w == 1.0f) {
                ++carets;
            }
        }
        STD_INSIST(carets == 1);
        STD_INSIST(hasText(bench.dump(), u8"name"));

        u64 frames = bench.frames();
        STD_INSIST(bench.handle(keyEvent(cx::Key::A)));
        STD_INSIST(bench.handle(keyEvent(cx::Key::B)));
        STD_INSIST(bench.handle(keyEvent(cx::Key::C, cx::Mods::Shift)));
        STD_INSIST(bench.handle(keyEvent(cx::Key::Digit1)));
        STD_INSIST(bench.handle(keyEvent(cx::Key::Space)));
        STD_INSIST(field->Value() == StringView(u8"abC1 "));
        bench.paint();
        STD_INSIST(bench.frames() - frames == 1);

        frames = bench.frames();
        STD_INSIST(bench.handle(keyEvent(cx::Key::Backspace)));
        STD_INSIST(field->Value() == StringView(u8"abC1"));
        bench.paint();
        STD_INSIST(bench.frames() - frames == 1);

        // Backspace on an empty field is consumed without a frame.
        field->setValue(StringView());
        bench.paint();
        frames = bench.frames();
        STD_INSIST(bench.handle(keyEvent(cx::Key::Backspace)));
        STD_INSIST(field->Value().empty());
        STD_INSIST(bench.frames() == frames);

        // Enter invokes Submit and does not need a repaint by itself.
        frames = bench.frames();
        STD_INSIST(bench.handle(keyEvent(cx::Key::Enter)));
        STD_INSIST(submits == 1);
        STD_INSIST(bench.frames() == frames);

        // Escape blurs: one change, one frame.
        frames = bench.frames();
        STD_INSIST(bench.handle(keyEvent(cx::Key::Escape)));
        STD_INSIST(!field->focused());
        bench.paint();
        STD_INSIST(bench.frames() - frames == 1);

        // No caret while unfocused.
        carets = 0;
        for (const cx::DrawCommand& command : bench.list.commands()) {
            if (command.kind == cx::DrawCommandKind::Rect && command.rect.w == 1.0f) {
                ++carets;
            }
        }
        STD_INSIST(carets == 0);
    }

    STD_TEST(BufferIsFixedAndTypingAtCapacityCostsNoFrame) {
        Bench bench;
        auto* field = bench.root.make<cx::String>();

        bench.attach(field);
        bench.layout(cx::Rect{0.0f, 0.0f, 200.0f, 40.0f});
        field->focus();
        bench.paint();

        const u32 capacity = cx::String::valueCapacity;

        STD_INSIST(capacity == 64u);

        for (u32 i = 0; i < capacity + 8; ++i) {
            bench.handle(keyEvent(cx::Key::A));
        }
        STD_INSIST(field->Value().length() == capacity);

        bench.paint();
        const u64 frames = bench.frames();
        STD_INSIST(bench.handle(keyEvent(cx::Key::A)));
        STD_INSIST(field->Value().length() == capacity);
        STD_INSIST(bench.frames() == frames);

        // setValue() truncates instead of allocating past the buffer.
        field->setValue(StringView(u8"0123456789abcdefghijklmnopqrstuvwxyz0123456789abcdefghijklmnopqrstuvwxyz"));
        STD_INSIST(field->Value().length() == capacity);
        STD_INSIST(field->Value() == StringView(u8"0123456789abcdefghijklmnopqrstuvwxyz0123456789abcdefghijklmnopqrstuvw", capacity));
    }

    STD_TEST(PaintsSurfaceHintOrValueAndUsesTheTextCursor) {
        Bench bench;
        auto* field = bench.root.make<cx::String>();

        field->setHint(StringView(u8"hint"));
        bench.attach(field);
        bench.layout(cx::Rect{0.0f, 0.0f, 200.0f, 40.0f});
        bench.paint();

        STD_INSIST(field->cursor() == cx::Cursor::Text);
        STD_INSIST(hasText(bench.dump(), u8"hint"));

        field->setValue(StringView(u8"typed"));
        bench.layout(cx::Rect{0.0f, 0.0f, 200.0f, 40.0f});
        bench.paint();
        STD_INSIST(hasText(bench.dump(), u8"typed"));
        STD_INSIST(!hasText(bench.dump(), u8"hint"));
    }

    // `Disabled` is the View state source (see view.h), and a text field gives
    // it its editing meaning: a disabled field does not focus (a press leaves
    // focus alone, Tab steps over it), ignores typing, IME and accessible
    // writes, advertises the arrow cursor instead of the text cursor, paints no
    // caret, and keeps its value and its place in the tree.
    STD_TEST(DisabledIsNotEditableAndTabSkipsIt) {
        Bench bench;
        auto* page = bench.root.make<cx::Page>();
        auto* field = bench.root.make<cx::String>();
        auto* button = bench.root.make<cx::Button>();

        field->setHint(StringView(u8"hint"));
        field->setValue(StringView(u8"keep"));
        field->setDisabled(true);
        button->setLabel(StringView(u8"go"));
        page->setPadding(0.0f);
        page->setGap(0.0f);
        page->addChild(field);
        page->addChild(button);
        bench.attach(page);
        bench.layout(cx::Rect{0.0f, 0.0f, 200.0f, 100.0f});
        bench.paint();

        STD_INSIST(field->Disabled());
        STD_INSIST(!field->a11yEnabled());
        STD_INSIST(!field->canFocus());
        STD_INSIST(!field->focus());
        STD_INSIST(bench.root.focused() == nullptr);
        STD_INSIST(field->cursor() == cx::Cursor::Arrow);

        // A press lands on the field but must not focus it, and the event is not
        // swallowed either (nothing handled it).
        STD_INSIST(!bench.handle(mouseDownEvent(field->bounds().center())));
        STD_INSIST(!field->focused());
        STD_INSIST(bench.root.focused() == nullptr);

        // Typing with no focused view changes nothing and costs no frame.
        const u64 frames = bench.frames();
        STD_INSIST(!bench.handle(keyEvent(cx::Key::A)));
        STD_INSIST(field->Value() == StringView(u8"keep"));
        STD_INSIST(bench.frames() == frames);

        // IME composition and the accessible write are closed paths too.
        cx::Event ime;
        ime.type = cx::EventType::CompositionStart;
        ime.text = cx::StringView(u8"x");
        STD_INSIST(!field->onEvent(ime));
        STD_INSIST(!field->composing());
        STD_INSIST(!field->a11ySetValue(StringView(u8"nope")));
        // B18's granular seam obeys the same one enabled state: no insert,
        // delete, caret or selection write lands on a disabled field.
        STD_INSIST(!field->a11yInsertText(0u, StringView(u8"x")));
        STD_INSIST(!field->a11yDeleteText(0u, 2u));
        STD_INSIST(!field->a11ySetCaretOffset(2u));
        STD_INSIST(!field->a11ySetSelection(0u, 4u));
        STD_INSIST(field->Value() == StringView(u8"keep"));
        // Reads stay honest (setValue() left the caret at the end); only the
        // writes are refused, so the caret did not move to 2 and nothing got
        // selected.
        STD_INSIST(field->a11yCaretOffset() == 4u);
        STD_INSIST(field->a11ySelectionStart() == cx::a11yNoOffset);
        STD_INSIST(field->a11ySelectionEnd() == cx::a11yNoOffset);

        // Tab starts at the button: the disabled field is not in the cycle.
        STD_INSIST(bench.handle(keyEvent(cx::Key::Tab)));
        STD_INSIST(bench.root.focused() == button);

        // Repaint the whole scene: the damage-aware walk prunes the clean field
        // after a focus-only change, and the assertions below inspect the list.
        bench.root.invalidate();
        bench.paint();

        // The paint shows the value but no caret (a disabled field is not an
        // editing surface).
        u32 carets = 0;
        for (const cx::DrawCommand& command : bench.list.commands()) {
            if (command.kind == cx::DrawCommandKind::Rect && command.rect.w == 1.0f) {
                ++carets;
            }
        }
        STD_INSIST(carets == 0);
        STD_INSIST(hasText(bench.dump(), u8"keep"));

        // Re-enabling restores focusability and editing, and Tab now reaches it
        // first in tree order.
        field->setDisabled(false);
        STD_INSIST(field->a11yEnabled());
        STD_INSIST(field->canFocus());
        bench.paint();
        STD_INSIST(bench.handle(keyEvent(cx::Key::Tab)));
        STD_INSIST(bench.root.focused() == field);
        STD_INSIST(bench.handle(keyEvent(cx::Key::Z)));
        STD_INSIST(field->Value() == StringView(u8"keepz"));
    }
}

STD_TEST_SUITE(BricksRow) {
    STD_TEST(LaysChildrenOutHorizontallyAndGrowsTheMarkedOne) {
        Bench bench;
        auto* row = bench.root.make<cx::Row>();
        auto* first = bench.root.make<SizedLeaf>(cx::Size{30.0f, 20.0f});
        auto* second = bench.root.make<SizedLeaf>(cx::Size{40.0f, 10.0f});
        auto* grown = bench.root.make<GrowingLeaf>();

        row->setGap(5.0f);
        row->addChild(first);
        row->addChild(second);
        row->addChild(grown);
        bench.attach(row);

        cx::View plain;

        STD_INSIST(!first->growsInFlex());
        STD_INSIST(!plain.growsInFlex());
        STD_INSIST(grown->growsInFlex());

        const cx::Size measured = row->measure(cx::Constraints{300.0f, 300.0f});
        STD_INSIST(measured.w == 80.0f); // 30 + 5 + 40 + 5 + growing 0
        STD_INSIST(measured.h == 20.0f); // tallest content line, stretched

        bench.layout(cx::Rect{0.0f, 0.0f, 200.0f, 20.0f});
        STD_INSIST(first->bounds().x == 0.0f);
        STD_INSIST(first->bounds().w == 30.0f);
        STD_INSIST(second->bounds().x == 35.0f);
        STD_INSIST(second->bounds().w == 40.0f);
        STD_INSIST(grown->bounds().x == 80.0f);
        STD_INSIST(grown->bounds().w == 120.0f); // 200 - 30 - 5 - 40 - 5
        STD_INSIST(first->bounds().h == 20.0f);
        STD_INSIST(second->bounds().h == 20.0f);
        STD_INSIST(grown->bounds().h == 20.0f);
    }
}

STD_TEST_SUITE(BricksScroll) {
    STD_TEST(ClampsTheWheelAndPaintsAnIndicatorOnlyWhenScrollable) {
        Bench bench;
        auto* scroll = bench.root.make<cx::Scroll>();

        scroll->setContentHeight(300.0f);
        bench.attach(scroll);
        bench.layout(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f});

        STD_INSIST(scroll->scrollable());
        STD_INSIST(scroll->growsInFlex());
        STD_INSIST(scroll->contentSize().h == 300.0f);
        STD_INSIST(scroll->maxScroll().y == 200.0f);
        STD_INSIST(scroll->clipsChildren());

        bench.paint();
        STD_INSIST(hasText(bench.dump(), u8"round "));

        // One notch scrolls away from the user by cx::wheelScrollStep.
        u64 frames = bench.frames();
        STD_INSIST(bench.handle(wheelEvent(cx::Point{50.0f, 50.0f}, 0.0f, -1.0f)));
        STD_INSIST(scroll->scrollOffset().y == cx::wheelScrollStep);
        bench.paint();
        STD_INSIST(bench.frames() - frames == 1);

        // Ten more notches clamp at the content end.
        for (u32 i = 0; i < 10; ++i) {
            bench.handle(wheelEvent(cx::Point{50.0f, 50.0f}, 0.0f, -1.0f));
        }
        STD_INSIST(scroll->scrollOffset().y == 200.0f);
        bench.paint();

        frames = bench.frames();
        STD_INSIST(bench.handle(wheelEvent(cx::Point{50.0f, 50.0f}, 0.0f, -1.0f)));
        STD_INSIST(scroll->scrollOffset().y == 200.0f);
        bench.paint();
        STD_INSIST(bench.frames() == frames);

        // Back to the top, clamped at zero, with no indicator when the content
        // fits the viewport.
        for (u32 i = 0; i < 10; ++i) {
            bench.handle(wheelEvent(cx::Point{50.0f, 50.0f}, 0.0f, 1.0f));
        }
        STD_INSIST(scroll->scrollOffset().y == 0.0f);

        Bench tight;
        auto* small = tight.root.make<cx::Scroll>();

        small->setContentHeight(100.0f);
        tight.attach(small);
        tight.layout(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f});
        STD_INSIST(!small->scrollable());
        tight.paint();
        STD_INSIST(!hasText(tight.dump(), u8"round "));
    }

    STD_TEST(ContentSizeChangeDamagesTheViewport) {
        Bench bench;
        auto* scroll = bench.root.make<StickyProbe>();

        scroll->setExtent(50.0f);
        bench.attach(scroll);
        bench.layout(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f});
        bench.paint();

        cx::Damage consumed;

        bench.root.takeDamage(consumed);
        STD_INSIST(bench.root.damage().empty());

        // The offset stays at zero while the extent changes: the viewport
        // still has to be damaged, or partial presents keep stale pixels.
        scroll->setExtent(150.0f);
        bench.layout(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f});
        STD_INSIST(scroll->scrollOffset().y == 0.0f);

        const cx::Damage damage = bench.root.damage();

        STD_INSIST(!damage.empty());
        const cx::Rect bounds = damage.bounds();

        STD_INSIST(bounds.x == 0.0f);
        STD_INSIST(bounds.y == 0.0f);
        STD_INSIST(bounds.w == 100.0f);
        STD_INSIST(bounds.h == 100.0f);
    }

    STD_TEST(HighResolutionWheelStepsDisarmThePin) {
        Bench bench;
        auto* scroll = bench.root.make<StickyProbe>();

        scroll->setExtent(500.0f);
        scroll->setStickToBottom(true);
        bench.attach(scroll);
        bench.layout(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f});
        STD_INSIST(scroll->scrollOffset().y == 400.0f);
        STD_INSIST(scroll->stickToBottom());

        // A touchpad sends fractions of a notch: 0.25 * wheelScrollStep = 10 px,
        // which is inside the 12 px at-bottom window. Each step must survive
        // the following arrange instead of being snapped back.
        for (u32 i = 0; i < 10; ++i) {
            STD_INSIST(bench.handle(wheelEvent(cx::Point{50.0f, 50.0f}, 0.0f, 0.25f)));
            bench.layout(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f});
            STD_INSIST(scroll->scrollOffset().y == 400.0f - 10.0f * (cx::f32)(i + 1));
            STD_INSIST(!scroll->stickToBottom());
        }

        // Scrolling down with another small step must not re-arm until the
        // bottom is actually reached.
        STD_INSIST(bench.handle(wheelEvent(cx::Point{50.0f, 50.0f}, 0.0f, -0.25f)));
        bench.layout(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f});
        STD_INSIST(scroll->scrollOffset().y == 310.0f);
        STD_INSIST(!scroll->stickToBottom());
    }

    STD_TEST(StickyBottomFollowsGrowthUntilReaderScrollsUp) {
        Bench bench;
        auto* scroll = bench.root.make<StickyProbe>();

        scroll->setExtent(500.0f);
        scroll->setStickToBottom(true);
        bench.attach(scroll);
        bench.layout(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f});
        STD_INSIST(scroll->stickToBottom());
        STD_INSIST(scroll->scrollOffset().y == 400.0f);

        // Streaming growth keeps the reader at the bottom.
        scroll->setExtent(600.0f);
        bench.layout(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f});
        STD_INSIST(scroll->scrollOffset().y == 500.0f);

        // Scrolling up disarms the pin; later growth must not yank the reader.
        scroll->scrollBy(0.0f, -150.0f);
        STD_INSIST(scroll->scrollOffset().y == 350.0f);
        bench.layout(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f});
        STD_INSIST(scroll->scrollOffset().y == 350.0f);
        scroll->setExtent(700.0f);
        bench.layout(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f});
        STD_INSIST(scroll->scrollOffset().y == 350.0f);
        STD_INSIST(!scroll->stickToBottom());

        // Scrolling back to the bottom re-arms it.
        scroll->scrollBy(0.0f, 1000.0f);
        STD_INSIST(scroll->scrollOffset().y == 600.0f);
        bench.layout(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f});
        STD_INSIST(scroll->stickToBottom());
        scroll->setExtent(800.0f);
        bench.layout(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f});
        STD_INSIST(scroll->scrollOffset().y == 700.0f);

        // An explicit scrollToBottom snaps on the next arrange even while the
        // content still has its old extent at call time.
        scroll->scrollBy(0.0f, -300.0f);
        STD_INSIST(scroll->scrollOffset().y == 400.0f);
        scroll->scrollToBottom();
        STD_INSIST(scroll->scrollOffset().y == 700.0f);
        scroll->setExtent(900.0f);
        bench.layout(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f});
        STD_INSIST(scroll->scrollOffset().y == 800.0f);

        // A local expansion (holdScrollOnNextArrange) keeps the offset even
        // while the pin is armed; the next arrange then sees the reader away
        // from the bottom and disarms the pin without yanking.
        scroll->scrollBy(0.0f, 1000.0f);
        STD_INSIST(scroll->scrollOffset().y == 800.0f);
        bench.layout(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f});
        STD_INSIST(scroll->stickToBottom());
        scroll->holdScrollOnNextArrange();
        scroll->setExtent(1000.0f);
        bench.layout(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f});
        STD_INSIST(scroll->scrollOffset().y == 800.0f);
        bench.layout(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f});
        STD_INSIST(scroll->scrollOffset().y == 800.0f);
        STD_INSIST(!scroll->stickToBottom());

        // Sticky is opt-in: a plain scroll stays where the reader left it.
        Bench plain;
        auto* other = plain.root.make<StickyProbe>();

        other->setExtent(500.0f);
        plain.attach(other);
        plain.layout(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f});
        STD_INSIST(other->scrollOffset().y == 0.0f);
        other->setExtent(700.0f);
        plain.layout(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f});
        STD_INSIST(other->scrollOffset().y == 0.0f);
        STD_INSIST(!other->stickToBottom());
    }
}

STD_TEST_SUITE(BricksList) {
    STD_TEST(VirtualizesTenThousandRows) {
        Bench bench;
        auto* list = bench.root.make<cx::List>();
        auto* rows = bench.mem.atom<u32>(10'000u);
        RowPool pool;

        list->setRowHeight(16.0f);
        list->setRowFactory(&makeTestRow, &pool);
        list->bindRows(rows);
        bench.attach(list);
        bench.layout(cx::Rect{0.0f, 0.0f, 200.0f, 160.0f});

        // ceil(160 / 16) = 10 rows fit; the pool is visible + 1 (the contract
        // bound is visible + 2), and it exists before the first frame.
        STD_INSIST(pool.created == 11u);
        STD_INSIST(list->createdRows() == 11u);
        STD_INSIST(list->childCount() == 11u);
        STD_INSIST(list->createdRows() <= 12u);
        STD_INSIST(list->visibleRows() == 10u);
        STD_INSIST(list->contentSize().h == 160'000.0f);
        STD_INSIST(list->scrollable());

        bench.paint();

        u32 minIndex = 0;
        u32 maxIndex = 0;

        STD_INSIST(paintedRows(bench.list, 0.0f, 160.0f, minIndex, maxIndex) == 10u);
        STD_INSIST(minIndex == 0u);
        STD_INSIST(maxIndex == 9u);

        // Every pooled row is attached; the visible slots sit at their true
        // content offset and the spare slot is parked above the content origin,
        // outside the viewport and the clip.
        for (u32 i = 0; i < list->createdRows(); ++i) {
            auto* row = static_cast<TestRow*>(list->child(i));

            STD_INSIST(row->parent() == list);
            STD_INSIST(row->placed());

            if (i < list->visibleRows()) {
                STD_INSIST(row->slot().y == static_cast<cx::f32>(i) * testRowHeight);
                STD_INSIST(row->rowIndex() == i);
            } else {
                STD_INSIST(row->slot().y < 0.0f);
                STD_INSIST(row->rowIndex() == cx::ListRow::noRow);
            }
        }

        // Snapshot the pool identity and the draw-list capacity: a scroll must
        // not create a view, grow the pool or grow the display list.
        cx::ListRow* const first = static_cast<cx::ListRow*>(list->child(0));
        cx::ListRow* const last = static_cast<cx::ListRow*>(list->child(10));
        const u32 createdBefore = pool.created;
        const size_t drawCapacity = bench.list.capacity();
        const stl::ObjPool* const objPool = bench.root.pool().ptr();

        // One wheel notch = 40 px = 2.5 rows: the window becomes 2..12.
        u64 frames = bench.frames();
        STD_INSIST(bench.handle(wheelEvent(cx::Point{100.0f, 80.0f}, 0.0f, -1.0f)));
        bench.layout(cx::Rect{0.0f, 0.0f, 200.0f, 160.0f});
        bench.paint();
        STD_INSIST(bench.frames() - frames == 1);
        STD_INSIST(list->scrollOffset().y == 40.0f);
        STD_INSIST(list->visibleRows() == 11u);
        STD_INSIST(paintedRows(bench.list, 0.0f, 160.0f, minIndex, maxIndex) == 11u);
        STD_INSIST(minIndex == 2u);
        STD_INSIST(maxIndex == 12u);

        // Nothing was allocated, added to the tree or rebound to a new row view.
        STD_INSIST(pool.created == createdBefore);
        STD_INSIST(list->childCount() == 11u);
        STD_INSIST(static_cast<cx::ListRow*>(list->child(0)) == first);
        STD_INSIST(static_cast<cx::ListRow*>(list->child(10)) == last);
        STD_INSIST(bench.list.capacity() == drawCapacity);
        STD_INSIST(bench.root.pool().ptr() == objPool);

        // Scroll to the end: the last row is visible and the first is not.
        frames = bench.frames();
        STD_INSIST(bench.handle(wheelEvent(cx::Point{100.0f, 80.0f}, 0.0f, -10'000.0f)));
        bench.layout(cx::Rect{0.0f, 0.0f, 200.0f, 160.0f});
        bench.paint();
        STD_INSIST(bench.frames() - frames == 1);
        STD_INSIST(list->scrollOffset().y == 159'840.0f);
        STD_INSIST(paintedRows(bench.list, 0.0f, 160.0f, minIndex, maxIndex) == 10u);
        STD_INSIST(minIndex == 9'990u);
        STD_INSIST(maxIndex == 9'999u);

        const Buffer dump = bench.dump();

        STD_INSIST(hasText(dump, u8"\"9999\""));
        STD_INSIST(!hasText(dump, u8"\"0\""));

        // Rows-2 (a new row count) shrinks the window and clamps the offset.
        rows->set(3u);
        bench.layout(cx::Rect{0.0f, 0.0f, 200.0f, 160.0f});
        STD_INSIST(list->scrollOffset().y == 0.0f);
        STD_INSIST(list->contentSize().h == 48.0f);
        STD_INSIST(list->visibleRows() == 3u);
        bench.paint();
        STD_INSIST(paintedRows(bench.list, 0.0f, 160.0f, minIndex, maxIndex) == 3u);
        STD_INSIST(maxIndex == 2u);

        // Idle stays zero frames.
        const u64 idleFrames = bench.frames();
        STD_INSIST(!bench.paint());
        STD_INSIST(bench.frames() == idleFrames);
    }

    STD_TEST(WithoutAFactoryTheListIsEmptyButHasItsExtent) {
        Bench bench;
        auto* list = bench.root.make<cx::List>();
        auto* rows = bench.mem.atom<u32>(5u);

        list->setRowHeight(10.0f);
        list->bindRows(rows);
        bench.attach(list);
        bench.layout(cx::Rect{0.0f, 0.0f, 100.0f, 100.0f});

        STD_INSIST(list->createdRows() == 0u);
        STD_INSIST(list->contentSize().h == 50.0f);
        STD_INSIST(!list->scrollable());

        bench.paint();
        STD_INSIST(bench.list.commands().length() >= 1);
        STD_INSIST(!bench.paint());
    }

    // List inherits the Scroll/View disabled state: a disabled list keeps its
    // rows, its offset and its place, but ViewRoot routes the wheel past it
    // (View::scrollable() is false), nothing is scrolled and no frame is spent.
    // The rows stay in the tree, so the a11y snapshot still walks them.
    STD_TEST(DisabledListIgnoresTheWheelAndKeepsItsRows) {
        Bench bench;
        auto* list = bench.root.make<cx::List>();
        auto* rows = bench.mem.atom<u32>(10'000u);
        RowPool pool;

        list->setRowHeight(16.0f);
        list->setRowFactory(&makeTestRow, &pool);
        list->bindRows(rows);
        bench.attach(list);
        bench.layout(cx::Rect{0.0f, 0.0f, 200.0f, 160.0f});
        bench.paint();
        STD_INSIST(list->scrollable());
        STD_INSIST(pool.created == 11u);

        list->setDisabled(true);
        STD_INSIST(bench.paint());
        STD_INSIST(!list->a11yEnabled());
        STD_INSIST(!list->scrollable());

        // The visible window, the pooled rows and the painted content are
        // untouched; only the scroll indicator is gone (it would advertise a
        // gesture the list no longer accepts).
        STD_INSIST(pool.created == 11u);
        STD_INSIST(list->childCount() == 11u);
        STD_INSIST(list->visibleRows() == 10u);

        u32 minIndex = 0;
        u32 maxIndex = 0;
        u32 rounds = 0;

        for (const cx::DrawCommand& command : bench.list.commands()) {
            if (command.kind == cx::DrawCommandKind::Round) {
                ++rounds;
            }
        }

        STD_INSIST(rounds == 0u);
        STD_INSIST(paintedRows(bench.list, 0.0f, 160.0f, minIndex, maxIndex) == 10u);
        STD_INSIST(minIndex == 0u);

        // A wheel notch is not swallowed by the disabled list: nothing scrolls,
        // nothing is invalidated, and the next paint is the clean no-op frame.
        const u64 frames = bench.frames();
        STD_INSIST(!bench.handle(wheelEvent(cx::Point{100.0f, 80.0f}, 0.0f, -1.0f)));
        STD_INSIST(list->scrollOffset().y == 0.0f);
        STD_INSIST(!bench.paint());
        STD_INSIST(bench.frames() == frames);

        // Re-enabling restores the wheel path; the offset starts where it was.
        list->setDisabled(false);
        bench.paint();
        STD_INSIST(bench.handle(wheelEvent(cx::Point{100.0f, 80.0f}, 0.0f, -1.0f)));
        STD_INSIST(list->scrollOffset().y == cx::wheelScrollStep);
    }
}

STD_TEST_SUITE(BricksContext) {
    STD_TEST(RootsOwnIndependentPresentationState) {
        const cx::ThemeKind globalKind = cx::themeKind();
        const cx::Theme globalTheme = cx::bricksTheme();

        cx::ViewRoot light;
        cx::ViewRoot dark;
        light.setTheme(cx::ThemeKind::Light);
        dark.setTheme(cx::ThemeKind::Dark);

        auto* lightLabel = light.make<cx::Label>();
        auto* darkLabel = dark.make<cx::Label>();
        light.setRoot(lightLabel);
        dark.setRoot(darkLabel);

        STD_INSIST(lightLabel->theme().pageBackground == cx::lightTheme().pageBackground);
        STD_INSIST(darkLabel->theme().pageBackground == cx::darkTheme().pageBackground);
        STD_INSIST(lightLabel->theme().pageBackground != darkLabel->theme().pageBackground);

        // Configuring a root must not leak into the process-wide default.
        STD_INSIST(cx::themeKind() == globalKind);
        STD_INSIST(cx::bricksTheme().pageBackground == globalTheme.pageBackground);

        cx::StubTextBackend localBackend;
        dark.setTextBackend(&localBackend);
        STD_INSIST(&darkLabel->textBackend() == &localBackend);
        STD_INSIST(&lightLabel->textBackend() == &cx::bricksTextBackend());

        cx::Clipboard localClipboard;
        light.setClipboard(&localClipboard);
        localClipboard.set(stl::StringView(u8"local"));
        STD_INSIST(&lightLabel->clipboard() == &localClipboard);
        STD_INSIST(lightLabel->clipboard().text() == stl::StringView(u8"local"));
        STD_INSIST(&darkLabel->clipboard() == &cx::clipboard());
    }
}
