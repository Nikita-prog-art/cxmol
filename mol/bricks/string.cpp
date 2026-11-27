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

        // Largest editing-cluster boundary at or before `offset`. A toolkit's
        // composition cursor arrives as a byte offset and may be stale (the
        // preview was truncated) or land inside a glyph (a combining mark); snap
        // it back so the caret never splits a cluster. Malformed bytes decode as
        // one-byte clusters, exactly like every other decoder in mol/text.
        u32 clusterFloor(cx::StringView text, u32 offset) noexcept {
            u32 boundary = 0;

            while (boundary < offset) {
                const u32 next = cx::nextClusterBoundary(text, boundary);

                if (next <= boundary || next > offset) {
                    break;
                }

                boundary = next;
            }

            return boundary;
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
        return Cursor::Text;
    }

    bool String::hoveredNow() const noexcept {
        const ViewRoot* owner = root();

        return owner != nullptr && owner->hovered() == this;
    }

    void String::startComposition(cx::StringView preview, u32 caret) {
        updateComposition(preview, caret);
    }

    void String::updateComposition(cx::StringView preview, u32 caret) {
        const u32 length = preview.length() > valueCapacity ? valueCapacity : static_cast<u32>(preview.length());

        for (u32 i = 0; i < length; ++i) {
            composition_[i] = static_cast<u8>(preview[i]);
        }

        compositionLength_ = length;

        // The IME cursor is a byte offset into the preview it just gave us: a
        // stale one can point past a truncated copy or into a glyph, so it is
        // clamped and snapped to the start of its cluster. No reported cursor
        // means the end of the preview, which is where the pre-B16 bridge left
        // the caret.
        const cx::StringView shown(composition_, compositionLength_);
        compositionCaret_ = caret == noTextCaret ? compositionLength_ : clusterFloor(shown, caret < compositionLength_ ? caret : compositionLength_);

        composing_ = true;
        invalidate();
    }

    void String::commitComposition() {
        if (!composing_) {
            return;
        }

        // The committed bytes are inserted at the caret (the end for the
        // default caret), so an IME commit is a paste-like edit and RTL text
        // pasted into the todo input keeps its bytes intact. The preview cursor
        // does not split the commit.
        insert(caret_, cx::StringView(composition_, compositionLength_));
        compositionLength_ = 0;
        compositionCaret_ = 0;
        composing_ = false;
        invalidate();
    }

    void String::cancelComposition() {
        if (!composing_) {
            return;
        }

        compositionLength_ = 0;
        compositionCaret_ = 0;
        composing_ = false;
        invalidate();
    }

    cx::StringView String::composition() const noexcept {
        return cx::StringView(composition_, compositionLength_);
    }

    u32 String::compositionCaret() const noexcept {
        return composing_ ? compositionCaret_ : 0;
    }

    bool String::composing() const noexcept {
        return composing_;
    }

    bool String::onEvent(Event const& event) {
        switch (event.type) {
            case EventType::CompositionStart:
            case EventType::CompositionUpdate:
                updateComposition(event.text, event.textCaret);
                return true;
            case EventType::CompositionCommit:
                if (composing_) {
                    updateComposition(event.text, event.textCaret);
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

    Rect String::caretRectIn(Rect inner, cx::StringView display, f32 displayWidth) const {
        const Theme& theme = bricksTheme();
        const TextMetrics metrics = bricksTextBackend().metrics(theme.textStyle);
        const f32 baselineY = inner.y + (inner.h - metrics.lineHeight) * 0.5f + metrics.ascent;

        // Paragraph alignment follows the base direction: an RTL run starts at
        // the inner right edge, an LTR or neutral one at the left edge. The
        // backend returns visual-order glyphs; this only places the run.
        const bool rtl = cx::textDirection(display) == cx::TextDirection::Rtl;
        const f32 originX = rtl ? inner.x + inner.w - theme.insetX - displayWidth : inner.x + theme.insetX;

        // The caret sits at the visual x of the logical prefix before it: the
        // value's [0, caret_) normally, the preview's [0, compositionCaret_)
        // while composing (the IME cursor inside the preview). In RTL text the
        // prefix grows leftwards from the run's right edge.
        const cx::StringView prefix = composing_ ? cx::StringView(composition_, compositionCaret_) : cx::StringView(Value().data(), caret_);
        const f32 prefixWidth = bricksTextBackend().measure(prefix, theme.textStyle);
        const f32 caretX = rtl ? originX + displayWidth - prefixWidth : originX + prefixWidth;
        const f32 caretHeight = metrics.ascent + metrics.descent - 4.0f;

        return Rect{caretX, baselineY - metrics.ascent + 2.0f, 1.0f, caretHeight > 0.0f ? caretHeight : 0.0f};
    }

    Rect String::caretRect() const {
        if (!arranged() || !focused()) {
            return Rect{};
        }

        // paint() insets the focus ring before drawing; the caret rectangle must
        // land on the same pixel it draws at.
        const Theme& theme = bricksTheme();
        const cx::StringView shown = composing_ ? cx::StringView(composition_, compositionLength_) : Value();
        const cx::StringView display = shown.empty() ? Hint() : shown;
        const f32 displayWidth = display.empty() ? 0.0f : bricksTextBackend().measure(display, theme.textStyle);

        return caretRectIn(windowBounds().inset(theme.focusRingWidth), display, displayWidth);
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
        const f32 baselineY = inner.y + (inner.h - metrics.lineHeight) * 0.5f + metrics.ascent;

        const cx::StringView shown = composing_ ? cx::StringView(composition_, compositionLength_) : Value();
        const cx::StringView display = shown.empty() ? Hint() : shown;
        const bool muted = shown.empty();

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

        out.rect(caretRectIn(inner, display, displayWidth), theme.text);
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
        // Goes through setValue(), the same property write typing uses, so the
        // accessible write costs one frame and never bypasses view state.
        const bool same = Value() == text;
        setValue(text);

        return !same;
    }
}
