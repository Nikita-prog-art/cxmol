#include <mol/bricks/string.h>

#include <mol/bricks/theme.h>
#include <mol/host/clipboard.h>
#include <mol/host/host.h>
#include <mol/text/text.h>

namespace cx {
    namespace {
        // Largest editing-cluster boundary at or before `limit`: the truncation
        // rule for the fixed value buffer. A base character and its combining
        // marks stay together and a multi-byte sequence is never cut in half.
        u32 clusterFloor(cx::StringView text, u32 limit) noexcept {
            if (limit >= text.length()) {
                return static_cast<u32>(text.length());
            }

            u32 boundary = 0;

            for (u32 next = cx::nextClusterBoundary(text, 0); next != 0 && next <= limit; next = cx::nextClusterBoundary(text, next)) {
                boundary = next;

                if (next == limit) {
                    break;
                }
            }

            return boundary;
        }

        // Smallest editing-cluster boundary at or after `offset`: the outward
        // edge an accessible delete/selection uses, so a partial cluster is
        // covered whole instead of split. An exact boundary stays put.
        u32 clusterCeil(cx::StringView text, u32 offset) noexcept {
            const u32 floor = clusterFloor(text, offset);

            return floor == offset ? offset : cx::nextClusterBoundary(text, floor);
        }

        // Drops a trailing UTF-8 sequence the source itself cut short, so a
        // stored value never ends with a lead byte or a partial continuation.
        // Malformed bytes inside the text stay untouched: they are one-byte
        // clusters, like every decoder in mol/text.
        u32 withoutIncompleteTail(cx::StringView text, u32 length) noexcept {
            if (length == 0 || length > text.length()) {
                return length;
            }

            const u8 last = text[length - 1];

            if ((last & 0xC0u) != 0x80u) {
                // ASCII, or a lead byte with no continuation bytes after it.
                return last < 0x80u ? length : length - 1;
            }

            u32 start = length - 1;

            while (start > 0 && (text[start] & 0xC0u) == 0x80u && length - start < 4u) {
                --start;
            }

            const u8 lead = text[start];
            u32 expected = 0;

            if ((lead & 0xE0u) == 0xC0u) {
                expected = 2;
            } else if ((lead & 0xF0u) == 0xE0u) {
                expected = 3;
            } else if ((lead & 0xF8u) == 0xF0u) {
                expected = 4;
            }

            return expected == 0 || start + expected <= length ? length : start;
        }

        // Bytes of `text` a fixed capacity can store: at most `limit`, on a
        // cluster boundary, without an incomplete trailing sequence.
        u32 storableLength(cx::StringView text, u32 limit) noexcept {
            return withoutIncompleteTail(text, clusterFloor(text, limit));
        }

        // True when `text` is text a field can insert: non-empty and free of
        // control bytes. A host may attach the layout's character to a key
        // event (Qt6/GTK4 do); a control byte there is a chord, not text.
        bool printableText(cx::StringView text) noexcept {
            if (text.empty()) {
                return false;
            }

            for (u8 byte : text) {
                if (byte < 0x20u || byte == 0x7Fu) {
                    return false;
                }
            }

            return true;
        }
    }

    String::String() noexcept {
        setCanFocus(true);
        setCursor(Cursor::Text);
        setAlign(TextAlign::Start);
    }

    String::~String() = default;

    void String::setValue(cx::StringView value) {
        // Truncation is cluster safe: the stored prefix never ends inside a
        // UTF-8 sequence, so Value() is valid UTF-8 whenever the input prefix
        // is (malformed interior bytes are one-byte clusters, as in mol/text).
        const u32 stored = storableLength(value, valueCapacity);

        if (stored == valueLength_ && cx::StringView(value_, valueLength_) == value.prefix(stored)) {
            return;
        }

        for (u32 i = 0; i < stored; ++i) {
            value_[i] = value[i];
        }

        valueLength_ = stored;
        // New text is edited from its end, whichever direction it reads, with
        // no selection left over from the previous value.
        caret_ = valueLength_;
        anchor_ = caret_;
        invalidate();
    }

    cx::StringView String::Value() const noexcept {
        return cx::StringView(value_, valueLength_);
    }

