#include <mol/host/host.h>

#if defined(_WIN32)
    #include <mol/host/win32.h>
#else
    #include <mol/host/sdl3.h>
#endif

#include <std/mem/obj_pool.h>

namespace cx {
    Host* createHost(stl::ObjPool* pool, HostConfig const& config) {
#if defined(_WIN32)
        return pool->make<Win32Host>(pool, config);
#else
        // SDL3 is the only portable window backend cxmol compiles by default; a
        // build without it still gets a host that reports available() == false
        // instead of a link error.
        return pool->make<SDL3Host>(pool, config);
#endif
    }

    Host::~Host() = default;

    void Host::setCursor(Cursor cursor) {
        // No window and no pointer: nothing to apply. A host with a real window
        // overrides this.
        (void)cursor;
    }

    void Host::present(Canvas const& canvas, Damage const& damage) {
        // Fallback for backends without partial present: forward the whole
        // frame. It is always correct (per-pixel results are identical), just
        // not minimal. Empty damage must not silently drop a frame here.
        (void)damage;
        present(canvas);
    }

    stl::StringView eventTypeName(EventType type) noexcept {
        switch (type) {
            case EventType::None:
                return u8"none";
            case EventType::MouseMove:
                return u8"mouseMove";
            case EventType::MouseDown:
                return u8"mouseDown";
            case EventType::MouseUp:
                return u8"mouseUp";
            case EventType::Wheel:
                return u8"wheel";
            case EventType::KeyDown:
                return u8"keyDown";
            case EventType::KeyUp:
                return u8"keyUp";
            case EventType::Resize:
                return u8"resize";
            case EventType::Quit:
                return u8"quit";
            case EventType::CompositionStart:
                return u8"compositionStart";
            case EventType::CompositionUpdate:
                return u8"compositionUpdate";
            case EventType::CompositionCommit:
                return u8"compositionCommit";
            case EventType::CompositionCancel:
                return u8"compositionCancel";
        }

        return u8"invalid";
    }

    stl::StringView keyName(Key key) noexcept {
        // clang-format off
        static const stl::StringView names[(size_t)Key::Count] = {
            u8"unknown", u8"a", u8"b", u8"c", u8"d", u8"e", u8"f", u8"g", u8"h", u8"i", u8"j", u8"k", u8"l", u8"m",
            u8"n", u8"o", u8"p", u8"q", u8"r", u8"s", u8"t", u8"u", u8"v", u8"w", u8"x", u8"y", u8"z",
            u8"0", u8"1", u8"2", u8"3", u8"4", u8"5", u8"6", u8"7", u8"8", u8"9",
            u8";", u8"=", u8",", u8"-", u8".", u8"/", u8"`", u8"[", u8"\\", u8"]", u8"'",
            u8"escape", u8"enter", u8"tab", u8"backspace", u8"space", u8"delete", u8"insert",
            u8"left", u8"right", u8"up", u8"down", u8"home", u8"end", u8"pageUp", u8"pageDown",
            u8"f1", u8"f2", u8"f3", u8"f4", u8"f5", u8"f6", u8"f7", u8"f8", u8"f9", u8"f10", u8"f11", u8"f12",
            u8"shiftLeft", u8"shiftRight", u8"ctrlLeft", u8"ctrlRight", u8"altLeft", u8"altRight",
        };
        // clang-format on
        auto index = (size_t)key;

        if (index >= (size_t)Key::Count) {
            return u8"invalid";
        }

        return names[index];
    }

