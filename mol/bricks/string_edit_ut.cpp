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
}
