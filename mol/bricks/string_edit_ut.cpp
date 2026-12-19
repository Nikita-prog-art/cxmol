// B8: String editing gaps. Everything here drives the field through real key
// and composition events, so the tests cover the same path an app sees. The
// invariants are inline: every value and every preview must be structurally
// valid UTF-8 (no continuation byte starts a sequence, no sequence is cut
// short), and edits never step inside a cluster.

#include <mol/bricks/string.h>

#include <mol/bricks/theme.h>
#include <mol/host/clipboard.h>
#include <mol/paint/draw_list.h>
#include <mol/view/view.h>

#include <std/tst/ut.h>

using namespace stl;

namespace {
    cx::ViewRoot& testRoot() { static cx::ViewRoot root; return root; }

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

    // Each test root owns its clipboard, like its theme: a test that uses it
    // starts and ends with no backend and an empty copy, so order never matters.
    bool near(cx::f32 a, cx::f32 b) {
        const cx::f32 diff = a > b ? a - b : b - a;

        return diff <= 0.01f;
    }

    void resetClipboard() {
        testRoot().clipboard().install(nullptr, nullptr, nullptr);
        testRoot().clipboard().set(cx::StringView());
    }

    stl::Buffer systemClipboard;
    u32 systemClipboardReads = 0;

    bool readSystemClipboard(void* user, stl::Buffer& out) noexcept {
        (void)user;

        ++systemClipboardReads;

        if (systemClipboard.used() == 0) {
            return false;
        }

        out.append(systemClipboard.data(), systemClipboard.used());

        return true;
    }

    // The first command painted with the theme's selection color, or null.
    const cx::DrawCommand* selectionCommand(cx::DrawList const& list) {
        const cx::Color selection = testRoot().theme().selection;

        for (const cx::DrawCommand& command : list.commands()) {
            if (command.kind == cx::DrawCommandKind::Rect && command.color.r == selection.r && command.color.g == selection.g && command.color.b == selection.b && command.color.a == selection.a) {
                return &command;
            }
        }

        return nullptr;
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
        text[63] = static_cast<u8>(0xC3); // é = C3 A9: a byte cut at 64 would
        text[64] = static_cast<u8>(0xA9); // store the lead byte alone.

        cx::String field;

        field.useContext(testRoot().context());
        field.setValue(cx::StringView(text, sizeof(text)));

        STD_INSIST(field.Value().length() == 63);
        STD_INSIST(validUtf8(field.Value()));
        STD_INSIST(field.Value() == cx::StringView(text, 63));
        STD_INSIST(field.caret() == 63);
    }

    STD_TEST(SetValueTruncatesAFourByteCluster) {
        u8 text[66];
        fillAscii(text, 62);
        text[62] = static_cast<u8>(0xF0); // U+1F600 = F0 9F 98 80: a byte cut
        text[63] = static_cast<u8>(0x9F); // at 64 falls inside its lead bytes,
        text[64] = static_cast<u8>(0x98); // so the whole code point is dropped
        text[65] = static_cast<u8>(0x80); // rather than stored half-decoded.

        cx::String field;

        field.useContext(testRoot().context());
        field.setValue(cx::StringView(text, 64)); // 62 ASCII + 2 of 4 bytes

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

        field.useContext(testRoot().context());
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

        field.useContext(testRoot().context());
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

        field.useContext(testRoot().context());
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

        field.useContext(testRoot().context());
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
        field.useContext(testRoot().context());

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

        field.useContext(testRoot().context());

        for (u32 i = 0; i < 10u; ++i) {
            const auto key = static_cast<cx::Key>(static_cast<u16>(cx::Key::Digit0) + static_cast<u16>(i));

            STD_INSIST(field.onKeyDown(keyEvent(key, cx::Mods::Shift)));
        }

        STD_INSIST(field.Value() == cx::StringView(shifted, sizeof(shifted)));
    }

