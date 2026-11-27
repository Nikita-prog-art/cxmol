// B8: the shared key <-> ASCII table every host maps through. Punctuation is
// data here, not per-backend code, so this suite gates it once; the SDL3/Qt6/
// GTK4 suites only prove that their key codes reach this table, and
// BricksStringEdit proves that a key event ends up in a String.

#include <mol/host/host.h>
#include <mol/host/sdl3.h>

#include <std/tst/ut.h>

using namespace stl;

namespace {
    struct Punctuation {
        cx::Key key;
        u8 plain;
        u8 shifted;
    };

    // The printable punctuation keys of a US layout.
    const Punctuation punctuation[] = {
        {cx::Key::Semicolon, u8';', u8':'},
        {cx::Key::Equal, u8'=', u8'+'},
        {cx::Key::Comma, u8',', u8'<'},
        {cx::Key::Minus, u8'-', u8'_'},
        {cx::Key::Period, u8'.', u8'>'},
        {cx::Key::Slash, u8'/', u8'?'},
        {cx::Key::Grave, u8'`', u8'~'},
        {cx::Key::LeftBracket, u8'[', u8'{'},
        {cx::Key::Backslash, u8'\\', u8'|'},
        {cx::Key::RightBracket, u8']', u8'}'},
        {cx::Key::Apostrophe, u8'\'', u8'"'},
    };
}

STD_TEST_SUITE(HostKey) {
    STD_TEST(PunctuationKeysProduceBothAsciiSymbols) {
        for (const Punctuation& pair : punctuation) {
            STD_INSIST(cx::keyAscii(pair.key, cx::Mods::None) == pair.plain);
            STD_INSIST(cx::keyAscii(pair.key, cx::Mods::Shift) == pair.shifted);
            // Ctrl does not change the symbol: whether a chord is text is the
            // widget's decision, not the table's.
            STD_INSIST(cx::keyAscii(pair.key, cx::Mods::Ctrl) == pair.plain);
        }

        STD_INSIST(cx::keyAscii(cx::Key::A, cx::Mods::None) == u8'a');
        STD_INSIST(cx::keyAscii(cx::Key::Z, cx::Mods::Shift) == u8'Z');
        STD_INSIST(cx::keyAscii(cx::Key::Space, cx::Mods::None) == u8' ');
        // Non-printable keys never produce a byte.
        STD_INSIST(cx::keyAscii(cx::Key::Left, cx::Mods::None) == 0);
        STD_INSIST(cx::keyAscii(cx::Key::Enter, cx::Mods::None) == 0);
        STD_INSIST(cx::keyAscii(cx::Key::Unknown, cx::Mods::None) == 0);
    }

    STD_TEST(DigitsProduceTheShiftedSymbolOfTheNumberRow) {
        // Indexed by digit: '1' gives '!' and '0' gives ')'.
        static const u8 shifted[] = {u8')', u8'!', u8'@', u8'#', u8'$', u8'%', u8'^', u8'&', u8'*', u8'('};

        for (u32 i = 0; i < 10u; ++i) {
            const auto key = static_cast<cx::Key>(static_cast<u16>(cx::Key::Digit0) + static_cast<u16>(i));

            STD_INSIST(cx::keyAscii(key, cx::Mods::None) == static_cast<u8>(u8'0' + i));
            STD_INSIST(cx::keyAscii(key, cx::Mods::Shift) == shifted[i]);
        }
    }

    STD_TEST(EveryPrintableAsciiCharacterMapsToAKey) {
        // 0x21..0x7E is every printable ASCII character: a key must exist for
        // each one, and its plain or shifted symbol must be that character.
        for (u32 code = 0x21u; code < 0x7Fu; ++code) {
            const cx::Key key = cx::keyFromAscii(code);

            STD_INSIST(key != cx::Key::Unknown);

            const u8 byte = static_cast<u8>(code);

            STD_INSIST(cx::keyAscii(key, cx::Mods::None) == byte || cx::keyAscii(key, cx::Mods::Shift) == byte);
        }

        STD_INSIST(cx::keyFromAscii(u32(u8' ')) == cx::Key::Space);
        // Shifted symbols map to the physical key that produces them.
        STD_INSIST(cx::keyFromAscii(u32(u8':')) == cx::Key::Semicolon);
        STD_INSIST(cx::keyFromAscii(u32(u8'?')) == cx::Key::Slash);
        STD_INSIST(cx::keyFromAscii(u32(u8'"')) == cx::Key::Apostrophe);
        // Control codes and non-ASCII code points are not keys.
        STD_INSIST(cx::keyFromAscii(0x00u) == cx::Key::Unknown);
        STD_INSIST(cx::keyFromAscii(0x1Bu) == cx::Key::Unknown);
        STD_INSIST(cx::keyFromAscii(0x7Fu) == cx::Key::Unknown);
        STD_INSIST(cx::keyFromAscii(0xE9u) == cx::Key::Unknown);
    }

    STD_TEST(KeyNamesCoverThePrintableKeys) {
        for (const Punctuation& pair : punctuation) {
            STD_INSIST(cx::keyName(pair.key) == stl::StringView(&pair.plain, 1));
        }

        STD_INSIST(cx::keyName(cx::Key::A) == u8"a");
        STD_INSIST(cx::keyName(cx::Key::Digit3) == u8"3");
        STD_INSIST(cx::keyName(cx::Key::Home) == u8"home");
        STD_INSIST(cx::keyName(cx::Key::Count) == u8"invalid");
    }
}
