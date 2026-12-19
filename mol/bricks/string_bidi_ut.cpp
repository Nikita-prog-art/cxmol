// B6: caret geometry in mixed runs. The caret must come from the shaped glyph
// positions, not from measure(prefix): at the boundary before an RTL run the
// logical offset is at the run's right edge, while measure(prefix) reports the
// left edge. The byte offset stays logical.
//
// This test is red on the pre-B6 code: it expected the measure(prefix) x, which
// is one Hebrew word width to the left.

#include <mol/bricks/string.h>

#include <mol/bricks/theme.h>
#include <mol/paint/draw_list.h>
#include <mol/text/text.h>
#include <mol/view/view.h>

#include <std/tst/ut.h>

using namespace stl;

namespace {
    cx::ViewRoot& testRoot() { static cx::ViewRoot root; return root; }

    // "abc " + Hebrew alef/bet/gimel: 7 clusters, 10 bytes.
    const cx::StringView mixed = u8"abc \u05D0\u05D1\u05D2";

    bool near(cx::f32 a, cx::f32 b) {
        const cx::f32 diff = a > b ? a - b : b - a;

        return diff <= 0.01f;
    }

    cx::Event keyEvent(cx::Key key) {
        cx::Event event{};

        event.type = cx::EventType::KeyDown;
        event.key = key;

        return event;
    }

    const cx::DrawCommand* caretCommand(cx::DrawList const& list) {
        for (const cx::DrawCommand& command : list.commands()) {
            if (command.kind == cx::DrawCommandKind::Rect && command.rect.w == 1.0f) {
                return &command;
            }
        }

        return nullptr;
    }

    const cx::DrawCommand* textCommand(cx::DrawList const& list, cx::StringView text) {
        for (const cx::DrawCommand& command : list.commands()) {
            if (command.kind == cx::DrawCommandKind::Text && command.text == text) {
                return &command;
            }
        }

        return nullptr;
    }

    const cx::DrawCommand* selectionCommand(cx::DrawList const& list) {
        const cx::Color selection = testRoot().theme().selection;

        for (const cx::DrawCommand& command : list.commands()) {
            if (command.kind == cx::DrawCommandKind::Rect && command.color.r == selection.r && command.color.g == selection.g && command.color.b == selection.b && command.color.a == selection.a) {
                return &command;
            }
        }

        return nullptr;
    }
}

