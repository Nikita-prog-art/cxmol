#include <mol/host/host.h>

namespace cx {
    Host::~Host() = default;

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
        }

        return u8"invalid";
    }

    stl::StringView keyName(Key key) noexcept {
        // clang-format off
        static const stl::StringView names[(size_t)Key::Count] = {
            u8"unknown", u8"a", u8"b", u8"c", u8"d", u8"e", u8"f", u8"g", u8"h", u8"i", u8"j", u8"k", u8"l", u8"m",
            u8"n", u8"o", u8"p", u8"q", u8"r", u8"s", u8"t", u8"u", u8"v", u8"w", u8"x", u8"y", u8"z",
            u8"0", u8"1", u8"2", u8"3", u8"4", u8"5", u8"6", u8"7", u8"8", u8"9",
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
}
