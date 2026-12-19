#include <mol/bricks/paragraph.h>

#include <mol/bricks/theme.h>

namespace cx {
    Paragraph::Paragraph() noexcept {
        setCanFocus(false);
    }

    Paragraph::~Paragraph() = default;

    void Paragraph::ensureLayout(f32 wrapWidth) const {
        const stl::StringView text = Text();

        if (layoutValid_ && laidWidth_ == wrapWidth && laidLength_ == text.length()) {
            return;
        }

        // A width-only relayout preserves the logical byte selection: the
        // selectable runs are rebuilt for the new wrapping, and offsets still
        // point at the same text. Text edits invalidate the selection in
        // propChanged(), so the selection is only dropped there.
        TextBackend& backend = bricksTextBackend();
        const TextStyle style = bricksTheme().textStyle;

        // Two passes: the first counts the lines, the second writes them. The
        // buffer keeps its capacity between layouts, so a settled paragraph
        // allocates nothing and a growing one allocates only when it outgrows
        // the last layout.
        const BlockLayout probe = layoutBlock(backend, text, style, wrapWidth, nullptr, 0);
        const size_t bytes = probe.count * sizeof(BlockLine);

        if (lines_.capacity() < bytes) {
            lines_ = stl::Buffer(bytes);
        }

        layout_ = layoutBlock(backend, text, style, wrapWidth, static_cast<BlockLine*>(lines_.mutData()), probe.count);

        laidWidth_ = wrapWidth;
        laidLength_ = text.length();
        layoutValid_ = true;

        // Build the selectable runs from the laid-out lines: one run per visual
        // line, with soft wraps separated by a space and explicit breaks by a
        // newline, so copying a wrapped message keeps its logical text.
        runs_.clear();

        const TextMetrics metrics = backend.metrics(style);
        const size_t count = layout_.stored < layout_.count ? layout_.stored : layout_.count;

        const BlockLine* lineData = static_cast<const BlockLine*>(lines_.data());

        for (size_t i = 0; i < count; ++i) {
            const BlockLine& line = lineData[i];
            const stl::StringView span =
                text.suffix(text.length() - line.begin).prefix(line.end - line.begin);

            SelectionRun run;

            run.text = span;
            run.x = textAlignOffset(Align(), textDirection(span), laidWidth_, line.width);
            run.baseline = line.y + metrics.ascent;
            run.width = line.width;
            run.ascent = metrics.ascent;
            run.descent = metrics.descent;
            run.style = style;

            if (i + 1 < count) {
                if (line.end < text.length() && text[line.end] == u8'\n') {
                    run.breakAfter = SelectionBreak::Newline;
                } else if (lineData[i + 1].begin > line.end) {
                    // Wrapping skipped whitespace between words; a forced split
                    // inside a long word has no skipped byte and stays joined.
                    run.breakAfter = SelectionBreak::Space;
                }
            }

            runs_.pushBack(run);
        }
    }

    Size Paragraph::measureContent(Constraints constraints) const {
        const f32 wrapWidth = constraints.unboundedWidth() ? unboundedSize : constraints.maxWidth;

        ensureLayout(wrapWidth);

        const f32 width = layout_.width > wrapWidth ? wrapWidth : layout_.width;

        return clampSize(Size{width, layout_.height}, constraints);
    }

    f32 Paragraph::heightAt(f32 width) const {
        ensureLayout(width);

        return layout_.height;
    }

    f32 Paragraph::arrangedWidth() const {
        const f32 width = bounds().w - 2.0f * padding();

        return width > 1.0f ? width : laidWidth_;
    }

    u32 Paragraph::selectableLength() const {
        ensureLayout(arrangedWidth());

        return selectionTextLength(runs_.data(), runs_.length());
    }

    u32 Paragraph::textOffsetAt(Point windowPoint) const {
        ensureLayout(arrangedWidth());

        const Rect box = windowBounds();
        const Point local{windowPoint.x - (box.x + padding()), windowPoint.y - (box.y + padding())};

        return selectionHit(bricksTextBackend(), runs_.data(), runs_.length(), local);
    }