STD_TEST_SUITE(BricksStringBidi) {
    STD_TEST(MixedRunCaretUsesTheShapedVisualPosition) {
        testRoot().setTextBackend(nullptr);

        cx::String field;

        field.useContext(testRoot().context());
        cx::ViewRoot root;
        cx::DrawList list;

        root.setRoot(&field);
        field.arrange(cx::Rect{0.0f, 0.0f, 200.0f, 32.0f});
        field.setValue(mixed);
        STD_INSIST(field.focus());

        const cx::Theme& theme = testRoot().theme();
        const cx::f32 originX = theme.focusRingWidth + theme.insetX;

        // Caret at byte 4 is the logical boundary before alef; alef is the
        // rightmost glyph of the reversed Hebrew run, so the caret sits at the
        // run's right edge (origin + whole run width).
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Home)));

        for (u32 i = 0; i < 4; ++i) {
            STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Right)));
        }
        STD_INSIST(field.caret() == 4);

        list.clear();
        STD_INSIST(root.paint(list));

        const cx::DrawCommand* caret = caretCommand(list);
        STD_INSIST(caret != nullptr);
        STD_INSIST(near(caret->rect.x, originX + 7.0f * cx::stubTextMetrics.advance));

        // Caret at byte 6 is between bet and gimel: gimel is the leftmost
        // Hebrew glyph, so the caret sits at gimel's right edge, one advance
        // less than the run's right edge.
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Right)));
        STD_INSIST(field.caret() == 6);

        list.clear();
        STD_INSIST(root.paint(list));

        caret = caretCommand(list);
        STD_INSIST(caret != nullptr);
        STD_INSIST(near(caret->rect.x, originX + 6.0f * cx::stubTextMetrics.advance));

        root.setRoot(nullptr);
    }

    STD_TEST(MixedRunCaretAtTheLogicalEndStaysVisual) {
        testRoot().setTextBackend(nullptr);

        cx::String field;

        field.useContext(testRoot().context());
        cx::ViewRoot root;
        cx::DrawList list;

        root.setRoot(&field);
        field.arrange(cx::Rect{0.0f, 0.0f, 200.0f, 32.0f});
        field.setValue(mixed);
        STD_INSIST(field.focus());

        const cx::Theme& theme = testRoot().theme();
        const cx::f32 originX = theme.focusRingWidth + theme.insetX;

        // setValue() leaves the caret at the logical end: after gimel, which is
        // the leftmost glyph of the Hebrew run, so the caret sits at the left
        // edge of that glyph.
        list.clear();
        STD_INSIST(root.paint(list));

        const cx::DrawCommand* caret = caretCommand(list);
        STD_INSIST(caret != nullptr);
        STD_INSIST(near(caret->rect.x, originX + 4.0f * cx::stubTextMetrics.advance));

        root.setRoot(nullptr);
    }

    STD_TEST(AlignEndAndCenterMoveTheRunAndItsCaret) {
        testRoot().setTextBackend(nullptr);

        const cx::Theme& theme = testRoot().theme();
        const cx::f32 innerX = theme.focusRingWidth;
        const cx::f32 innerWidth = 200.0f - 2.0f * theme.focusRingWidth;
        const cx::f32 valueWidth = 3.0f * cx::stubTextMetrics.advance;

        auto paintField = [&](cx::String& field, cx::ViewRoot& root, cx::DrawList& list) {
            list.clear();
            STD_INSIST(root.paint(list));
        };

        {
            cx::String field;
            field.useContext(testRoot().context());
            cx::ViewRoot root;
            cx::DrawList list;

            root.setRoot(&field);
            field.arrange(cx::Rect{0.0f, 0.0f, 200.0f, 32.0f});
            field.setValue(u8"abc");
            STD_INSIST(field.focus());
            paintField(field, root, list);

            const cx::DrawCommand* text = textCommand(list, u8"abc");
            const cx::DrawCommand* caret = caretCommand(list);

            STD_INSIST(text != nullptr && caret != nullptr);
            STD_INSIST(near(text->point.x, innerX + theme.insetX));
            STD_INSIST(near(caret->rect.x, innerX + theme.insetX + valueWidth));

            // The published IME caret is the painted rectangle.
            const cx::Rect published = field.caretRect();

            STD_INSIST(near(published.x, caret->rect.x));
            STD_INSIST(near(published.y, caret->rect.y));

            field.setAlign(cx::TextAlign::End);
            paintField(field, root, list);

            text = textCommand(list, u8"abc");
            caret = caretCommand(list);
            STD_INSIST(text != nullptr && caret != nullptr);
            STD_INSIST(near(text->point.x, innerX + innerWidth - theme.insetX - valueWidth));
            STD_INSIST(near(caret->rect.x, innerX + innerWidth - theme.insetX));
            STD_INSIST(near(field.caretRect().x, caret->rect.x));

            field.setAlign(cx::TextAlign::Center);
            paintField(field, root, list);

            text = textCommand(list, u8"abc");
            const cx::f32 center = innerX + theme.insetX + (innerWidth - 2.0f * theme.insetX - valueWidth) * 0.5f;

            STD_INSIST(text != nullptr);
            STD_INSIST(near(text->point.x, center));

            root.setRoot(nullptr);
        }

        {
            // An RTL value with End starts at the left; its caret at the logical
            // end is still the visual left edge of the run.
            cx::String field;
            field.useContext(testRoot().context());
            cx::ViewRoot root;
            cx::DrawList list;

            root.setRoot(&field);
            field.arrange(cx::Rect{0.0f, 0.0f, 200.0f, 32.0f});
            field.setValue(u8"\u05E9\u05DC\u05D5\u05DD");
            field.setAlign(cx::TextAlign::End);
            STD_INSIST(field.focus());
            paintField(field, root, list);

            const cx::DrawCommand* text = textCommand(list, field.Value());
            const cx::DrawCommand* caret = caretCommand(list);

            STD_INSIST(text != nullptr && caret != nullptr);
            STD_INSIST(near(text->point.x, innerX + theme.insetX));
            STD_INSIST(near(caret->rect.x, innerX + theme.insetX));

            root.setRoot(nullptr);
        }
    }

    STD_TEST(MixedSelectionHighlightFollowsTheShapedCaretMapping) {
        testRoot().setTextBackend(nullptr);

        cx::String field;

        field.useContext(testRoot().context());
        cx::ViewRoot root;
        cx::DrawList list;

        root.setRoot(&field);
        field.arrange(cx::Rect{0.0f, 0.0f, 200.0f, 32.0f});
        field.setValue(mixed);
        STD_INSIST(field.focus());

        const cx::Theme& theme = testRoot().theme();
        const cx::f32 originX = theme.focusRingWidth + theme.insetX;
        const cx::f32 advance = cx::stubTextMetrics.advance;

        // Select only alef: byte [4, 6). It is the rightmost Hebrew glyph, so the
        // highlight is the advance just left of the run's right edge
        // (32 px .. 40 px from the origin), not the logical prefix
        // [0, 4) / [0, 6) the old measure(prefix) span would have painted.
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Home)));

        for (u32 i = 0; i < 4; ++i) {
            STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Right)));
        }

        cx::Event shiftRight = keyEvent(cx::Key::Right);

        shiftRight.mods = cx::Mods::Shift;
        STD_INSIST(field.onKeyDown(shiftRight));
        STD_INSIST(field.selectionBegin() == 4 && field.selectionEnd() == 6);

        list.clear();
        STD_INSIST(root.paint(list));

        const cx::DrawCommand* selection = selectionCommand(list);

        STD_INSIST(selection != nullptr);
        STD_INSIST(near(selection->rect.x, originX + 6.0f * advance));
        STD_INSIST(near(selection->rect.w, advance));

        // And the caret at the same end of the selection sits on the highlight's
        // left edge, which is the visual boundary before alef.
        const cx::DrawCommand* caret = caretCommand(list);

        STD_INSIST(caret != nullptr);
        STD_INSIST(near(caret->rect.x, originX + 6.0f * advance));

        root.setRoot(nullptr);
    }
}
