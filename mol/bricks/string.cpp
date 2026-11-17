#include <mol/bricks/string.h>

#include <mol/bricks/theme.h>
#include <mol/host/host.h>
#include <mol/text/text.h>

namespace cx {
    namespace {
        // ASCII for a key event, or false when the key is not a printable M1
        // character. There is no char field on Event and no IME: letters are
        // lowercase unless Shift is held.
        bool keyByte(Event const& event, u8& out) noexcept {
            if (event.key >= Key::A && event.key <= Key::Z) {
                u8 byte = static_cast<u8>(u8'A' + static_cast<u8>(static_cast<u16>(event.key) - static_cast<u16>(Key::A)));

                if (!hasMod(event.mods, Mods::Shift)) {
                    byte = static_cast<u8>(byte + 32u);
                }

                out = byte;
                return true;
            }

            if (event.key >= Key::Digit0 && event.key <= Key::Digit9) {
                out = static_cast<u8>(u8'0' + static_cast<u8>(static_cast<u16>(event.key) - static_cast<u16>(Key::Digit0)));
                return true;
            }

            if (event.key == Key::Space) {
                out = u8' ';
                return true;
            }

            return false;
        }
    }

    String::String() noexcept {
        setCanFocus(true);
        setCursor(Cursor::Text);
    }

    String::~String() = default;

    void String::setValue(cx::StringView value) {
        const size_t stored = value.length() < valueCapacity ? value.length() : valueCapacity;

        if (stored == valueLength_ && cx::StringView(value_, valueLength_) == value.prefix(stored)) {
            return;
        }

        for (size_t i = 0; i < stored; ++i) {
            value_[i] = value[i];
        }

        valueLength_ = static_cast<u32>(stored);
        invalidate();
    }

    cx::StringView String::Value() const noexcept {
        return cx::StringView(value_, valueLength_);
    }

    Cursor String::cursor() const {
        return Cursor::Text;
    }

    bool String::hoveredNow() const noexcept {
        const ViewRoot* owner = root();

        return owner != nullptr && owner->hovered() == this;
    }

    void String::startComposition(cx::StringView preview) {
        updateComposition(preview);
    }

    void String::updateComposition(cx::StringView preview) {
        const u32 length = preview.length() > valueCapacity ? valueCapacity : static_cast<u32>(preview.length());

        for (u32 i = 0; i < length; ++i) {
            composition_[i] = static_cast<u8>(preview[i]);
        }

        compositionLength_ = length;
        composing_ = true;
        invalidate();
    }

    void String::commitComposition() {
        if (!composing_) {
            return;
        }

        const u32 room = valueCapacity - valueLength_;
        const u32 length = compositionLength_ < room ? compositionLength_ : room;

        for (u32 i = 0; i < length; ++i) {
            value_[valueLength_ + i] = composition_[i];
        }

        valueLength_ += length;
        compositionLength_ = 0;
        composing_ = false;
        invalidate();
    }

    void String::cancelComposition() {
        if (!composing_) {
            return;
        }

        compositionLength_ = 0;
        composing_ = false;
        invalidate();
    }

    cx::StringView String::composition() const noexcept {
        return cx::StringView(composition_, compositionLength_);
    }

    bool String::composing() const noexcept {
        return composing_;
    }

    bool String::onEvent(Event const& event) {
        switch (event.type) {
            case EventType::CompositionStart:
            case EventType::CompositionUpdate:
                updateComposition(event.text);
                return true;
            case EventType::CompositionCommit:
                if (composing_) {
                    updateComposition(event.text);
                }
                commitComposition();
                return true;
            case EventType::CompositionCancel:
                cancelComposition();
                return true;
            default:
                return false;
        }
    }

    bool String::onKeyDown(Event const& event) {
        switch (event.key) {
            case Key::Escape:
                blur();
                return true;
            case Key::Enter:
                invokeSubmit();
                return true;
            case Key::Backspace:
                if (valueLength_ > 0) {
                    --valueLength_;
                    invalidate();
                }
                return true;
            default:
                break;
        }

        u8 byte = 0;

        if (!keyByte(event, byte)) {
            return false;
        }

        if (valueLength_ >= valueCapacity) {
            // Full: the key is consumed (so it does not bubble) but nothing
            // changes, so no frame is requested.
            return true;
        }

        value_[valueLength_++] = byte;
        invalidate();

        return true;
    }

    Size String::measureContent(Constraints constraints) const {
        const Theme& theme = bricksTheme();
        const TextMetrics metrics = bricksTextBackend().metrics(theme.textStyle);
        const f32 value = bricksTextBackend().measure(Value(), theme.textStyle);
        const f32 hint = bricksTextBackend().measure(Hint(), theme.textStyle);
        const f32 text = value > hint ? value : hint;

        return clampSize(Size{text + 2.0f * theme.insetX, metrics.lineHeight + 2.0f * theme.insetY}, constraints);
    }

    void String::paint(DrawList& out) const {
        const Theme& theme = bricksTheme();
        const TextMetrics metrics = bricksTextBackend().metrics(theme.textStyle);
        const Rect box = bounds();
        const bool ring = focused();
        const f32 ringWidth = ring ? theme.focusRingWidth : 0.0f;
        const bool hot = hoveredNow() && !ring;
        const Color surface = hot ? blend(theme.surface, theme.text, 0.06f) : theme.surface;

        if (ring) {
            out.round(box, theme.radius + ringWidth, theme.focusRing);
            out.round(box.inset(ringWidth), theme.radius, surface);
        } else {
            out.round(box, theme.radius, surface);
        }

        const Rect inner = box.inset(ringWidth);
        const Point origin{inner.x + theme.insetX, inner.y + (inner.h - metrics.lineHeight) * 0.5f + metrics.ascent};

        const cx::StringView shown = composing_ ? cx::StringView(composition_, compositionLength_) : Value();

        if (shown.empty()) {
            if (!Hint().empty()) {
                out.text(origin, Hint(), theme.muted);
            }
        } else {
            out.text(origin, shown, theme.text);
        }

        if (!ring) {
            return;
        }

        const f32 caretX = origin.x + bricksTextBackend().measure(Value(), theme.textStyle);
        const f32 caretHeight = metrics.ascent + metrics.descent - 4.0f;

        out.rect(Rect{caretX, origin.y - metrics.ascent + 2.0f, 1.0f, caretHeight > 0.0f ? caretHeight : 0.0f}, theme.text);
    }

    char const* String::viewKind() const noexcept {
        return "string";
    }

    void String::dumpProps(stl::Buffer& out) const {
        dumpTextProp(out, u8"value", Value());
        out.append(u8" ", 1);
        dumpTextProp(out, u8"hint", Hint());
    }

    void String::a11yText(stl::Buffer& out) const {
        stl::StringView text = Value();
        out.append(text.data(), text.length());
    }
}