    u32 String::caret() const noexcept {
        return caret_;
    }

    u32 String::anchor() const noexcept {
        return anchor_;
    }

    u32 String::selectionBegin() const noexcept {
        return anchor_ < caret_ ? anchor_ : caret_;
    }

    u32 String::selectionEnd() const noexcept {
        return anchor_ < caret_ ? caret_ : anchor_;
    }

    bool String::hasSelection() const noexcept {
        return anchor_ != caret_;
    }

    cx::StringView String::selection() const noexcept {
        const u32 begin = selectionBegin();

        return cx::StringView(value_ + begin, selectionEnd() - begin);
    }

    void String::moveCaret(u32 offset, bool extend) {
        // Collapsing a selection can change the highlight without moving the
        // caret (Home on a field already at offset 0), so the anchor change is
        // its own reason for a frame.
        const bool anchorChanged = !extend && anchor_ != offset;

        if (!extend) {
            anchor_ = offset;
        }
        if (offset != caret_ || anchorChanged) {
            caret_ = offset;
            invalidate();
        }
    }

    bool String::deleteRange(u32 begin, u32 end) {
        if (begin >= end || end > valueLength_) {
            return false;
        }

        for (u32 i = end; i < valueLength_; ++i) {
            value_[begin + (i - end)] = value_[i];
        }

        valueLength_ -= end - begin;
        caret_ = begin;
        anchor_ = begin;
        invalidate();

        return true;
    }

    void String::selectAll() {
        if (valueLength_ == 0 || (anchor_ == 0 && caret_ == valueLength_)) {
            return;
        }

        anchor_ = 0;
        caret_ = valueLength_;
        invalidate();
    }

    void String::copySelection() {
        if (hasSelection()) {
            clipboard().set(selection());
        }
    }

    void String::cutSelection() {
        if (!hasSelection()) {
            return;
        }

        clipboard().set(selection());
        deleteRange(selectionBegin(), selectionEnd());
    }

    void String::paste() {
        // Pull the system copy in first: a host with a backend may have a newer
        // copy than the in-process one (text copied in another application).
        clipboard().refresh();

        const cx::StringView text = clipboard().text();

        if (text.empty()) {
            return;
        }

        if (hasSelection()) {
            deleteRange(selectionBegin(), selectionEnd());
        }

        (void)insert(caret_, text);
    }