    u8 keyAscii(Key key, Mods mods) noexcept {
        const bool shift = hasMod(mods, Mods::Shift);

        if (key >= Key::A && key <= Key::Z) {
            const auto offset = static_cast<u8>(static_cast<u16>(key) - static_cast<u16>(Key::A));
            const u8 lower = static_cast<u8>(u8'a' + offset);

            return shift ? static_cast<u8>(lower - 32u) : lower;
        }

        if (key >= Key::Digit0 && key <= Key::Digit9) {
            // The shifted symbol of each number-row key, indexed by digit: '0'
            // shares the key with ')' and '1' with '!'.
            static constexpr u8 shifted[] = {u8')', u8'!', u8'@', u8'#', u8'$', u8'%', u8'^', u8'&', u8'*', u8'('};
            const auto offset = static_cast<u8>(static_cast<u16>(key) - static_cast<u16>(Key::Digit0));

            return shift ? shifted[offset] : static_cast<u8>(u8'0' + offset);
        }

        switch (key) {
            case Key::Space:
                return u8' ';
            case Key::Semicolon:
                return shift ? u8':' : u8';';
            case Key::Equal:
                return shift ? u8'+' : u8'=';
            case Key::Comma:
                return shift ? u8'<' : u8',';
            case Key::Minus:
                return shift ? u8'_' : u8'-';
            case Key::Period:
                return shift ? u8'>' : u8'.';
            case Key::Slash:
                return shift ? u8'?' : u8'/';
            case Key::Grave:
                return shift ? u8'~' : u8'`';
            case Key::LeftBracket:
                return shift ? u8'{' : u8'[';
            case Key::Backslash:
                return shift ? u8'|' : u8'\\';
            case Key::RightBracket:
                return shift ? u8'}' : u8']';
            case Key::Apostrophe:
                return shift ? u8'"' : u8'\'';
            default:
                return 0;
        }
    }

    Key keyFromAscii(u32 code) noexcept {
        if (code >= u32(u8'a') && code <= u32(u8'z')) {
            return static_cast<Key>(static_cast<u16>(Key::A) + static_cast<u16>(code - u32(u8'a')));
        }
        if (code >= u32(u8'A') && code <= u32(u8'Z')) {
            return static_cast<Key>(static_cast<u16>(Key::A) + static_cast<u16>(code - u32(u8'A')));
        }
        if (code >= u32(u8'0') && code <= u32(u8'9')) {
            return static_cast<Key>(static_cast<u16>(Key::Digit0) + static_cast<u16>(code - u32(u8'0')));
        }

        // Both the unshifted and the shifted symbol of a key map to that key.
        switch (code) {
            case u32(u8' '):
                return Key::Space;
            // Shifted number row.
            case u32(u8'!'):
                return Key::Digit1;
            case u32(u8'@'):
                return Key::Digit2;
            case u32(u8'#'):
                return Key::Digit3;
            case u32(u8'$'):
                return Key::Digit4;
            case u32(u8'%'):
                return Key::Digit5;
            case u32(u8'^'):
                return Key::Digit6;
            case u32(u8'&'):
                return Key::Digit7;
            case u32(u8'*'):
                return Key::Digit8;
            case u32(u8'('):
                return Key::Digit9;
            case u32(u8')'):
                return Key::Digit0;
            case u32(u8';'):
            case u32(u8':'):
                return Key::Semicolon;
            case u32(u8'='):
            case u32(u8'+'):
                return Key::Equal;
            case u32(u8','):
            case u32(u8'<'):
                return Key::Comma;
            case u32(u8'-'):
            case u32(u8'_'):
                return Key::Minus;
            case u32(u8'.'):
            case u32(u8'>'):
                return Key::Period;
            case u32(u8'/'):
            case u32(u8'?'):
                return Key::Slash;
            case u32(u8'`'):
            case u32(u8'~'):
                return Key::Grave;
            case u32(u8'['):
            case u32(u8'{'):
                return Key::LeftBracket;
            case u32(u8'\\'):
            case u32(u8'|'):
                return Key::Backslash;
            case u32(u8']'):
            case u32(u8'}'):
                return Key::RightBracket;
            case u32(u8'\''):
            case u32(u8'"'):
                return Key::Apostrophe;
            default:
                return Key::Unknown;
        }
    }
}
