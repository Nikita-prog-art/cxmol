#include <mol/bricks/string.h>
#include <mol/paint/draw_list.h>
#include <mol/view/view.h>

#include <std/tst/ut.h>

using namespace stl;

namespace {
    cx::ViewRoot& testRoot() { static cx::ViewRoot root; return root; }

    cx::Event compositionEvent(cx::EventType type, cx::StringView text, u32 caret = cx::noTextCaret) {
        cx::Event event{};
        event.type = type;
        event.text = text;
        event.textCaret = caret;

        return event;
    }

    // The 1 px caret rectangle among the display-list commands, or an empty one.
    cx::Rect paintedCaret(cx::DrawList const& list) {
        for (size_t i = 0; i < list.size(); ++i) {
            const cx::DrawCommand& command = list.commands()[i];

            if (command.kind == cx::DrawCommandKind::Rect && command.rect.w == 1.0f) {
                return command.rect;
            }
        }

        return cx::Rect{};
    }

    bool paintsText(cx::DrawList const& list, cx::StringView expected) {
        for (size_t i = 0; i < list.size(); ++i) {
            const cx::DrawCommand& command = list.commands()[i];

            if (command.kind == cx::DrawCommandKind::Text && command.text == expected) {
                return true;
            }
        }

        return false;
    }
}

