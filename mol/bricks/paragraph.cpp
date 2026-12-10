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
