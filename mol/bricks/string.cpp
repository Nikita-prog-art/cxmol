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
        // New text is edited from its end, whichever direction it reads.
        caret_ = valueLength_;
        invalidate();
    }

    cx::StringView String::Value() const noexcept {
        return cx::StringView(value_, valueLength_);
    }

    u32 String::caret() const noexcept {
        return caret_;
    }

    bool String::insert(u32 offset, cx::StringView text) {
        if (offset > valueLength_ || text.empty()) {
            return false;
        }

        u32 room = valueCapacity - valueLength_;
        u32 count = text.length() < room ? static_cast<u32>(text.length()) : room;

        // Never cut a UTF-8 sequence at the capacity edge: drop the partial
        // trailing cluster instead of storing continuation bytes.
        if (count < text.length()) {
            count = cx::prevClusterBoundary(text, count);
        }
        if (count == 0) {
            return false;
        }

        for (u32 i = valueLength_; i > offset; --i) {
            value_[i - 1 + count] = value_[i - 1];
        }
        for (u32 i = 0; i < count; ++i) {
            value_[offset + i] = static_cast<u8>(text[i]);
        }

        valueLength_ += count;
        caret_ = offset + count;
        invalidate();

        return true;
    }

    Cursor String::cursor() const {
        // A disabled field is not an editing surface, so it does not advertise
        // the text cursor (ViewRoot::cursor() walks the hover chain and shows
        // the first non-Arrow cursor, so the arrow is what the host gets).
        return Disabled() ? Cursor::Arrow : Cursor::Text;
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

        // The committed bytes are inserted at the caret (the end for the
        // default caret), so an IME commit is a paste-like edit and RTL text
        // pasted into the todo input keeps its bytes intact.
        insert(caret_, cx::StringView(composition_, compositionLength_));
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
        if (Disabled()) {
            // A disabled field never consumes IME composition: the event falls
            // through to the ancestors, like every other input path here.
            return false;
        }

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
        if (Disabled()) {
            // Not editable and not a key sink: returning false lets the key
            // bubble (a disabled field is not focused either, see View::canFocus).
            return false;
        }

        switch (event.key) {
            case Key::Escape:
                blur();
                return true;
            case Key::Enter:
                invokeSubmit();
                return true;
            case Key::Left:
            case Key::Right: {
                const cx::StringView value = Value();
                const bool rtl = cx::textDirection(value) == cx::TextDirection::Rtl;

                // Left moves the caret's visual x left. In LTR text that is the
                // previous logical cluster; in RTL text the text runs right to
                // left, so it is the next logical cluster.
                const bool forward = (event.key == Key::Left) == rtl;
                const u32 next = forward ? cx::nextClusterBoundary(value, caret_) : cx::prevClusterBoundary(value, caret_);

                if (next != caret_) {
                    caret_ = next;
                    invalidate();
                }
                return true;
            }
            case Key::Backspace: {
                const u32 begin = cx::prevClusterBoundary(Value(), caret_);

                if (begin < caret_) {
                    for (u32 i = caret_; i < valueLength_; ++i) {
                        value_[begin + (i - caret_)] = value_[i];
                    }

                    valueLength_ -= caret_ - begin;
                    caret_ = begin;
                    invalidate();
                }
                return true;
            }
            default:
                break;
        }

        u8 byte = 0;

        if (!keyByte(event, byte)) {
            return false;
        }

        // Full: the key is consumed (so it does not bubble) but nothing
        // changes, so no frame is requested.
        (void)insert(caret_, cx::StringView(&byte, 1));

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
        const bool down = Disabled();
        const bool ring = focused() && !down;
        const f32 ringWidth = ring ? theme.focusRingWidth : 0.0f;
        const bool hot = hoveredNow() && !ring && !down;
        const Color base = down ? blend(theme.surface, theme.pageBackground, 0.5f) : theme.surface;
        const Color surface = hot ? blend(base, theme.text, 0.06f) : base;

        if (ring) {
            out.round(box, theme.radius + ringWidth, theme.focusRing);
            out.round(box.inset(ringWidth), theme.radius, surface);
        } else {
            out.round(box, theme.radius, surface);
        }

        const Rect inner = box.inset(ringWidth);
        const f32 baselineY = inner.y + (inner.h - metrics.lineHeight) * 0.5f + metrics.ascent;

        const cx::StringView shown = composing_ ? cx::StringView(composition_, compositionLength_) : Value();
        const cx::StringView display = shown.empty() ? Hint() : shown;
        const bool muted = shown.empty() || down;

        // Paragraph alignment follows the base direction: an RTL value starts at
        // the inner right edge, an LTR or neutral value at the left edge exactly
        // as before. An empty field aligns its hint the same way, so an LTR hint
        // keeps the old left origin. The text is not reordered here; the backend
        // returns visual-order glyphs and this only places the run.
        const bool rtl = cx::textDirection(display) == cx::TextDirection::Rtl;
        const f32 displayWidth = display.empty() ? 0.0f : bricksTextBackend().measure(display, theme.textStyle);
        const f32 originX = rtl ? inner.x + inner.w - theme.insetX - displayWidth : inner.x + theme.insetX;
        const Point origin{originX, baselineY};

        if (!display.empty()) {
            out.text(origin, display, muted ? theme.muted : theme.text);
        }

        if (!ring) {
            return;
        }

        // Caret at the visual x of the logical prefix [0, caret_). The prefix
        // grows rightwards in LTR text and leftwards from the run's right edge
        // in RTL text. During composition the preview replaces the value, so
        // the caret sits at the preview's reading end.
        const cx::StringView prefix = composing_ ? shown : cx::StringView(Value().data(), caret_);
        const f32 prefixWidth = bricksTextBackend().measure(prefix, theme.textStyle);
        const f32 caretX = rtl ? originX + displayWidth - prefixWidth : originX + prefixWidth;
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

    void String::a11yName(stl::Buffer& out) const {
        // The hint names the field; the typed text is its value, so the name
        // stays stable while the user types.
        stl::StringView text = Hint();
        out.append(text.data(), text.length());
    }

    void String::a11yValue(stl::Buffer& out) const {
        stl::StringView text = Value();
        out.append(text.data(), text.length());
    }

    bool String::a11ySetValue(stl::StringView text) {
        if (Disabled()) {
            // No editable action on a disabled field, whichever path asks
            // (AT-SPI EditableText.SetTextContents or UIA IValueProvider).
            return false;
        }

        // Goes through setValue(), the same property write typing uses, so the
        // accessible write costs one frame and never bypasses view state.
        const bool same = Value() == text;
        setValue(text);

        return !same;
    }
}
