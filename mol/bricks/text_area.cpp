#include <mol/bricks/text_area.h>

#include <mol/bricks/theme.h>
#include <mol/host/clipboard.h>
#include <mol/host/host.h>
#include <mol/layout/layout.h>
#include <mol/text/selection.h>
#include <mol/text/text.h>
#include <mol/time/clock.h>

namespace cx {
    namespace {
        // Largest editing-cluster boundary at or before `limit`: the truncation
        // rule for the fixed value buffer (same rule as String).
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

        u32 withoutIncompleteTail(cx::StringView text, u32 length) noexcept {
            if (length == 0 || length > text.length()) {
                return length;
            }

            const u8 last = text[length - 1];

            if ((last & 0xC0u) != 0x80u) {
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

        u32 storableLength(cx::StringView text, u32 limit) noexcept {
            return withoutIncompleteTail(text, clusterFloor(text, limit));
        }

        // A character a field can type: non-empty and free of control bytes.
        // Newline is inserted only by the explicit Shift+Enter path; a host's
        // character event must not smuggle one in from a chord.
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

        // Drops CR and NUL from text that arrives through paste or a commit:
        // carriage returns in a multi-line copy would otherwise paint as boxes.
        u32 sanitizedLength(stl::StringView text, u32 limit) noexcept {
            u32 out = 0;

            for (u32 i = 0; i < text.length() && out < limit; ++i) {
                const u8 byte = text[i];

                if (byte == u8'\r' || byte == 0) {
                    continue;
                }

                ++out;
            }

            return out;
        }
    }

    TextArea::TextArea() noexcept {
        setCanFocus(true);
        setCursor(Cursor::Text);
        setPadding(0.0f);
        setRows(2);
        setMaxHeight(0.0f);
    }

    TextArea::~TextArea() = default;

    void TextArea::setValue(cx::StringView value) {
        const u32 stored = storableLength(value, valueCapacity);

        if (stored == valueLength_ && cx::StringView(value_, valueLength_) == value.prefix(stored)) {
            return;
        }

        for (u32 i = 0; i < stored; ++i) {
            value_[i] = value[i];
        }

        valueLength_ = stored;
        caret_ = valueLength_;
        anchor_ = caret_;
        layoutValid_ = false;
        scrollY_ = 0.0f;
        desiredX_ = -1.0f;
        caretScrollPending_ = true;
        invalidate();
    }

    cx::StringView TextArea::Value() const noexcept {
        return cx::StringView(value_, valueLength_);
    }

    u32 TextArea::caret() const noexcept {
        return caret_;
    }

    u32 TextArea::anchor() const noexcept {
        return anchor_;
    }

    u32 TextArea::selectionBegin() const noexcept {
        return anchor_ < caret_ ? anchor_ : caret_;
    }

    u32 TextArea::selectionEnd() const noexcept {
        return anchor_ < caret_ ? caret_ : anchor_;
    }

    bool TextArea::hasSelection() const noexcept {
        return anchor_ != caret_;
    }

    cx::StringView TextArea::selection() const noexcept {
        const u32 begin = selectionBegin();

        return cx::StringView(value_ + begin, selectionEnd() - begin);
    }

    void TextArea::selectAll() {
        if (valueLength_ == 0 || (anchor_ == 0 && caret_ == valueLength_)) {
            return;
        }

        anchor_ = 0;
        caret_ = valueLength_;
        desiredX_ = -1.0f;
        invalidate();
    }

    void TextArea::copySelection() {
        if (hasSelection()) {
            clipboard().set(selection());
        }
    }

    void TextArea::cutSelection() {
        if (!hasSelection()) {
            return;
        }

        clipboard().set(selection());
        deleteRange(selectionBegin(), selectionEnd());
    }

    void TextArea::paste() {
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

    void TextArea::moveCaret(u32 offset, bool extend) {
        if (offset > valueLength_) {
            offset = valueLength_;
        }

        const bool anchorChanged = !extend && anchor_ != offset;

        if (!extend) {
            anchor_ = offset;
        }
        if (offset != caret_ || anchorChanged) {
            caret_ = offset;
            caretScrollPending_ = true;
            invalidate();
        }
    }

    bool TextArea::insert(u32 offset, cx::StringView text) {
        if (offset > valueLength_ || text.empty()) {
            return false;
        }

        const u32 room = valueCapacity - valueLength_;
        u32 count = text.length() < room ? static_cast<u32>(text.length()) : room;

        count = sanitizedLength(text, count);

        if (count == 0) {
            return false;
        }

        // Copy the bytes that fit, dropping CR/NUL on the way, and cut the
        // stored prefix on a cluster boundary so a multi-byte sequence is never
        // split by the capacity edge.
        u8 scratch[valueCapacity];
        u32 stored = 0;

        for (u32 i = 0; i < text.length() && stored < count; ++i) {
            const u8 byte = text[i];

            if (byte == u8'\r' || byte == 0) {
                continue;
            }

            scratch[stored++] = byte;
        }

        stored = storableLength(cx::StringView(scratch, stored), stored);

        if (stored == 0) {
            return false;
        }

        for (u32 i = valueLength_; i > offset; --i) {
            value_[i - 1 + stored] = value_[i - 1];
        }
        for (u32 i = 0; i < stored; ++i) {
            value_[offset + i] = scratch[i];
        }

        valueLength_ += stored;
        caret_ = offset + stored;
        anchor_ = caret_;
        layoutValid_ = false;
        desiredX_ = -1.0f;
        caretScrollPending_ = true;
        invalidate();

        return true;
    }

    bool TextArea::deleteRange(u32 begin, u32 end) {
        if (begin >= end || end > valueLength_) {
            return false;
        }

        for (u32 i = end; i < valueLength_; ++i) {
            value_[begin + (i - end)] = value_[i];
        }

        valueLength_ -= end - begin;
        caret_ = begin;
        anchor_ = begin;
        layoutValid_ = false;
        desiredX_ = -1.0f;
        caretScrollPending_ = true;
        invalidate();

        return true;
    }

    Cursor TextArea::cursor() const {
        return Disabled() ? Cursor::Arrow : Cursor::Text;
    }

    bool TextArea::growsInFlex() const {
        return true;
    }

    void TextArea::ensureLayout(f32 textWidth) const {
        const cx::StringView value = Value();

        if (textWidth < 1.0f) {
            textWidth = 1.0f;
        }

        if (layoutValid_ && laidWidth_ == textWidth && laidLength_ == value.length()) {
            return;
        }

        TextBackend& backend = bricksTextBackend();
        const TextStyle style = bricksTheme().textStyle;
        const BlockLayout probe = layoutBlock(backend, value, style, textWidth, nullptr, 0);
        const size_t bytes = probe.count * sizeof(BlockLine);

        if (lines_.capacity() < bytes) {
            lines_ = stl::Buffer(bytes);
        }

        layout_ = layoutBlock(backend, value, style, textWidth, static_cast<BlockLine*>(lines_.mutData()), probe.count);

        laidWidth_ = textWidth;
        laidLength_ = value.length();
        layoutValid_ = true;
    }

    f32 TextArea::textInsetX() const noexcept {
        return bricksTheme().insetX;
    }

    f32 TextArea::textInsetY() const noexcept {
        return bricksTheme().insetY;
    }

    u32 TextArea::lineOfCaret() const {
        const BlockLine* lines = static_cast<const BlockLine*>(lines_.data());

        return static_cast<u32>(blockLineAt(lines, layout_.stored < layout_.count ? layout_.stored : layout_.count, caret_));
    }

    f32 TextArea::caretXInLine(u32 lineIndex) const {
        const size_t count = layout_.stored < layout_.count ? layout_.stored : layout_.count;

        if (lines_.data() == nullptr || count == 0) {
            return 0.0f;
        }

        if (lineIndex >= count) {
            lineIndex = static_cast<u32>(count - 1);
        }

        const BlockLine* lines = static_cast<const BlockLine*>(lines_.data());
        const BlockLine& line = lines[lineIndex];
        const cx::StringView value = Value();
        u32 offset = caret_ < line.begin ? line.begin : caret_;

        if (offset > line.end) {
            if (lineIndex + 1 == count) {
                // Line breaking keeps trailing spaces out of the visible line
                // span, but the caret after them still has to move right.
                const u32 length = static_cast<u32>(value.length());

                offset = offset > length ? length : offset;
            } else {
                offset = line.end;
            }
        }

        if (offset <= line.begin) {
            return 0.0f;
        }

        return bricksTextBackend().measure(value.suffix(value.length() - line.begin).prefix(offset - line.begin), bricksTheme().textStyle);
    }

    void TextArea::ensureCaretVisible(Rect textBox) const {
        const size_t count = layout_.stored < layout_.count ? layout_.stored : layout_.count;

        if (count == 0 || isEmpty(textBox)) {
            scrollY_ = 0.0f;
            return;
        }

        const f32 lineHeight = layout_.lineHeight;
        const f32 top = static_cast<f32>(lineOfCaret()) * lineHeight;
        const f32 maxScroll = layout_.height > textBox.h ? layout_.height - textBox.h : 0.0f;

        if (top < scrollY_) {
            scrollY_ = top;
        }
        if (top + lineHeight > scrollY_ + textBox.h) {
            scrollY_ = top + lineHeight - textBox.h;
        }
        if (scrollY_ < 0.0f) {
            scrollY_ = 0.0f;
        }
        if (scrollY_ > maxScroll) {
            scrollY_ = maxScroll;
        }
    }

    Size TextArea::measureContent(Constraints constraints) const {
        const Theme& theme = bricksTheme();
        const TextMetrics metrics = bricksTextBackend().metrics(theme.textStyle);
        const f32 ix = theme.insetX;
        const f32 iy = theme.insetY;
        const f32 preferred = 320.0f;
        const f32 outerWidth = constraints.unboundedWidth() ? preferred : constraints.maxWidth;
        const f32 textWidth = outerWidth > 2.0f * ix ? outerWidth - 2.0f * ix : preferred - 2.0f * ix;

        ensureLayout(textWidth);

        f32 height = layout_.height + 2.0f * iy;
        const f32 minimum = static_cast<f32>(Rows() > 0 ? Rows() : 1u) * metrics.lineHeight + 2.0f * iy;

        if (height < minimum) {
            height = minimum;
        }
        if (MaxHeight() > 0.0f && height > MaxHeight()) {
            height = MaxHeight();
        }

        return clampSize(Size{outerWidth, height}, constraints);
    }

    void TextArea::arrangeContent(Rect content) {
        View::arrangeContent(content);

        const f32 textWidth = content.w - 2.0f * textInsetX();

        if (textWidth > 0.0f) {
            if (!layoutValid_ || laidWidth_ != textWidth) {
                caretScrollPending_ = true;
            }
            ensureLayout(textWidth);

            const f32 textHeight = content.h - 2.0f * textInsetY();
            const f32 maxScroll = layout_.height > textHeight && textHeight > 0.0f
                                      ? layout_.height - textHeight
                                      : 0.0f;
            if (scrollY_ < 0.0f) {
                scrollY_ = 0.0f;
            }
            if (scrollY_ > maxScroll) {
                scrollY_ = maxScroll;
            }
        }
    }

    void TextArea::moveHorizontal(bool left, bool extend) {
        const cx::StringView value = Value();
        const bool shift = extend;

        if (hasSelection() && !shift) {
            moveCaret(left ? selectionBegin() : selectionEnd(), false);
            desiredX_ = -1.0f;
            return;
        }

        const u32 next = left ? prevClusterBoundary(value, caret_) : nextClusterBoundary(value, caret_);

        moveCaret(next, shift);
        desiredX_ = -1.0f;
    }

    void TextArea::moveVertical(i32 delta, bool extend) {
        if (!layoutValid_ || laidWidth_ <= 0.0f) {
            ensureLayout(laidWidth_ > 0.0f ? laidWidth_ : 320.0f);
        }

        const size_t count = layout_.stored < layout_.count ? layout_.stored : layout_.count;

        if (count == 0) {
            return;
        }

        const u32 line = lineOfCaret();

        if (desiredX_ < 0.0f) {
            desiredX_ = caretXInLine(line);
        }

        i32 target = static_cast<i32>(line) + delta;

        if (target < 0) {
            target = 0;
        }
        if (static_cast<size_t>(target) >= count) {
            target = static_cast<i32>(count - 1);
        }

        const BlockLine* lines = static_cast<const BlockLine*>(lines_.data());
        const cx::StringView value = Value();
        const u32 offset = blockOffsetAtX(bricksTextBackend(), value, bricksTheme().textStyle, lines[target], desiredX_);

        moveCaret(offset, extend);
    }

    void TextArea::moveEdge(bool home, bool extend) {
        if (!layoutValid_) {
            ensureLayout(laidWidth_ > 0.0f ? laidWidth_ : 320.0f);
        }

        const size_t count = layout_.stored < layout_.count ? layout_.stored : layout_.count;

        if (count == 0) {
            return;
        }

        const BlockLine* lines = static_cast<const BlockLine*>(lines_.data());
        const BlockLine& line = lines[lineOfCaret()];

        moveCaret(home ? line.begin : line.end, extend);
        desiredX_ = -1.0f;
    }

    Rect TextArea::textBoxRect() const {
        const Theme& theme = bricksTheme();
        const bool ring = focused() && !Disabled() && !Flat();
        const f32 ringWidth = ring ? theme.focusRingWidth : 0.0f;
        const Rect box = windowBounds().inset(ringWidth);
        const f32 ix = textInsetX();
        const f32 iy = textInsetY();

        return Rect{box.x + ix, box.y + iy, box.w - 2.0f * ix, box.h - 2.0f * iy};
    }

    u32 TextArea::offsetAtPoint(Point windowPoint, bool clusterUnderPoint) const {
        const Rect textBox = textBoxRect();

        if (isEmpty(textBox)) {
            return caret_;
        }

        ensureLayout(textBox.w);

        const size_t count = layout_.stored < layout_.count ? layout_.stored : layout_.count;

        if (count == 0 || !(layout_.lineHeight > 0.0f)) {
            return 0;
        }

        const f32 localY = windowPoint.y - textBox.y + scrollY_;
        f32 lineIndex = localY / layout_.lineHeight;

        if (lineIndex < 0.0f) {
            lineIndex = 0.0f;
        }
        if (lineIndex > static_cast<f32>(count - 1)) {
            lineIndex = static_cast<f32>(count - 1);
        }

        const BlockLine* lines = static_cast<const BlockLine*>(lines_.data());
        const BlockLine& line = lines[static_cast<size_t>(lineIndex)];
        const f32 localX = windowPoint.x - textBox.x;
        const Theme& theme = bricksTheme();

        if (!clusterUnderPoint || line.end <= line.begin) {
            return blockOffsetAtX(bricksTextBackend(), Value(), theme.textStyle, line, localX);
        }

        const cx::StringView value = Value();
        const cx::StringView lineText =
            value.suffix(value.length() - line.begin).prefix(line.end - line.begin);
        u32 at = 0;

        while (at < lineText.length()) {
            u32 next = nextClusterBoundary(lineText, at);

            if (next <= at || next > lineText.length()) {
                next = static_cast<u32>(lineText.length());
            }

            const f32 x1 = next == lineText.length()
                               ? bricksTextBackend().measure(lineText, theme.textStyle)
                               : bricksTextBackend().measure(lineText.prefix(next), theme.textStyle);

            if (localX < x1 || next == lineText.length()) {
                return line.begin + at;
            }

            at = next;
        }

        return line.begin;
    }

    bool TextArea::wordSelectionAt(Point windowPoint, u32& begin, u32& end) const {
        const u32 offset = offsetAtPoint(windowPoint, true);

        selectionWordAtOffset(Value(), offset, begin, end);

        return end > begin;
    }

    bool TextArea::paragraphSelectionAt(Point windowPoint, u32& begin, u32& end) const {
        const cx::StringView value = Value();

        if (value.empty()) {
            begin = 0;
            end = 0;
            return false;
        }

        u32 offset = offsetAtPoint(windowPoint, false);

        if (offset > value.length()) {
            offset = static_cast<u32>(value.length());
        }

        u32 start = offset;
        while (start > 0 && value[start - 1] != u8'\n') {
            --start;
        }

        u32 stop = offset;
        while (stop < value.length() && value[stop] != u8'\n') {
            ++stop;
        }

        begin = start;
        end = stop;
        return end > begin;
    }

    void TextArea::setSelection(u32 anchor, u32 caret) {
        if (anchor > valueLength_) {
            anchor = valueLength_;
        }
        if (caret > valueLength_) {
            caret = valueLength_;
        }
        if (anchor_ == anchor && caret_ == caret) {
            return;
        }

        anchor_ = anchor;
        caret_ = caret;
        desiredX_ = -1.0f;
        caretScrollPending_ = true;
        invalidate();
    }

    void TextArea::updateMouseSelection(Point point) {
        const u32 offset = offsetAtPoint(point, false);

        if (!rangeDragBase_) {
            setSelection(anchor_, offset);
            return;
        }

        const u32 start = baseAnchor_ < baseFocus_ ? baseAnchor_ : baseFocus_;
        const u32 end = baseAnchor_ < baseFocus_ ? baseFocus_ : baseAnchor_;

        if (offset < start) {
            setSelection(offset, end);
        } else if (offset > end) {
            setSelection(start, offset);
        } else {
            setSelection(start, end);
        }
    }

    void TextArea::finishMouseSelection(Point point, bool update) {
        if (!mouseDragging_) {
            return;
        }

        if (update && !rangeDragBase_) {
            const u32 offset = offsetAtPoint(point, false);
            setSelection(anchor_, offset);
        }

        mouseDragging_ = false;
        rangeDragBase_ = false;
    }

    void TextArea::placeCaretAt(Point windowPoint) {
        const Rect textBox = textBoxRect();

        if (isEmpty(textBox)) {
            return;
        }

        const u32 offset = offsetAtPoint(windowPoint, false);

        moveCaret(offset, false);
        desiredX_ = -1.0f;
    }

    namespace {
        bool hoveredNow(const View& view) {
            const ViewRoot* owner = view.root();

            return owner != nullptr && owner->hovered() == &view;
        }
    }

    Rect TextArea::caretRectIn(Rect textBox) const {
        const Theme& theme = bricksTheme();
        const TextMetrics metrics = bricksTextBackend().metrics(theme.textStyle);
        const u32 line = lineOfCaret();
        const f32 x = textBox.x + caretXInLine(line);
        const f32 y = textBox.y + static_cast<f32>(line) * layout_.lineHeight - scrollY_;
        const f32 height = metrics.ascent + metrics.descent;

        return Rect{x, y + 2.0f, 1.0f, height > 4.0f ? height - 4.0f : height};
    }

    Rect TextArea::caretRect() const {
        if (!arranged() || !focused()) {
            return Rect{};
        }

        const Theme& theme = bricksTheme();
        const bool ring = focused() && !Disabled() && !Flat();
        const f32 ringWidth = ring ? theme.focusRingWidth : 0.0f;
        const Rect box = windowBounds().inset(ringWidth);
        const f32 ix = textInsetX();
        const f32 iy = textInsetY();
        const Rect textBox{box.x + ix, box.y + iy, box.w - 2.0f * ix, box.h - 2.0f * iy};

        return caretRectIn(textBox);
    }

    bool TextArea::onEvent(Event const& event) {
        if (Disabled()) {
            return false;
        }

        switch (event.type) {
            case EventType::CompositionCommit:
                if (hasSelection()) {
                    deleteRange(selectionBegin(), selectionEnd());
                }
                (void)insert(caret_, event.text);
                return true;
            case EventType::CompositionStart:
            case EventType::CompositionUpdate:
                // The preview is not rendered; the commit below is what types.
                return true;
            case EventType::CompositionCancel:
                return true;
            case EventType::MouseDown:
                if (event.button != MouseButton::Left) {
                    return false;
                }
                {
                    const u64 now = cx::nowUs();
                    bool repeated = false;

                    if (lastClickValid_ && now >= lastClickUs_ &&
                        now - lastClickUs_ <= 450000) {
                        const f32 dx = event.pos.x - lastClickPoint_.x;
                        const f32 dy = event.pos.y - lastClickPoint_.y;
                        if (dx * dx + dy * dy <= 36.0f) {
                            repeated = true;
                        }
                    }

                    if (!repeated) {
                        clickCount_ = 1;
                    } else if (clickCount_ < 3) {
                        ++clickCount_;
                    }

                    u32 start = 0;
                    u32 end = 0;
                    bool word = false;

                    if (clickCount_ == 2) {
                        word = wordSelectionAt(event.pos, start, end);
                    } else if (clickCount_ == 3) {
                        word = paragraphSelectionAt(event.pos, start, end);
                    }

                    mouseDragging_ = true;
                    lastClickValid_ = true;
                    lastClickPoint_ = event.pos;
                    lastClickUs_ = now;

                    if (word) {
                        rangeDragBase_ = true;
                        baseAnchor_ = start;
                        baseFocus_ = end;
                        setSelection(start, end);
                    } else {
                        placeCaretAt(event.pos);
                        rangeDragBase_ = false;
                        baseAnchor_ = anchor_;
                        baseFocus_ = caret_;
                    }
                    return true;
                }
            case EventType::MouseMove:
                if (!mouseDragging_) {
                    return false;
                }
                updateMouseSelection(event.pos);
                return true;
            case EventType::MouseUp:
                if (!mouseDragging_) {
                    return false;
                }
                if (event.button == MouseButton::Left) {
                    finishMouseSelection(event.pos, true);
                }
                return true;
            default:
                return false;
        }
    }

    bool TextArea::selectionDragging() const noexcept {
        return mouseDragging_;
    }

    bool TextArea::handleSelectionDrag(Event const& event) {
        if (!mouseDragging_) {
            return false;
        }
        if (event.type == EventType::MouseMove) {
            updateMouseSelection(event.pos);
            return true;
        }
        if (event.type == EventType::MouseUp) {
            if (event.button == MouseButton::Left) {
                finishMouseSelection(event.pos, true);
            }
            return true;
        }
        return false;
    }

    bool TextArea::onWheel(Event const& event) {
        if (Disabled()) {
            return false;
        }

        const Rect textBox = textBoxRect();

        if (isEmpty(textBox)) {
            return false;
        }

        ensureLayout(textBox.w);

        const f32 maxScroll = layout_.height > textBox.h ? layout_.height - textBox.h : 0.0f;

        if (maxScroll <= 0.0f) {
            return false;
        }

        f32 next = scrollY_ - event.wheel.y * wheelScrollStep;

        if (next < 0.0f) {
            next = 0.0f;
        }
        if (next > maxScroll) {
            next = maxScroll;
        }
        if (next != scrollY_) {
            scrollY_ = next;
            caretScrollPending_ = false;
            invalidate();
        }
        return true;
    }

    bool TextArea::onKeyDown(Event const& event) {
        if (Disabled()) {
            return false;
        }

        // Win/Super chords belong to the desktop (Win+Space switches layouts,
        // Win+letter opens system shortcuts); they must never type or edit.
        if (hasMod(event.mods, Mods::Super)) {
            return false;
        }

        switch (event.key) {
            case Key::Escape:
                blur();
                return true;
            case Key::Enter: {
                if (hasMod(event.mods, Mods::Shift)) {
                    if (hasSelection()) {
                        deleteRange(selectionBegin(), selectionEnd());
                    }
                    (void)insert(caret_, cx::StringView(u8"\n"));
                } else {
                    invokeSubmit();
                }
                return true;
            }
            case Key::Left:
                moveHorizontal(true, hasMod(event.mods, Mods::Shift));
                return true;
            case Key::Right:
                moveHorizontal(false, hasMod(event.mods, Mods::Shift));
                return true;
            case Key::Up:
                moveVertical(-1, hasMod(event.mods, Mods::Shift));
                return true;
            case Key::Down:
                moveVertical(1, hasMod(event.mods, Mods::Shift));
                return true;
            case Key::Home:
                moveEdge(true, hasMod(event.mods, Mods::Shift));
                return true;
            case Key::End:
                moveEdge(false, hasMod(event.mods, Mods::Shift));
                return true;
            case Key::Backspace: {
                if (hasSelection()) {
                    deleteRange(selectionBegin(), selectionEnd());
                    return true;
                }

                const u32 begin = prevClusterBoundary(Value(), caret_);

                if (begin < caret_) {
                    deleteRange(begin, caret_);
                }
                return true;
            }
            case Key::Delete: {
                if (hasSelection()) {
                    deleteRange(selectionBegin(), selectionEnd());
                    return true;
                }

                const u32 end = nextClusterBoundary(Value(), caret_);

                if (end > caret_) {
                    (void)deleteRange(caret_, end);
                }
                return true;
            }
            default:
                break;
        }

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

        if (hasSelection()) {
            deleteRange(selectionBegin(), selectionEnd());
        }

        if (printableText(event.text)) {
            (void)insert(caret_, event.text);
            return true;
        }

        const u8 byte = cx::keyAscii(event.key, event.mods);

        if (byte == 0) {
            return false;
        }

        (void)insert(caret_, cx::StringView(&byte, 1));

        return true;
    }

    void TextArea::paint(DrawList& out) const {
        const Theme& theme = bricksTheme();
        TextBackend& backend = bricksTextBackend();
        const TextMetrics metrics = backend.metrics(theme.textStyle);
        const Rect box = bounds();
        const bool down = Disabled();
        const bool flat = Flat();
        const bool ring = focused() && !down && !flat;
        // The caret is not part of the ring: a Flat field has no surface or
        // focus ring, but it still has to show where typing goes.
        const bool caret = focused() && !down;
        const f32 ringWidth = ring ? theme.focusRingWidth : 0.0f;

        if (!flat) {
            const bool hot = hoveredNow(*this) && !ring && !down;
            const Color base = down ? blend(theme.surface, theme.pageBackground, 0.5f) : theme.surface;
            const Color surface = hot ? blend(base, theme.text, 0.06f) : base;

            if (ring) {
                out.round(box, theme.radius + ringWidth, theme.focusRing);
                out.round(box.inset(ringWidth), theme.radius, surface);
            } else {
                out.round(box, theme.radius, surface);
            }
        }

        const Rect inner = box.inset(ringWidth);
        const f32 ix = textInsetX();
        const f32 iy = textInsetY();
        const Rect textBox{inner.x + ix, inner.y + iy, inner.w - 2.0f * ix, inner.h - 2.0f * iy};

        if (isEmpty(textBox)) {
            return;
        }

        ensureLayout(textBox.w);
        if (caretScrollPending_) {
            ensureCaretVisible(textBox);
            caretScrollPending_ = false;
        }

        const cx::StringView value = Value();
        const size_t count = layout_.stored < layout_.count ? layout_.stored : layout_.count;
        const BlockLine* lines = static_cast<const BlockLine*>(lines_.data());
        const Color color = down ? theme.muted : theme.text;

        out.clip(textBox);

        if (value.empty()) {
            const cx::StringView hint = Hint();

            if (!hint.empty()) {
                out.text(Point{textBox.x, textBox.y + metrics.ascent}, hint, theme.muted);
            }

            if (caret) {
                out.rect(caretRectIn(textBox), theme.text);
            }

            out.unclip();
            return;
        }

        // Selection first, one translucent rectangle per overlapped line, so the
        // text painted below stays readable.
        if (hasSelection()) {
            const u32 begin = selectionBegin();
            const u32 end = selectionEnd();

            for (size_t i = 0; i < count; ++i) {
                const BlockLine& line = lines[i];

                if (line.begin >= end) {
                    break;
                }
                if (line.end < begin) {
                    continue;
                }

                const u32 from = begin > line.begin ? begin : line.begin;
                const u32 to = end < line.end ? end : line.end;
                const f32 x0 = value.suffix(value.length() - line.begin).prefix(from - line.begin).empty() ? 0.0f : backend.measure(value.suffix(value.length() - line.begin).prefix(from - line.begin), theme.textStyle);
                const f32 x1 = backend.measure(value.suffix(value.length() - line.begin).prefix(to - line.begin), theme.textStyle);
                const f32 width = x1 > x0 ? x1 - x0 : (x1 == x0 ? 4.0f : 0.0f);

                out.rect(Rect{textBox.x + x0, textBox.y + line.y - scrollY_, width, metrics.lineHeight}, theme.selection);
            }
        }

        for (size_t i = 0; i < count; ++i) {
            const BlockLine& line = lines[i];
            const f32 top = line.y - scrollY_;

            if (top + metrics.lineHeight < 0.0f) {
                continue;
            }
            if (top > textBox.h) {
                break;
            }
            if (line.end <= line.begin) {
                continue;
            }

            const cx::StringView span = value.suffix(value.length() - line.begin).prefix(line.end - line.begin);

            out.text(Point{textBox.x, textBox.y + top + metrics.ascent}, span, color);
        }

        if (caret) {
            out.rect(caretRectIn(textBox), theme.text);
        }

        out.unclip();
    }

    char const* TextArea::viewKind() const noexcept {
        return "text_area";
    }

    void TextArea::dumpProps(stl::Buffer& out) const {
        dumpTextProp(out, u8"value", Value());
        out.append(u8" ", 1);
        dumpTextProp(out, u8"hint", Hint());
    }

    void TextArea::a11yName(stl::Buffer& out) const {
        const cx::StringView hint = Hint();

        out.append(hint.data(), hint.length());
    }

    void TextArea::a11yValue(stl::Buffer& out) const {
        const cx::StringView value = Value();

        out.append(value.data(), value.length());
    }

    bool TextArea::a11ySetValue(stl::StringView text) {
        setValue(text);

        return true;
    }
}
