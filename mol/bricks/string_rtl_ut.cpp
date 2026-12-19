// M5c: RTL editing in the String brick. These tests drive the real key and
// composition events, so they cover caret movement, cluster-safe deletion,
// IME-commit (paste-like) insertion of RTL text and the paragraph-aligned
// painting that follows the base direction.

#include <mol/bricks/string.h>

#include <mol/bricks/theme.h>
#include <mol/paint/draw_list.h>
#include <mol/text/text.h>
#include <mol/view/view.h>

#include <std/tst/ut.h>

using namespace stl;

namespace {
    cx::ViewRoot& testRoot() { static cx::ViewRoot root; return root; }

    // Hebrew "shalom" (U+05E9 U+05DC U+05D5 U+05DD): 8 bytes, 4 clusters.
    const cx::StringView hebrewShalom = u8"\u05E9\u05DC\u05D5\u05DD";
    // Arabic "salam" (U+0633 U+0644 U+0627 U+0645): 8 bytes.
    const cx::StringView arabicSalam = u8"\u0633\u0644\u0627\u0645";

    cx::Event keyEvent(cx::Key key, cx::Mods mods = cx::Mods::None) {
        cx::Event event{};

        event.type = cx::EventType::KeyDown;
        event.key = key;
        event.mods = mods;

        return event;
    }

    cx::Event compositionEvent(cx::EventType type, cx::StringView text) {
        cx::Event event{};

        event.type = type;
        event.text = text;

        return event;
    }

    // Structural UTF-8 validity: no continuation byte starts a sequence and no
    // sequence is truncated. The string field must never leave bytes in this
    // state after an edit.
    bool validUtf8(cx::StringView text) {
        size_t index = 0;

        while (index < text.length()) {
            const u8 lead = text[index];
            size_t extra = 0;

            if (lead < 0x80u) {
                ++index;
                continue;
            }
            if ((lead & 0xE0u) == 0xC0u) {
                extra = 1;
            } else if ((lead & 0xF0u) == 0xE0u) {
                extra = 2;
            } else if ((lead & 0xF8u) == 0xF0u) {
                extra = 3;
            } else {
                return false;
            }

            if (index + extra >= text.length()) {
                return false;
            }
            for (size_t offset = 1; offset <= extra; ++offset) {
                if ((text[index + offset] & 0xC0u) != 0x80u) {
                    return false;
                }
            }

            index += extra + 1;
        }

        return true;
    }

    const cx::DrawCommand* textCommand(cx::DrawList const& list, cx::StringView text) {
        for (const cx::DrawCommand& command : list.commands()) {
            if (command.kind == cx::DrawCommandKind::Text && command.text == text) {
                return &command;
            }
        }

        return nullptr;
    }

    const cx::DrawCommand* caretCommand(cx::DrawList const& list) {
        for (const cx::DrawCommand& command : list.commands()) {
            if (command.kind == cx::DrawCommandKind::Rect && command.rect.w == 1.0f) {
                return &command;
            }
        }

        return nullptr;
    }

    bool same(const cx::StringView& left, const cx::StringView& right) {
        return left == right;
    }

    bool near(cx::f32 a, cx::f32 b) {
        const cx::f32 diff = a > b ? a - b : b - a;

        return diff <= 0.01f;
    }
}

