#include <mol/bricks/button.h>

#include <mol/bricks/theme.h>
#include <mol/text/text.h>

namespace cx {
    Button::Button() noexcept {
        setCanFocus(true);
        setCursor(Cursor::Hand);
        setAlign(TextAlign::Center);
    }

    Button::~Button() = default;

    Cursor Button::cursor() const {
        return Cursor::Hand;
    }

    bool Button::hoveredNow() const noexcept {
        const ViewRoot* owner = root();

        // The hovered node is the deepest hit view; a button paints its hover
        // tone when it is the hovered node itself.
        return owner != nullptr && owner->hovered() == this;
    }

    void Button::activate() {
        invokeClick();
        invalidate();
    }

    bool Button::onEvent(Event const& event) {
        if (Disabled()) {
            return false;
        }

        if (event.type != EventType::MouseDown || event.button != MouseButton::Left) {
            return false;
        }

        // ViewRoot::bubble() only delivers the press to the hit view and its
        // ancestors, so being called means the press is inside this button.
        activate();

        return true;
    }

    bool Button::onKeyDown(Event const& event) {
        if (Disabled() || !focused()) {
            return false;
        }

        if (event.key != Key::Space && event.key != Key::Enter) {
            return false;
        }

        activate();

        return true;
    }

    Size Button::measureContent(Constraints constraints) const {
        const Theme& theme = bricksTheme();
        const TextMetrics metrics = bricksTextBackend().metrics(theme.textStyle);
        const f32 label = bricksTextBackend().measure(Label(), theme.textStyle);

        return clampSize(Size{label + 2.0f * theme.insetX, metrics.lineHeight + 2.0f * theme.insetY}, constraints);
    }

    void Button::paint(DrawList& out) const {
        const Theme& theme = bricksTheme();
        const TextMetrics metrics = bricksTextBackend().metrics(theme.textStyle);
        const Rect box = bounds();
        const bool down = Disabled();
        const bool hot = !down && hoveredNow();
        const bool ring = focused() && !down;
        const f32 ringWidth = ring ? theme.focusRingWidth : 0.0f;

        Color surface = down ? blend(theme.surface, theme.pageBackground, 0.5f) : theme.accent;

        if (hot) {
            surface = blend(surface, theme.text, 0.15f);
        }

        if (ring) {
            out.round(box, theme.radius + ringWidth, theme.focusRing);
            out.round(box.inset(ringWidth), theme.radius, surface);
        } else {
            out.round(box, theme.radius, surface);
        }

        const Color labelColor = down ? theme.muted : theme.text;
        const StringView value = Label();
        const f32 labelWidth = bricksTextBackend().measure(value, theme.textStyle);
        const Rect inner = box.inset(ringWidth);
        const f32 originX = inner.x + textAlignOffset(Align(), textDirection(value), inner.w, labelWidth);
        const Point origin{originX, inner.y + (inner.h - metrics.lineHeight) * 0.5f + metrics.ascent};

        out.text(origin, value, labelColor);
    }

    char const* Button::viewKind() const noexcept {
        return "button";
    }

    void Button::dumpProps(stl::Buffer& out) const {
        dumpTextProp(out, u8"label", Label());
    }

    void Button::a11yName(stl::Buffer& out) const {
        stl::StringView text = Label();
        out.append(text.data(), text.length());
    }

    bool Button::a11yEnabled() const noexcept {
        return !Disabled();
    }
}
