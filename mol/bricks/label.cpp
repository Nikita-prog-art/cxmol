#include <mol/bricks/label.h>

#include <mol/bricks/theme.h>
#include <mol/text/text.h>

namespace cx {
    Label::Label() noexcept {
        setCanFocus(false);
    }

    Label::~Label() = default;

    Size Label::measureContent(Constraints constraints) const {
        const Theme& theme = bricksTheme();
        const TextMetrics metrics = bricksTextBackend().metrics(theme.textStyle);
        const f32 width = bricksTextBackend().measure(Text(), theme.textStyle);

        return clampSize(Size{width, metrics.lineHeight}, constraints);
    }

    void Label::paint(DrawList& out) const {
        const StringView value = Text();

        if (value.empty()) {
            return;
        }

        const Theme& theme = bricksTheme();
        const TextMetrics metrics = bricksTextBackend().metrics(theme.textStyle);
        const Rect box = bounds();

        // Vertically centred on the line box, like a button's label; the
        // baseline is the first line's ascent below the line box top.
        const f32 lineTop = box.y + (box.h > metrics.lineHeight ? (box.h - metrics.lineHeight) * 0.5f : 0.0f);

        // Start/End follow the paragraph direction; an RTL value therefore
        // starts at the right edge with the default Align.
        const f32 valueWidth = bricksTextBackend().measure(value, theme.textStyle);
        const f32 originX = box.x + textAlignOffset(Align(), textDirection(value), box.w, valueWidth);

        // Clip to the label box so an overlong value cannot paint over a
        // sibling (the todo row puts its buttons to the right of the text).
        out.clip(box);
        out.text(Point{originX, lineTop + metrics.ascent}, value, Muted() ? theme.muted : theme.text);
        out.unclip();
    }

    char const* Label::viewKind() const noexcept {
        return "label";
    }

    void Label::dumpProps(stl::Buffer& out) const {
        dumpTextProp(out, u8"text", Text());
    }

    void Label::a11yName(stl::Buffer& out) const {
        stl::StringView text = Text();
        out.append(text.data(), text.length());
    }
}