    bool String::insert(u32 offset, cx::StringView text) {
        if (offset > valueLength_ || text.empty()) {
            return false;
        }

        u32 room = valueCapacity - valueLength_;
        u32 count = text.length() < room ? static_cast<u32>(text.length()) : room;

        // Never cut a UTF-8 sequence at the capacity edge: stop on the last
        // cluster boundary at or before the room left, and drop a trailing
        // sequence the source itself cut short.
        count = storableLength(text, count);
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
        // An insertion replaces the selection and collapses the anchor onto the
        // caret, so nothing stays highlighted behind newly typed text.
        caret_ = offset + count;
        anchor_ = caret_;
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

    void String::startComposition(cx::StringView preview, u32 caret) {
        updateComposition(preview, caret);
    }

    void String::updateComposition(cx::StringView preview, u32 caret) {
        // The preview lives in the same fixed buffer as the value, so it is
        // truncated by the same cluster-safe rule: a preview never ends with
        // half a code point, and committing it can never store one.
        const u32 length = storableLength(preview, valueCapacity);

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

        // The committed bytes replace the selection and are inserted at the
        // caret, so an IME commit is a paste-like edit and RTL text pasted into
        // the todo input keeps its bytes intact.
        if (hasSelection()) {
            deleteRange(selectionBegin(), selectionEnd());
        }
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
        if (Disabled()) {
            // A disabled field never consumes IME composition: the event falls
            // through to the ancestors, like every other input path here.
            return false;
        }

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
        if (Disabled()) {
            // Not editable and not a key sink: returning false lets the key
            // bubble (a disabled field is not focused either, see View::canFocus).
            return false;
        }

        // Win/Super chords belong to the desktop, never to the field.
        if (hasMod(event.mods, Mods::Super)) {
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
                const bool shift = hasMod(event.mods, Mods::Shift);

                // Left moves the caret's visual x left. In LTR text that is the
                // previous logical cluster; in RTL text the text runs right to
                // left, so it is the next logical cluster.
                const bool visualLeft = event.key == Key::Left;

                if (hasSelection() && !shift) {
                    // A plain arrow collapses the selection onto its visual
                    // edge instead of moving one more cluster.
                    moveCaret((visualLeft == rtl) ? selectionEnd() : selectionBegin(), false);
                    return true;
                }

                const bool forward = visualLeft == rtl;
                const u32 next = forward ? cx::nextClusterBoundary(value, caret_) : cx::prevClusterBoundary(value, caret_);

                moveCaret(next, shift);
                return true;
            }
            case Key::Backspace: {
                if (hasSelection()) {
                    deleteRange(selectionBegin(), selectionEnd());
                    return true;
                }

                const u32 begin = cx::prevClusterBoundary(Value(), caret_);

                if (begin < caret_) {
                    for (u32 i = caret_; i < valueLength_; ++i) {
                        value_[begin + (i - caret_)] = value_[i];
                    }

                    valueLength_ -= caret_ - begin;
                    caret_ = begin;
                    anchor_ = begin;
                    invalidate();
                }
                return true;
            }
            case Key::Delete: {
                if (hasSelection()) {
                    deleteRange(selectionBegin(), selectionEnd());
                    return true;
                }

                // Deletes the cluster after the caret, mirroring Backspace. A
                // Delete at the logical end is consumed and changes nothing.
                const u32 end = cx::nextClusterBoundary(Value(), caret_);

                if (end > caret_) {
                    for (u32 i = end; i < valueLength_; ++i) {
                        value_[caret_ + (i - end)] = value_[i];
                    }

                    valueLength_ -= end - caret_;
                    invalidate();
                }
                return true;
            }
            case Key::Home:
            case Key::End: {
                // Logical edges of the single line: Home is the first cluster
                // and End the last, whichever direction the value reads. In RTL
                // text Home therefore sits at the visual right edge, exactly
                // where the caret starts after typing. Shift keeps the anchor,
                // so Shift+Home/End extends the selection to that edge.
                const u32 next = event.key == Key::Home ? 0u : valueLength_;

                moveCaret(next, hasMod(event.mods, Mods::Shift));
                return true;
            }
            default:
                break;
        }

        // Ctrl chords are the field's shortcuts. Alt is left alone (a host may
        // use it for menu access), and an unknown chord is not text: a host that
        // reports the layout's character on the key event would otherwise type
        // on Ctrl+C.
        if (hasMod(event.mods, Mods::Ctrl)) {
            if (hasMod(event.mods, Mods::Alt)) {
                return false;
            }

            switch (event.key) {
                case Key::A:
                    selectAll();
                    return true;
                case Key::C:
                    copySelection();
                    return true;
                case Key::X:
                    cutSelection();
                    return true;
                case Key::V:
                    paste();
                    return true;
                default:
                    return false;
            }
        }

        if (hasMod(event.mods, Mods::Alt)) {
            return false;
        }

        // A printable key replaces the selection: the highlighted range is the
        // text the user is about to overwrite.
        if (hasSelection()) {
            deleteRange(selectionBegin(), selectionEnd());
        }

        // A backend-provided character wins over the key code: it is what the
        // real layout produced (and the only source of non-ASCII typing).
        if (printableText(event.text)) {
            (void)insert(caret_, event.text);
            return true;
        }

        const u8 byte = cx::keyAscii(event.key, event.mods);

        if (byte == 0) {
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

    f32 String::runOriginX(Rect inner, cx::StringView display, f32 displayWidth) const {
        const Theme& theme = bricksTheme();
        const f32 textBoxWidth = inner.w - 2.0f * theme.insetX;

        // Start/End follow the paragraph direction: an RTL run starts at the
        // inner right edge and an LTR or neutral one at the left, which is the
        // pre-B6 behaviour for the default Align.
        return inner.x + theme.insetX + textAlignOffset(Align(), cx::textDirection(display), textBoxWidth, displayWidth);
    }

    bool String::caretXInRun(cx::StringView display, u32 offset, f32& x) const {
        // The value buffer is 64 bytes, so a display run is at most 64 code
        // points; 128 glyph slots cover a mark/ligature expansion with room to
        // spare. A hint is not bounded by that, hence the truncated => fallback
        // contract with the caller.
        constexpr size_t glyphSlots = 2 * valueCapacity;

        if (display.empty()) {
            x = 0.0f;
            return true;
        }

        Glyph glyphs[glyphSlots];
        const Theme& theme = bricksTheme();
        const ShapedText shaped = bricksTextBackend().shape(display, theme.textStyle, glyphs, glyphSlots);

        if (shaped.truncated || shaped.count == 0) {
            return false;
        }

        const bool atEnd = offset >= display.length();
        u32 target = 0;
        bool haveTarget = false;

        for (size_t i = 0; i < shaped.count; ++i) {
            const u32 cluster = glyphs[i].byteOffset;

            if (atEnd || cluster <= offset) {
                if (!haveTarget || cluster > target) {
                    target = cluster;
                    haveTarget = true;
                }
            }
        }

        if (!haveTarget) {
            return false;
        }

        bool found = false;
        bool odd = false;
        f32 left = 0.0f;
        f32 right = 0.0f;

        for (size_t i = 0; i < shaped.count; ++i) {
            if (glyphs[i].byteOffset != target) {
                continue;
            }

            const f32 glyphLeft = glyphs[i].x;
            const f32 glyphRight = glyphs[i].x + glyphs[i].advance;

            if (!found) {
                left = glyphLeft;
                right = glyphRight;
                odd = (glyphs[i].level & 1u) != 0;
                found = true;
            } else {
                left = glyphLeft < left ? glyphLeft : left;
                right = glyphRight > right ? glyphRight : right;
            }
        }

        if (!found) {
            return false;
        }

        // An odd (RTL) cluster puts the caret at its right edge when the offset
        // is before it, and at its left edge at the logical end; an even (LTR)
        // cluster is the mirror image. This is the visual boundary of the
        // cluster, with the logical byteOffset preserved by the caller.
        if (atEnd) {
            x = odd ? left : right;
        } else {
            x = odd ? right : left;
        }

        return true;
    }

    Rect String::caretRectIn(Rect inner, cx::StringView display, f32 displayWidth) const {
        const Theme& theme = bricksTheme();
        const TextMetrics metrics = bricksTextBackend().metrics(theme.textStyle);
        const f32 baselineY = inner.y + (inner.h - metrics.lineHeight) * 0.5f + metrics.ascent;
        const f32 originX = runOriginX(inner, display, displayWidth);
        const u32 offset = composing_ ? compositionCaret_ : caret_;
        f32 offsetX = 0.0f;

        if (!caretXInRun(display, offset, offsetX)) {
            // The run did not fit the fixed caret scratch (a very long hint):
            // keep the historical measure(prefix) position, mirrored for RTL.
            const bool rtl = cx::textDirection(display) == cx::TextDirection::Rtl;
            const cx::StringView prefix = composing_ ? cx::StringView(composition_, compositionCaret_) : cx::StringView(Value().data(), caret_);
            const f32 prefixWidth = bricksTextBackend().measure(prefix, theme.textStyle);

            offsetX = rtl ? displayWidth - prefixWidth : prefixWidth;
        }

        const f32 caretHeight = metrics.ascent + metrics.descent - 4.0f;

        return Rect{originX + offsetX, baselineY - metrics.ascent + 2.0f, 1.0f, caretHeight > 0.0f ? caretHeight : 0.0f};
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

        // Paragraph alignment follows the base direction for the default Start;
        // End and Center are the other two places. An empty field aligns its
        // hint the same way. The text is not reordered here; the backend returns
        // visual-order glyphs and this only places the run.
        const f32 displayWidth = display.empty() ? 0.0f : bricksTextBackend().measure(display, theme.textStyle);
        const f32 originX = runOriginX(inner, display, displayWidth);
        const Point origin{originX, baselineY};

        // Selection overlay: one translucent Rect behind the text, the same way
        // the IME preview replaces the value instead of adding a command kind.
        // The two edges come from the same shaped-glyph caret mapping as the
        // caret itself, so a mixed run highlights exactly the visual span and
        // the highlight can never drift from the caret. While a composition
        // preview is shown the preview owns the line and no highlight is drawn.
        if (hasSelection() && !composing_ && !display.empty()) {
            const u32 begin = selectionBegin();
            const u32 end = selectionEnd();
            f32 beginX = 0.0f;
            f32 endX = 0.0f;

            if (caretXInRun(display, begin, beginX) && caretXInRun(display, end, endX)) {
                const f32 from = originX + (beginX < endX ? beginX : endX);
                const f32 to = originX + (beginX < endX ? endX : beginX);

                if (to > from) {
                    out.rect(Rect{from, origin.y - metrics.ascent, to - from, metrics.ascent + metrics.descent}, theme.selection);
                }
            } else {
                // Very long hint: the historical logical-prefix span.
                const bool rtl = cx::textDirection(display) == cx::TextDirection::Rtl;
                const f32 beginWidth = bricksTextBackend().measure(cx::StringView(Value().data(), begin), theme.textStyle);
                const f32 endWidth = bricksTextBackend().measure(cx::StringView(Value().data(), end), theme.textStyle);
                const f32 from = rtl ? originX + displayWidth - endWidth : originX + beginWidth;
                const f32 to = rtl ? originX + displayWidth - beginWidth : originX + endWidth;

                if (to > from) {
                    out.rect(Rect{from, origin.y - metrics.ascent, to - from, metrics.ascent + metrics.descent}, theme.selection);
                }
            }
        }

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

    u32 String::a11yCaretOffset() const noexcept {
        return caret_;
    }

    u32 String::a11ySelectionStart() const noexcept {
        return hasSelection() ? selectionBegin() : a11yNoOffset;
    }

    u32 String::a11ySelectionEnd() const noexcept {
        return hasSelection() ? selectionEnd() : a11yNoOffset;
    }

    bool String::a11yInsertText(u32 offset, cx::StringView text) {
        // Same one enabled state as a11ySetValue(): a disabled field is not an
        // editing surface, whichever provider thread asks (B21 + B18).
        if (Disabled()) {
            return false;
        }

        // Insertion before the cluster that holds `offset`: a client offset
        // can point between a base character and its combining mark, and this
        // field never stores half a cluster.
        const u32 limit = offset > valueLength_ ? valueLength_ : offset;

        return insert(clusterFloor(Value(), limit), text);
    }

    bool String::a11yDeleteText(u32 start, u32 end) {
        if (Disabled()) {
            return false;
        }

        u32 begin = start > valueLength_ ? valueLength_ : start;
        u32 finish = end > valueLength_ ? valueLength_ : end;

        if (finish <= begin) {
            return false;
        }

        // Deleting part of a cluster deletes the whole cluster: both edges
        // expand outward, so the value never ends up inside a grapheme.
        begin = clusterFloor(Value(), begin);
        finish = clusterCeil(Value(), finish);

        return deleteRange(begin, finish);
    }

    bool String::a11ySetCaretOffset(u32 offset) {
        // No caret on a disabled field: it never takes focus, so a caret write
        // would draw an editing surface the user cannot reach.
        if (Disabled()) {
            return false;
        }

        const u32 limit = offset > valueLength_ ? valueLength_ : offset;

        moveCaret(clusterFloor(Value(), limit), false);

        return true;
    }

    bool String::a11ySetSelection(u32 start, u32 end) {
        if (Disabled()) {
            return false;
        }

        u32 begin = start > valueLength_ ? valueLength_ : start;
        u32 finish = end > valueLength_ ? valueLength_ : end;

        if (finish < begin) {
            const u32 swap = begin;
            begin = finish;
            finish = swap;
        }

        // Both edges land on cluster boundaries; a partial cluster at either
        // end is included whole (see a11yDeleteText).
        begin = clusterFloor(Value(), begin);
        finish = clusterCeil(Value(), finish);

        if (anchor_ == begin && caret_ == finish) {
            return true;
        }

        anchor_ = begin;
        caret_ = finish;
        invalidate();

        return true;
    }
}