STD_TEST_SUITE(BricksStringRtl) {
    STD_TEST(LtrCaretMovesByClusterNotByte) {
        cx::String field;
        field.useContext(testRoot().context());
        field.setValue(u8"caf\u00E9");  // c a f é(2 bytes)
        STD_INSIST(field.caret() == 5);

        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Left)));
        STD_INSIST(field.caret() == 3);
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Left)));
        STD_INSIST(field.caret() == 2);
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Right)));
        STD_INSIST(field.caret() == 3);
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Right)));
        STD_INSIST(field.caret() == 5);
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Right)));
        STD_INSIST(field.caret() == 5);
        STD_INSIST(same(field.Value(), u8"caf\u00E9"));
    }

    STD_TEST(RtlCaretMovesByClusterInVisualOrder) {
        cx::String field;
        field.useContext(testRoot().context());
        field.setValue(hebrewShalom);
        STD_INSIST(field.caret() == 8);

        // In RTL text Right moves the caret leftwards on screen, i.e. towards
        // the logical start; Left moves it towards the logical end.
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Right)));
        STD_INSIST(field.caret() == 6);
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Right)));
        STD_INSIST(field.caret() == 4);
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Left)));
        STD_INSIST(field.caret() == 6);
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Left)));
        STD_INSIST(field.caret() == 8);
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Left)));
        STD_INSIST(field.caret() == 8);
        STD_INSIST(same(field.Value(), hebrewShalom));

        // No caret position is ever a UTF-8 continuation byte.
        for (u32 index = 0; index < 4; ++index) {
            STD_INSIST(field.caret() == field.Value().length() || (field.Value()[field.caret()] & 0xC0u) != 0x80u);
            STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Right)));
        }
        STD_INSIST(field.caret() == 0);
    }

    STD_TEST(RtlBackspaceDeletesWholeCluster) {
        cx::String field;
        field.useContext(testRoot().context());
        field.setValue(hebrewShalom);

        // caret 4 sits between lamed (bytes 2..3) and vav (4..5); Backspace
        // removes lamed as a whole, never a single byte.
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Right)));
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Right)));
        STD_INSIST(field.caret() == 4);
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Backspace)));
        STD_INSIST(field.caret() == 2);
        STD_INSIST(field.Value().length() == 6);
        STD_INSIST(validUtf8(field.Value()));

        static const u8 expected[] = {static_cast<u8>(0xD7), static_cast<u8>(0xA9), static_cast<u8>(0xD7), static_cast<u8>(0x95), static_cast<u8>(0xD7), static_cast<u8>(0x9D)};
        STD_INSIST(same(field.Value(), cx::StringView(expected, sizeof(expected))));

        // Backspace at the logical start is consumed and changes nothing.
        while (field.caret() > 0) {
            STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Right)));
        }
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Backspace)));
        STD_INSIST(field.caret() == 0);
        STD_INSIST(field.Value().length() == 6);
    }

    STD_TEST(RtlTypingInsertsAtTheCaret) {
        cx::String field;
        field.useContext(testRoot().context());
        field.setValue(hebrewShalom);

        // caret 6 is before the final mem: typing inserts there, not at the end.
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Right)));
        STD_INSIST(field.caret() == 6);
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::A)));
        STD_INSIST(field.caret() == 7);
        STD_INSIST(field.Value().length() == 9);

        static const u8 expected[] = {static_cast<u8>(0xD7), static_cast<u8>(0xA9), static_cast<u8>(0xD7), static_cast<u8>(0x9C), static_cast<u8>(0xD7), static_cast<u8>(0x95), static_cast<u8>(0x61), static_cast<u8>(0xD7), static_cast<u8>(0x9D)};
        STD_INSIST(same(field.Value(), cx::StringView(expected, sizeof(expected))));
        STD_INSIST(validUtf8(field.Value()));
    }

    STD_TEST(DeletingRtlTextNeverSplitsUtf8) {
        static const u8 mixed[] = {
            static_cast<u8>(0xD7), static_cast<u8>(0xA9), static_cast<u8>(0xD7), static_cast<u8>(0x9C), static_cast<u8>(0xD7), static_cast<u8>(0x95), static_cast<u8>(0xD7), static_cast<u8>(0x9D), static_cast<u8>(0x20),
            static_cast<u8>(0xD8), static_cast<u8>(0xB3), static_cast<u8>(0xD9), static_cast<u8>(0x84), static_cast<u8>(0xD8), static_cast<u8>(0xA7), static_cast<u8>(0xD9), static_cast<u8>(0x85),
        };
        const cx::StringView text(mixed, sizeof(mixed));

        cx::String field;

        field.useContext(testRoot().context());
        field.setValue(text);
        STD_INSIST(validUtf8(field.Value()));
        STD_INSIST(field.caret() == text.length());

        u32 previous = field.caret();

        while (!field.Value().empty()) {
            STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Backspace)));
            STD_INSIST(validUtf8(field.Value()));
            STD_INSIST(field.caret() == field.Value().length());
            STD_INSIST(field.caret() < previous);
            previous = field.caret();
        }

        STD_INSIST(field.caret() == 0);
        STD_INSIST(field.Value().empty());
    }

    STD_TEST(CompositionCommitActsLikePasteAtTheCaret) {
        cx::String field;
        field.useContext(testRoot().context());
        field.setValue(u8"ab");
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Left)));
        STD_INSIST(field.caret() == 1);

        // The IME/host paste path: arbitrary UTF-8 arrives as a composition and
        // is committed at the caret.
        STD_INSIST(field.onEvent(compositionEvent(cx::EventType::CompositionStart, hebrewShalom)));
        STD_INSIST(field.composing());
        STD_INSIST(field.composition() == hebrewShalom);
        STD_INSIST(field.onEvent(compositionEvent(cx::EventType::CompositionUpdate, hebrewShalom)));
        STD_INSIST(field.onEvent(compositionEvent(cx::EventType::CompositionCommit, hebrewShalom)));

        static const u8 expected[] = {
            static_cast<u8>(0x61),
            static_cast<u8>(0xD7), static_cast<u8>(0xA9), static_cast<u8>(0xD7), static_cast<u8>(0x9C), static_cast<u8>(0xD7), static_cast<u8>(0x95), static_cast<u8>(0xD7), static_cast<u8>(0x9D),
            static_cast<u8>(0x62),
        };

        STD_INSIST(!field.composing());
        STD_INSIST(field.composition().empty());
        STD_INSIST(same(field.Value(), cx::StringView(expected, sizeof(expected))));
        STD_INSIST(field.caret() == 9);
        STD_INSIST(validUtf8(field.Value()));
    }

    STD_TEST(RtlValuePaintsRightAlignedWithTheCaretAtTheReadingEnd) {
        testRoot().setTextBackend(nullptr);

        cx::String field;

        field.useContext(testRoot().context());
        cx::ViewRoot root;
        cx::DrawList list;

        root.setRoot(&field);
        field.arrange(cx::Rect{0.0f, 0.0f, 200.0f, 32.0f});
        field.setValue(hebrewShalom);
        STD_INSIST(field.focus());

        const cx::Theme& theme = testRoot().theme();
        const cx::f32 innerX = theme.focusRingWidth;
        const cx::f32 innerWidth = 200.0f - 2.0f * theme.focusRingWidth;
        const cx::f32 valueWidth = 4.0f * cx::stubTextMetrics.advance;
        const cx::f32 expectedOrigin = innerX + innerWidth - theme.insetX - valueWidth;

        list.clear();
        STD_INSIST(root.paint(list));

        const cx::DrawCommand* text = textCommand(list, hebrewShalom);
        const cx::DrawCommand* caret = caretCommand(list);
        STD_INSIST(text != nullptr && caret != nullptr);
        STD_INSIST(text->point.x > 100.0f);
        STD_INSIST(near(text->point.x, expectedOrigin));
        // The caret sits at the logical end of an RTL run: the run's left edge.
        STD_INSIST(near(caret->rect.x, text->point.x));

        // Moving the caret logically backwards moves it one cluster to the
        // right on screen.
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Right)));
        list.clear();
        STD_INSIST(root.paint(list));

        text = textCommand(list, hebrewShalom);
        caret = caretCommand(list);
        STD_INSIST(text != nullptr && caret != nullptr);
        STD_INSIST(near(caret->rect.x, text->point.x + cx::stubTextMetrics.advance));
        STD_INSIST(caret->rect.h > 0.0f);

        root.setRoot(nullptr);
    }

    STD_TEST(LtrValueStillPaintsLeftAligned) {
        testRoot().setTextBackend(nullptr);

        cx::String field;

        field.useContext(testRoot().context());
        cx::ViewRoot root;
        cx::DrawList list;

        root.setRoot(&field);
        field.arrange(cx::Rect{0.0f, 0.0f, 200.0f, 32.0f});
        field.setValue(u8"abc");
        STD_INSIST(field.focus());

        const cx::Theme& theme = testRoot().theme();
        const cx::f32 expectedOrigin = theme.focusRingWidth + theme.insetX;

        list.clear();
        STD_INSIST(root.paint(list));

        const cx::DrawCommand* text = textCommand(list, u8"abc");
        const cx::DrawCommand* caret = caretCommand(list);
        STD_INSIST(text != nullptr && caret != nullptr);
        STD_INSIST(near(text->point.x, expectedOrigin));
        STD_INSIST(near(caret->rect.x, text->point.x + 3.0f * cx::stubTextMetrics.advance));

        root.setRoot(nullptr);
    }
}
