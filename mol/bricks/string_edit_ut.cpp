// B8: String editing gaps. Everything here drives the field through real key
// and composition events, so the tests cover the same path an app sees. The
// invariants are inline: every value and every preview must be structurally
// valid UTF-8 (no continuation byte starts a sequence, no sequence is cut
// short), and edits never step inside a cluster.

#include <mol/bricks/string.h>

#include <mol/paint/draw_list.h>
#include <mol/view/view.h>

#include <std/tst/ut.h>

using namespace stl;

namespace {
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
    // sequence is truncated. The stored value must never be in this state after
    // any edit.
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

    // 63 ASCII bytes: one short of the value capacity, so appending a two-byte
    // cluster makes the next limit land on its lead byte.
    void fillAscii(u8* out, u32 count, u8 byte = u8'a') {
        for (u32 i = 0; i < count; ++i) {
            out[i] = byte;
        }
    }
}

STD_TEST_SUITE(BricksStringEdit) {
    STD_TEST(SetValueTruncatesOnAClusterBoundary) {
        u8 text[65];
        fillAscii(text, 63);
        text[63] = static_cast<u8>(0xC3);  // é = C3 A9: a byte cut at 64 would
        text[64] = static_cast<u8>(0xA9);  // store the lead byte alone.

        cx::String field;
        field.setValue(cx::StringView(text, sizeof(text)));

        STD_INSIST(field.Value().length() == 63);
        STD_INSIST(validUtf8(field.Value()));
        STD_INSIST(field.Value() == cx::StringView(text, 63));
        STD_INSIST(field.caret() == 63);
    }

    STD_TEST(SetValueTruncatesAFourByteCluster) {
        u8 text[66];
        fillAscii(text, 62);
        text[62] = static_cast<u8>(0xF0);  // U+1F600 = F0 9F 98 80: a byte cut
        text[63] = static_cast<u8>(0x9F);  // at 64 falls inside its lead bytes,
        text[64] = static_cast<u8>(0x98);  // so the whole code point is dropped
        text[65] = static_cast<u8>(0x80);  // rather than stored half-decoded.

        cx::String field;
        field.setValue(cx::StringView(text, 64));  // 62 ASCII + 2 of 4 bytes

        // The two leading bytes belong to one cluster and cannot be stored.
        STD_INSIST(field.Value().length() == 62);
        STD_INSIST(validUtf8(field.Value()));
        STD_INSIST(field.Value() == cx::StringView(text, 62));

        field.setValue(cx::StringView(text, sizeof(text)));

        // 62 ASCII + the whole emoji: exactly 66 bytes, truncated to 62.
        STD_INSIST(field.Value().length() == 62);
        STD_INSIST(validUtf8(field.Value()));
    }

    STD_TEST(SetValueDropsAnIncompleteTrailingSequence) {
        static const u8 broken[] = {u8'a', u8'b', static_cast<u8>(0xC3)};

        cx::String field;
        field.setValue(cx::StringView(broken, sizeof(broken)));

        // The source itself ends mid-sequence: the field stores the valid
        // prefix instead of a dangling lead byte.
        STD_INSIST(field.Value().length() == 2);
        STD_INSIST(field.Value() == cx::StringView(broken, 2));
        STD_INSIST(validUtf8(field.Value()));
        STD_INSIST(field.caret() == 2);
    }

    STD_TEST(SetValueKeepsAValueThatFitsExactly) {
        u8 text[63];
        fillAscii(text, 61);
        text[61] = static_cast<u8>(0xC3);
        text[62] = static_cast<u8>(0xA9);

        cx::String field;
        field.setValue(cx::StringView(text, sizeof(text)));

        STD_INSIST(field.Value().length() == 63);
        STD_INSIST(field.Value() == cx::StringView(text, sizeof(text)));
        STD_INSIST(validUtf8(field.Value()));
    }

    STD_TEST(CompositionPreviewNeverEndsInsideACodePoint) {
        u8 text[65];
        fillAscii(text, 63);
        text[63] = static_cast<u8>(0xC3);
        text[64] = static_cast<u8>(0xA9);

        cx::String field;
        field.onEvent(compositionEvent(cx::EventType::CompositionStart, cx::StringView(text, sizeof(text))));

        STD_INSIST(field.composing());
        STD_INSIST(field.composition().length() == 63);
        STD_INSIST(validUtf8(field.composition()));

        field.onEvent(compositionEvent(cx::EventType::CompositionCommit, cx::StringView(text, sizeof(text))));

        STD_INSIST(!field.composing());
        STD_INSIST(field.Value().length() == 63);
        STD_INSIST(validUtf8(field.Value()));
        STD_INSIST(field.Value() == cx::StringView(text, 63));
    }

    STD_TEST(CompositionFillsTheRemainingCapacityExactly) {
        u8 xs[cx::String::valueCapacity];
        fillAscii(xs, sizeof(xs), u8'x');

        cx::String field;
        field.setValue(u8"abc");

        // 3 stored + 61 bytes of room: a 64-byte commit fills the buffer to the
        // last byte instead of dropping one whole cluster more than it must.
        field.onEvent(compositionEvent(cx::EventType::CompositionStart, cx::StringView(xs, sizeof(xs))));
        field.onEvent(compositionEvent(cx::EventType::CompositionCommit, cx::StringView(xs, sizeof(xs))));

        STD_INSIST(field.Value().length() == cx::String::valueCapacity);
        STD_INSIST(field.Value().prefix(3) == u8"abc");
        STD_INSIST(field.Value().suffix(61) == cx::StringView(xs, 61));
        STD_INSIST(field.caret() == cx::String::valueCapacity);
        STD_INSIST(validUtf8(field.Value()));
    }

    STD_TEST(PunctuationKeysInsertTheirSymbols) {
        // The punctuation keys of a US layout, unshifted and shifted. Typing
        // each one must produce exactly its character, so the key table and the
        // field agree on every printable symbol.
        static const u8 plain[] = {';', '=', ',', '-', '.', '/', '`', '[', '\\', ']', '\''};
        static const u8 shifted[] = {':', '+', '<', '_', '>', '?', '~', '{', '|', '}', '"'};
        static const cx::Key keys[] = {
            cx::Key::Semicolon,
            cx::Key::Equal,
            cx::Key::Comma,
            cx::Key::Minus,
            cx::Key::Period,
            cx::Key::Slash,
            cx::Key::Grave,
            cx::Key::LeftBracket,
            cx::Key::Backslash,
            cx::Key::RightBracket,
            cx::Key::Apostrophe,
        };

        u8 expected[sizeof(keys) / sizeof(keys[0]) * 2u];
        cx::String field;

        for (u32 i = 0; i < sizeof(keys) / sizeof(keys[0]); ++i) {
            field.setValue(u8"");
            STD_INSIST(field.onKeyDown(keyEvent(keys[i])));
            STD_INSIST(field.Value().length() == 1);
            STD_INSIST(field.Value()[0] == static_cast<u8>(plain[i]));

            field.setValue(u8"");
            STD_INSIST(field.onKeyDown(keyEvent(keys[i], cx::Mods::Shift)));
            STD_INSIST(field.Value().length() == 1);
            STD_INSIST(field.Value()[0] == static_cast<u8>(shifted[i]));

            expected[2u * i] = static_cast<u8>(plain[i]);
            expected[2u * i + 1u] = static_cast<u8>(shifted[i]);
        }

        // Typed in sequence at the caret, every symbol survives in order.
        field.setValue(u8"");

        for (u32 i = 0; i < sizeof(keys) / sizeof(keys[0]); ++i) {
            STD_INSIST(field.onKeyDown(keyEvent(keys[i])));
            STD_INSIST(field.onKeyDown(keyEvent(keys[i], cx::Mods::Shift)));
        }

        STD_INSIST(field.Value() == cx::StringView(expected, sizeof(keys) / sizeof(keys[0]) * 2u));
        STD_INSIST(validUtf8(field.Value()));
    }

    STD_TEST(ShiftedDigitsInsertTheirSymbols) {
        // Indexed by digit: Shift+1 is '!' and Shift+0 is ')'.
        static const u8 shifted[] = {')', '!', '@', '#', '$', '%', '^', '&', '*', '('};

        cx::String field;

        for (u32 i = 0; i < 10u; ++i) {
            const auto key = static_cast<cx::Key>(static_cast<u16>(cx::Key::Digit0) + static_cast<u16>(i));

            STD_INSIST(field.onKeyDown(keyEvent(key, cx::Mods::Shift)));
        }

        STD_INSIST(field.Value() == cx::StringView(shifted, sizeof(shifted)));
    }

    STD_TEST(TypingPunctuationIntoAnRtlValueKeepsItValid) {
        static const cx::StringView hebrewShalom = u8"\u05E9\u05DC\u05D5\u05DD";

        cx::String field;
        field.setValue(hebrewShalom);

        // caret 6 sits before the final mem: punctuation typed there lands in
        // the middle of the RTL run, not at its end.
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Right)));
        STD_INSIST(field.caret() == 6);
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Slash, cx::Mods::Shift)));
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Semicolon)));

        static const u8 expected[] = {
            static_cast<u8>(0xD7), static_cast<u8>(0xA9), static_cast<u8>(0xD7), static_cast<u8>(0x9C), static_cast<u8>(0xD7), static_cast<u8>(0x95),
            static_cast<u8>('?'),
            static_cast<u8>(';'),
            static_cast<u8>(0xD7), static_cast<u8>(0x9D),
        };

        STD_INSIST(field.Value() == cx::StringView(expected, sizeof(expected)));
        STD_INSIST(validUtf8(field.Value()));
        STD_INSIST(field.caret() == 8);
    }

    STD_TEST(BackendTextIsInsertedInsteadOfTheKeyCode) {
        // Qt6/GTK4 attach the layout's character to the key event; a composed
        // character may not even have a logical key (Unknown here).
        cx::Event event{};
        u8 text[] = {static_cast<u8>(0xC3), static_cast<u8>(0xA9)};  // é

        event.type = cx::EventType::KeyDown;
        event.key = cx::Key::Unknown;
        event.text = cx::StringView(text, sizeof(text));

        cx::String field;
        field.setValue(u8"x");
        STD_INSIST(field.onKeyDown(event));
        STD_INSIST(field.Value() == cx::StringView(u8"x\u00E9"));
        STD_INSIST(validUtf8(field.Value()));

        // The event text wins over the key code when both are present.
        static const u8 a[] = {u8'a'};
        cx::Event keyedEvent{};

        keyedEvent.type = cx::EventType::KeyDown;
        keyedEvent.key = cx::Key::B;
        keyedEvent.text = cx::StringView(a, sizeof(a));

        field.setValue(u8"");
        STD_INSIST(field.onKeyDown(keyedEvent));
        STD_INSIST(field.Value() == u8"a");
    }

    STD_TEST(CtrlAndAltChordsAreNotTyped) {
        cx::String field;
        field.setValue(u8"ab");

        cx::Event event{};

        event.type = cx::EventType::KeyDown;
        event.key = cx::Key::B;
        event.mods = cx::Mods::Ctrl;
        event.text = u8"b";
        STD_INSIST(!field.onKeyDown(event));
        STD_INSIST(field.Value() == u8"ab");

        event.mods = cx::Mods::Alt;
        STD_INSIST(!field.onKeyDown(event));
        STD_INSIST(field.Value() == u8"ab");

        // A printable key without a chord still types.
        event.mods = cx::Mods::None;
        STD_INSIST(field.onKeyDown(event));
        STD_INSIST(field.Value() == u8"abb");
    }

    STD_TEST(HomeAndEndMoveToTheLogicalEdges) {
        static const cx::StringView hebrewShalom = u8"\u05E9\u05DC\u05D5\u05DD";

        cx::ViewRoot root;
        cx::String field;
        cx::DrawList list;

        root.setRoot(&field);
        field.arrange(cx::Rect{0.0f, 0.0f, 200.0f, 32.0f});
        field.setValue(u8"caf\u00E9");
        STD_INSIST(field.focus());
        list.clear();
        root.paint(list);

        STD_INSIST(field.caret() == 5);
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Home)));
        STD_INSIST(field.caret() == 0);
        STD_INSIST(root.frameNeeded());

        list.clear();
        root.paint(list);
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::End)));
        STD_INSIST(field.caret() == 5);

        // Home and End are logical: in RTL text Home is the logical first
        // cluster (the visual right edge), End the logical last one.
        field.setValue(hebrewShalom);
        STD_INSIST(field.caret() == 8);
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Home)));
        STD_INSIST(field.caret() == 0);
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::End)));
        STD_INSIST(field.caret() == 8);
        STD_INSIST(field.Value() == hebrewShalom);

        // Already at the edge: consumed, no frame.
        list.clear();
        root.paint(list);
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::End)));
        STD_INSIST(field.caret() == 8);
        STD_INSIST(!root.frameNeeded());

        root.setRoot(nullptr);
    }

    STD_TEST(DeleteRemovesTheClusterAfterTheCaret) {
        cx::ViewRoot root;
        cx::String field;
        cx::DrawList list;

        root.setRoot(&field);
        field.arrange(cx::Rect{0.0f, 0.0f, 200.0f, 32.0f});
        field.setValue(u8"caf\u00E9");
        STD_INSIST(field.focus());
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Home)));

        // 'c' is one cluster; Delete removes it from the caret, not from the
        // end like Backspace.
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Delete)));
        STD_INSIST(field.caret() == 0);
        STD_INSIST(field.Value() == u8"af\u00E9");
        STD_INSIST(validUtf8(field.Value()));

        // Move to the two-byte cluster and delete it as a whole.
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::End)));
        STD_INSIST(field.caret() == 4);
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Left)));
        STD_INSIST(field.caret() == 2);
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Delete)));
        STD_INSIST(field.Value() == u8"af");
        STD_INSIST(validUtf8(field.Value()));

        // At the end: consumed, nothing changes, no frame.
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::End)));
        list.clear();
        root.paint(list);
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Delete)));
        STD_INSIST(field.Value() == u8"af");
        STD_INSIST(!root.frameNeeded());

        root.setRoot(nullptr);
    }

    STD_TEST(DeleteKeepsABaseWithItsCombiningMarks) {
        // 'e' + U+0301 COMBINING ACUTE ACCENT is one editing cluster; Delete
        // must take the mark with the base, never leave a bare mark behind.
        static const u8 text[] = {u8'e', static_cast<u8>(0xCC), static_cast<u8>(0x81), u8'x'};

        cx::String field;
        field.setValue(cx::StringView(text, sizeof(text)));
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Home)));
        STD_INSIST(field.caret() == 0);

        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Delete)));
        STD_INSIST(field.Value() == u8"x");
        STD_INSIST(validUtf8(field.Value()));

        // The same cluster deleted with Backspace from the other side.
        field.setValue(cx::StringView(text, sizeof(text)));
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Home)));
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Right)));
        STD_INSIST(field.caret() == 3);
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Backspace)));
        STD_INSIST(field.caret() == 0);
        STD_INSIST(field.Value() == u8"x");
        STD_INSIST(validUtf8(field.Value()));
    }

    STD_TEST(DeleteInRtlTextRemovesTheLogicalNextCluster) {
        static const u8 mixed[] = {
            static_cast<u8>(0xD7), static_cast<u8>(0xA9), static_cast<u8>(0xD7), static_cast<u8>(0x9C), static_cast<u8>(0xD7), static_cast<u8>(0x95), static_cast<u8>(0xD7), static_cast<u8>(0x9D),
        };

        cx::String field;
        field.setValue(cx::StringView(mixed, sizeof(mixed)));
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Home)));
        STD_INSIST(field.caret() == 0);

        // Delete removes the first logical cluster, whichever way it is drawn.
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Delete)));
        STD_INSIST(field.caret() == 0);
        STD_INSIST(field.Value() == cx::StringView(mixed + 2, sizeof(mixed) - 2));
        STD_INSIST(validUtf8(field.Value()));
    }
}