    STD_TEST(TypingPunctuationIntoAnRtlValueKeepsItValid) {
        static const cx::StringView hebrewShalom = u8"\u05E9\u05DC\u05D5\u05DD";

        cx::String field;

        field.useContext(testRoot().context());
        field.setValue(hebrewShalom);

        // caret 6 sits before the final mem: punctuation typed there lands in
        // the middle of the RTL run, not at its end.
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Right)));
        STD_INSIST(field.caret() == 6);
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Slash, cx::Mods::Shift)));
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Semicolon)));

        static const u8 expected[] = {
            static_cast<u8>(0xD7),
            static_cast<u8>(0xA9),
            static_cast<u8>(0xD7),
            static_cast<u8>(0x9C),
            static_cast<u8>(0xD7),
            static_cast<u8>(0x95),
            static_cast<u8>('?'),
            static_cast<u8>(';'),
            static_cast<u8>(0xD7),
            static_cast<u8>(0x9D),
        };

        STD_INSIST(field.Value() == cx::StringView(expected, sizeof(expected)));
        STD_INSIST(validUtf8(field.Value()));
        STD_INSIST(field.caret() == 8);
    }

    STD_TEST(BackendTextIsInsertedInsteadOfTheKeyCode) {
        // Qt6/GTK4 attach the layout's character to the key event; a composed
        // character may not even have a logical key (Unknown here).
        cx::Event event{};
        u8 text[] = {static_cast<u8>(0xC3), static_cast<u8>(0xA9)}; // é

        event.type = cx::EventType::KeyDown;
        event.key = cx::Key::Unknown;
        event.text = cx::StringView(text, sizeof(text));

        cx::String field;

        field.useContext(testRoot().context());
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
        field.useContext(testRoot().context());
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

    STD_TEST(SuperChordsAreNotTyped) {
        cx::String field;
        field.useContext(testRoot().context());
        field.setValue(u8"ab");

        cx::Event event{};

        event.type = cx::EventType::KeyDown;
        event.key = cx::Key::Space;
        event.mods = cx::Mods::Super;
        event.text = u8" ";
        STD_INSIST(!field.onKeyDown(event));
        STD_INSIST(field.Value() == u8"ab");

        event.key = cx::Key::LeftBracket;
        event.text = u8"[";
        STD_INSIST(!field.onKeyDown(event));
        STD_INSIST(field.Value() == u8"ab");
    }

    STD_TEST(HomeAndEndMoveToTheLogicalEdges) {
        static const cx::StringView hebrewShalom = u8"\u05E9\u05DC\u05D5\u05DD";

        cx::ViewRoot root;
        cx::String field;
        field.useContext(testRoot().context());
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
        field.useContext(testRoot().context());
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

        field.useContext(testRoot().context());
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

    STD_TEST(ShiftArrowsExtendTheSelection) {
        cx::String field;
        field.useContext(testRoot().context());
        field.setValue(u8"abcd");
        STD_INSIST(field.caret() == 4);
        STD_INSIST(!field.hasSelection());

        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Left, cx::Mods::Shift)));
        STD_INSIST(field.caret() == 3);
        STD_INSIST(field.anchor() == 4);
        STD_INSIST(field.hasSelection());
        STD_INSIST(field.selectionBegin() == 3);
        STD_INSIST(field.selectionEnd() == 4);
        STD_INSIST(field.selection() == u8"d");

        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Left, cx::Mods::Shift)));
        STD_INSIST(field.caret() == 2);
        STD_INSIST(field.selection() == u8"cd");

        // Extending back to the anchor collapses the selection.
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Right, cx::Mods::Shift)));
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Right, cx::Mods::Shift)));
        STD_INSIST(field.caret() == 4);
        STD_INSIST(!field.hasSelection());
        STD_INSIST(field.Value() == u8"abcd");

        // A plain arrow collapses a selection onto its visual edge instead of
        // moving one more cluster.
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Home, cx::Mods::Shift)));
        STD_INSIST(field.selection() == u8"abcd");
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Left)));
        STD_INSIST(field.caret() == 0);
        STD_INSIST(!field.hasSelection());
    }

    STD_TEST(ShiftHomeAndShiftEndExtendToTheLogicalEdges) {
        cx::String field;
        field.useContext(testRoot().context());
        field.setValue(u8"abcd");
        STD_INSIST(field.caret() == 4);

        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Home, cx::Mods::Shift)));
        STD_INSIST(field.caret() == 0);
        STD_INSIST(field.anchor() == 4);
        STD_INSIST(field.selection() == u8"abcd");

        // Shift+End from the opposite edge of the same anchor collapses it.
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::End, cx::Mods::Shift)));
        STD_INSIST(field.caret() == 4);
        STD_INSIST(!field.hasSelection());

        // Home without Shift clears the anchor as well.
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Home, cx::Mods::Shift)));
        STD_INSIST(field.hasSelection());
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Home)));
        STD_INSIST(field.caret() == 0);
        STD_INSIST(!field.hasSelection());
    }

    STD_TEST(RtlShiftArrowsExtendInVisualOrder) {
        static const u8 hebrewShalom[] = {
            static_cast<u8>(0xD7),
            static_cast<u8>(0xA9),
            static_cast<u8>(0xD7),
            static_cast<u8>(0x9C),
            static_cast<u8>(0xD7),
            static_cast<u8>(0x95),
            static_cast<u8>(0xD7),
            static_cast<u8>(0x9D),
        };

        cx::String field;

        field.useContext(testRoot().context());
        field.setValue(cx::StringView(hebrewShalom, sizeof(hebrewShalom)));
        STD_INSIST(field.caret() == 8);

        // Right in RTL text moves the caret visually left, i.e. towards the
        // logical start: the selection is the final logical cluster.
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Right, cx::Mods::Shift)));
        STD_INSIST(field.caret() == 6);
        STD_INSIST(field.anchor() == 8);
        STD_INSIST(field.selection() == cx::StringView(hebrewShalom + 6, 2));

        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Left, cx::Mods::Shift)));
        STD_INSIST(field.caret() == 8);
        STD_INSIST(!field.hasSelection());
    }

    STD_TEST(TypingReplacesTheSelection) {
        resetClipboard();

        cx::String field;

        field.useContext(testRoot().context());
        field.setValue(u8"abcd");
        field.selectAll();
        STD_INSIST(field.selection() == u8"abcd");

        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Comma)));
        STD_INSIST(field.Value() == u8",");
        STD_INSIST(field.caret() == 1);
        STD_INSIST(field.anchor() == 1);
        STD_INSIST(!field.hasSelection());
    }

    STD_TEST(BackspaceAndDeleteRemoveTheWholeSelection) {
        cx::String field;
        field.useContext(testRoot().context());
        field.setValue(u8"abcdef");

        field.selectAll();
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Backspace)));
        STD_INSIST(field.Value().empty());
        STD_INSIST(field.caret() == 0);
        STD_INSIST(!field.hasSelection());

        // Select "ab" from the logical start: Shift+Home puts the anchor at the
        // end, so the anchor is collapsed first by a plain Home.
        field.setValue(u8"abcdef");
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Home)));
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Right, cx::Mods::Shift)));
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Right, cx::Mods::Shift)));
        STD_INSIST(field.selection() == u8"ab");
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Delete)));
        STD_INSIST(field.Value() == u8"cdef");
        STD_INSIST(field.caret() == 0);
        STD_INSIST(!field.hasSelection());
    }

    STD_TEST(CtrlAThenCtrlCRoundTripsThroughTheClipboard) {
        resetClipboard();

        cx::String field;

        field.useContext(testRoot().context());
        field.setValue(u8"caf\xC3\xA9");
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::A, cx::Mods::Ctrl)));
        STD_INSIST(field.selectionBegin() == 0);
        STD_INSIST(field.selectionEnd() == 5);

        const u64 setsBase = testRoot().clipboard().sets();

        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::C, cx::Mods::Ctrl)));
        STD_INSIST(testRoot().clipboard().text() == u8"caf\xC3\xA9");
        STD_INSIST(testRoot().clipboard().sets() == setsBase + 1);
        // Copying changes nothing on screen.
        STD_INSIST(field.Value() == u8"caf\xC3\xA9");

        // Delete everything, then paste it back: bytes and caret survive.
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::A, cx::Mods::Ctrl)));
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Delete)));
        STD_INSIST(field.Value().empty());
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::V, cx::Mods::Ctrl)));
        STD_INSIST(field.Value() == u8"caf\xC3\xA9");
        STD_INSIST(field.caret() == 5);
        STD_INSIST(!field.hasSelection());
        STD_INSIST(validUtf8(field.Value()));

        resetClipboard();
    }

    STD_TEST(CutRemovesTheSelectionAndKeepsTheClipboard) {
        resetClipboard();

        cx::String field;

        field.useContext(testRoot().context());
        field.setValue(u8"hello world");
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Home, cx::Mods::Shift)));
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::X, cx::Mods::Ctrl)));
        STD_INSIST(field.Value().empty());
        STD_INSIST(field.caret() == 0);
        STD_INSIST(!field.hasSelection());
        STD_INSIST(testRoot().clipboard().text() == u8"hello world");

        // Pasting it back restores the value byte for byte.
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::V, cx::Mods::Ctrl)));
        STD_INSIST(field.Value() == u8"hello world");

        resetClipboard();
    }

    STD_TEST(PasteReplacesTheSelectionAndKeepsRtlValid) {
        resetClipboard();

        static const u8 hebrewShalom[] = {
            static_cast<u8>(0xD7),
            static_cast<u8>(0xA9),
            static_cast<u8>(0xD7),
            static_cast<u8>(0x9C),
            static_cast<u8>(0xD7),
            static_cast<u8>(0x95),
            static_cast<u8>(0xD7),
            static_cast<u8>(0x9D),
        };

        cx::String field;

        field.useContext(testRoot().context());
        field.setValue(u8"abc");

        // Clipboard text is arbitrary UTF-8: paste it over the selection.
        testRoot().clipboard().set(cx::StringView(hebrewShalom, sizeof(hebrewShalom)));
        field.selectAll();
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::V, cx::Mods::Ctrl)));
        STD_INSIST(field.Value() == cx::StringView(hebrewShalom, sizeof(hebrewShalom)));
        STD_INSIST(field.caret() == 8);
        STD_INSIST(!field.hasSelection());
        STD_INSIST(validUtf8(field.Value()));

        resetClipboard();
    }

    STD_TEST(PastePullsInTheSystemClipboard) {
        resetClipboard();
        testRoot().clipboard().install(&readSystemClipboard, nullptr, nullptr);
        systemClipboard.reset();
        systemClipboard.append(u8"system", 6);
        systemClipboardReads = 0;

        cx::String field;

        field.useContext(testRoot().context());

        // The in-process copy is stale; the paste refreshes from the backend
        // first, which is how text copied in another application arrives.
        testRoot().clipboard().set(u8"stale");
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::V, cx::Mods::Ctrl)));
        STD_INSIST(systemClipboardReads == 1);
        STD_INSIST(field.Value() == u8"system");
        STD_INSIST(testRoot().clipboard().text() == u8"system");

        resetClipboard();
    }

    STD_TEST(CollapsingASelectionAtTheCaretStillRepaints) {
        cx::ViewRoot root;
        cx::String field;
        field.useContext(testRoot().context());
        cx::DrawList list;

        root.setRoot(&field);
        field.arrange(cx::Rect{0.0f, 0.0f, 200.0f, 32.0f});
        field.setValue(u8"abcd");
        STD_INSIST(field.focus());

        // Shift+Home leaves the caret at 0 with the anchor at the end, so the
        // highlight is visible while the caret did not move.
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Home, cx::Mods::Shift)));
        STD_INSIST(field.caret() == 0);
        STD_INSIST(field.selection() == u8"abcd");

        list.clear();
        STD_INSIST(root.paint(list));
        STD_INSIST(!root.frameNeeded());

        // A plain Home does not move the caret but does drop the highlight: a
        // repaint must still be requested.
        STD_INSIST(field.onKeyDown(keyEvent(cx::Key::Home)));
        STD_INSIST(field.caret() == 0);
        STD_INSIST(!field.hasSelection());
        STD_INSIST(root.frameNeeded());

        root.setRoot(nullptr);
    }

    STD_TEST(SelectionPaintsOneOverlayRectBehindTheText) {
        testRoot().setTextBackend(nullptr);

        cx::String field;

        field.useContext(testRoot().context());
        cx::ViewRoot root;
        cx::DrawList list;

        root.setRoot(&field);
        field.arrange(cx::Rect{0.0f, 0.0f, 200.0f, 32.0f});
        field.setValue(u8"abcd");
        STD_INSIST(field.focus());

        // No selection: no highlight command at all.
        list.clear();
        STD_INSIST(root.paint(list));
        STD_INSIST(selectionCommand(list) == nullptr);

        const cx::Theme& theme = testRoot().theme();
        const cx::f32 innerX = theme.focusRingWidth;
        const cx::f32 originX = innerX + theme.insetX;
        const cx::f32 advance = cx::stubTextMetrics.advance;

        field.selectAll();
        list.clear();
        STD_INSIST(root.paint(list));

        const cx::DrawCommand* selection = selectionCommand(list);
        STD_INSIST(selection != nullptr);
        STD_INSIST(near(selection->rect.x, originX));
        STD_INSIST(near(selection->rect.w, 4.0f * advance));
        STD_INSIST(near(selection->rect.h, cx::stubTextMetrics.ascent + cx::stubTextMetrics.descent));

        // The highlight is painted behind the text, so the value stays readable.
        bool seenHighlight = false;
        bool highlightBeforeText = false;

        for (const cx::DrawCommand& command : list.commands()) {
            if (&command == selection) {
                seenHighlight = true;
            }
            if (command.kind == cx::DrawCommandKind::Text && command.text == u8"abcd") {
                highlightBeforeText = seenHighlight;
            }
        }
        STD_INSIST(highlightBeforeText);

        root.setRoot(nullptr);
    }

    STD_TEST(DeleteInRtlTextRemovesTheLogicalNextCluster) {
        static const u8 mixed[] = {
            static_cast<u8>(0xD7),
            static_cast<u8>(0xA9),
            static_cast<u8>(0xD7),
            static_cast<u8>(0x9C),
            static_cast<u8>(0xD7),
            static_cast<u8>(0x95),
            static_cast<u8>(0xD7),
            static_cast<u8>(0x9D),
        };

        cx::String field;

        field.useContext(testRoot().context());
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