STD_TEST_SUITE(BricksStringIme) {
    STD_TEST(PreviewIsPaintedCommitFoldsItIn) {
        cx::String field;
        field.useContext(testRoot().context());

        cx::ViewRoot root;
        root.setRoot(&field);
        field.arrange(cx::Rect{0.0f, 0.0f, 200.0f, 32.0f});

        field.onEvent(compositionEvent(cx::EventType::CompositionStart, u8"k"));
        STD_INSIST(field.composing());
        STD_INSIST(field.composition() == u8"k");

        cx::DrawList list;
        root.paint(list);
        STD_INSIST(paintsText(list, u8"k"));

        field.onEvent(compositionEvent(cx::EventType::CompositionUpdate, u8"ka"));
        STD_INSIST(field.composition() == u8"ka");

        field.onEvent(compositionEvent(cx::EventType::CompositionCommit, u8"か"));
        STD_INSIST(!field.composing());
        STD_INSIST(field.Value() == u8"か");

        root.setRoot(nullptr);
    }

    STD_TEST(CancelRestoresThePreviousValue) {
        cx::String field;
        field.useContext(testRoot().context());
        field.setValue(u8"ab");
        field.onEvent(compositionEvent(cx::EventType::CompositionStart, u8"xy"));
        STD_INSIST(field.composing());

        field.onEvent(compositionEvent(cx::EventType::CompositionCancel, u8""));
        STD_INSIST(!field.composing());
        STD_INSIST(field.Value() == u8"ab");
        STD_INSIST(field.composition().empty());
    }

    // The published caret (an embedding adapter turns it into Qt's
    // ImCursorRectangle or the GTK candidate-window location) must be the same
    // rectangle paint() draws and must follow the value, the preview and focus.
    STD_TEST(CaretRectIsEmptyUnfocusedAndFollowsTheCaret) {
        cx::String field;
        field.useContext(testRoot().context());

        cx::ViewRoot root;
        root.setRoot(&field);
        field.arrange(cx::Rect{10.0f, 20.0f, 200.0f, 32.0f});

        // Not focused: there is no caret to show, so no candidate window either.
        STD_INSIST(field.caretRect().w == 0.0f);
        STD_INSIST(!field.focused());

        STD_INSIST(field.focus());

        const cx::Rect empty = field.caretRect();
        STD_INSIST(empty.w == 1.0f && empty.h > 0.0f);
        STD_INSIST(empty.x >= 10.0f && empty.x <= 210.0f);
        STD_INSIST(empty.y >= 20.0f && empty.y + empty.h <= 52.0f);

        // Typing moves the caret to the end of the value.
        field.setValue(u8"ab");
        const cx::Rect end = field.caretRect();
        STD_INSIST(end.x > empty.x);

        // A preview replaces the value, so the caret sits at the preview's end.
        field.onEvent(compositionEvent(cx::EventType::CompositionStart, u8"か"));
        STD_INSIST(field.caretRect().x != end.x);

        // Cancelling restores the value and the caret with it.
        field.onEvent(compositionEvent(cx::EventType::CompositionCancel, u8""));
        STD_INSIST(field.caretRect().x == end.x);

        root.setRoot(nullptr);
    }

    // B16: the preview is not always "caret at the end". The IME reports its
    // cursor inside the preedit (Event::textCaret, a UTF-8 byte offset), the
    // caret is painted and published there, and the commit still inserts the
    // whole preview. Paint and caretRect() share one geometry function, so the
    // painted rectangle is the published one.
    STD_TEST(CompositionCaretFollowsTheImeCursor) {
        cx::String field;
        field.useContext(testRoot().context());

        cx::ViewRoot root;
        root.setRoot(&field);
        field.arrange(cx::Rect{10.0f, 20.0f, 200.0f, 32.0f});
        STD_INSIST(field.focus());

        cx::DrawList list;
        STD_INSIST(root.paint(list));

        const cx::Rect start = field.caretRect();
        STD_INSIST(start.w == 1.0f);

        // "かき" with the cursor after the first character: three UTF-8 bytes.
        field.onEvent(compositionEvent(cx::EventType::CompositionStart, u8"かき", 3));
        STD_INSIST(field.composing());
        STD_INSIST(field.composition() == u8"かき");
        STD_INSIST(field.compositionCaret() == 3);

        const cx::Rect middle = field.caretRect();
        STD_INSIST(middle.x > start.x);

        // The painted caret is exactly the published rectangle. A DrawList is
        // append-only, so it is cleared to keep one frame's commands.
        list.clear();
        STD_INSIST(root.paint(list));
        const cx::Rect painted = paintedCaret(list);
        STD_INSIST(painted.x == middle.x && painted.y == middle.y);
        STD_INSIST(painted.h == middle.h);

        // No reported cursor means the end of the preview, one character later.
        field.onEvent(compositionEvent(cx::EventType::CompositionUpdate, u8"かき"));
        STD_INSIST(field.compositionCaret() == 6);
        STD_INSIST(field.caretRect().x > middle.x);

        // A byte offset inside a code point snaps back to its start...
        field.onEvent(compositionEvent(cx::EventType::CompositionUpdate, u8"かき", 4));
        STD_INSIST(field.compositionCaret() == 3);

        // ... and a combining mark is not a caret position either: "e" + U+0301
        // is one editing cluster, so offset 1 floors to 0.
        field.onEvent(compositionEvent(cx::EventType::CompositionUpdate, u8"e\xcc\x81", 1));
        STD_INSIST(field.compositionCaret() == 0);

        // A stale offset from before a truncated preview clamps to the preview.
        field.onEvent(compositionEvent(cx::EventType::CompositionUpdate, u8"かき", 99));
        STD_INSIST(field.compositionCaret() == 6);

        // The preview cursor does not split the commit: all six bytes land in the
        // value, in one frame.
        field.onEvent(compositionEvent(cx::EventType::CompositionUpdate, u8"かき", 3));
        const u64 frames = root.frame().frames();
        field.onEvent(compositionEvent(cx::EventType::CompositionCommit, u8"かき"));

        STD_INSIST(!field.composing());
        STD_INSIST(field.compositionCaret() == 0);
        STD_INSIST(field.Value() == u8"かき");
        STD_INSIST(field.caret() == 6);
        list.clear();
        STD_INSIST(root.paint(list));
        STD_INSIST(root.frame().frames() == frames + 1u);
        STD_INSIST(paintedCaret(list).x > middle.x);

        root.setRoot(nullptr);
    }
}
