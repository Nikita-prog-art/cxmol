#include <mol/bricks/string.h>
#include <mol/paint/draw_list.h>
#include <mol/view/view.h>

#include <std/tst/ut.h>

using namespace stl;

namespace {
    cx::Event compositionEvent(cx::EventType type, cx::StringView text) {
        cx::Event event{};
        event.type = type;
        event.text = text;

        return event;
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
        field.setValue(u8"ab");
        field.onEvent(compositionEvent(cx::EventType::CompositionStart, u8"xy"));
        STD_INSIST(field.composing());

        field.onEvent(compositionEvent(cx::EventType::CompositionCancel, u8""));
        STD_INSIST(!field.composing());
        STD_INSIST(field.Value() == u8"ab");
        STD_INSIST(field.composition().empty());
    }
}