    void Paragraph::wordRangeAt(Point windowPoint, u32& start, u32& end) const {
        ensureLayout(arrangedWidth());

        const Rect box = windowBounds();
        const Point local{windowPoint.x - (box.x + padding()), windowPoint.y - (box.y + padding())};

        selectionWordAt(bricksTextBackend(), runs_.data(), runs_.length(), local, start, end);
    }

    void Paragraph::paragraphRangeAt(Point windowPoint, u32& start, u32& end) const {
        ensureLayout(arrangedWidth());

        const Rect box = windowBounds();
        const Point local{windowPoint.x - (box.x + padding()), windowPoint.y - (box.y + padding())};

        selectionParagraphAt(runs_.data(), runs_.length(), local, start, end);
    }

    bool Paragraph::hasSelection() const noexcept { return hasSelection_; }

    u32 Paragraph::selectionStart() const noexcept { return selectionStart_; }

    u32 Paragraph::selectionEnd() const noexcept { return selectionEnd_; }

    void Paragraph::setSelection(u32 start, u32 end) {
        ensureLayout(arrangedWidth());

        const u32 length = selectionTextLength(runs_.data(), runs_.length());

        if (start > length) {
            start = length;
        }
        if (end > length) {
            end = length;
        }
        if (start > end) {
            const u32 swap = start;
            start = end;
            end = swap;
        }

        const bool selected = start != end;

        if (selected == hasSelection_ && selectionStart_ == start && selectionEnd_ == end) {
            return;
        }

        hasSelection_ = selected;
        selectionStart_ = start;
        selectionEnd_ = end;
        invalidate();
    }

    void Paragraph::clearSelection() {
        if (!hasSelection_ && selectionStart_ == 0 && selectionEnd_ == 0) {
            return;
        }

        hasSelection_ = false;
        selectionStart_ = 0;
        selectionEnd_ = 0;
        invalidate();
    }

    void Paragraph::appendSelectedText(stl::Buffer& out) const {
        if (!hasSelection_) {
            return;
        }

        ensureLayout(arrangedWidth());
        selectionAppend(runs_.data(), runs_.length(), selectionStart_, selectionEnd_, out);
    }

    void Paragraph::paint(DrawList& out) const {
        const stl::StringView text = Text();

        if (text.empty()) {
            return;
        }

        const Theme& theme = bricksTheme();
        TextBackend& backend = bricksTextBackend();
        const TextMetrics metrics = backend.metrics(theme.textStyle);
        const Rect box = contentBounds();

        if (isEmpty(box)) {
            return;
        }

        ensureLayout(box.w);

        const size_t count = layout_.stored < layout_.count ? layout_.stored : layout_.count;
        const BlockLine* lines = static_cast<const BlockLine*>(lines_.data());
        const Color color = Muted() ? theme.muted : theme.text;

        out.clip(box);

        if (hasSelection_) {
            selectionPaint(out, backend, runs_.data(), runs_.length(), selectionStart_, selectionEnd_, Point{box.x, box.y}, theme.selection);
        }

        for (size_t i = 0; i < count; ++i) {
            const BlockLine& line = lines[i];

            if (line.end <= line.begin) {
                continue;
            }

            const stl::StringView span = text.suffix(text.length() - line.begin).prefix(line.end - line.begin);
            const f32 x = box.x + textAlignOffset(Align(), textDirection(span), box.w, line.width);
            const f32 baseline = box.y + line.y + metrics.ascent;

            out.text(Point{x, baseline}, span, color);
        }

        out.unclip();
    }

    char const* Paragraph::viewKind() const noexcept {
        return "paragraph";
    }

    void Paragraph::dumpProps(stl::Buffer& out) const {
        dumpTextProp(out, u8"text", Text());
    }

    void Paragraph::a11yName(stl::Buffer& out) const {
        const stl::StringView text = Text();

        out.append(text.data(), text.length());
    }
}
