#include <mol/bricks/scroll.h>

#include <mol/bricks/theme.h>

namespace cx {
    Scroll::Scroll() noexcept {
        setClipsChildren(true);
    }

    Scroll::~Scroll() = default;

    bool Scroll::growsInFlex() const {
        return true;
    }

    Size Scroll::measureContent(Constraints constraints) const {
        Size inner = View::measureContent(constraints);

        if (ContentHeight() > 0.0f) {
            inner.h = ContentHeight();
        }

        return clampSize(inner, constraints);
    }

    void Scroll::arrangeContent(Rect content) {
        if (ContentHeight() > 0.0f) {
            setContentSize(Size{content.w, ContentHeight()});
        }

        View::arrangeContent(content);
    }

    namespace {
        // One axis of the indicator: length proportional to the visible share,
        // position proportional to the clamped offset. Returns early when that
        // axis does not scroll.
        void paintIndicator(DrawList& out, Rect view, f32 contentExtent, f32 viewExtent, f32 offset, bool vertical) {
            if (!(contentExtent > viewExtent) || !(viewExtent > 0.0f)) {
                return;
            }

            const Theme& theme = bricksTheme();
            f32 length = viewExtent * (viewExtent / contentExtent);

            if (length < theme.indicatorMinLength) {
                length = theme.indicatorMinLength;
            }
            if (length > viewExtent) {
                length = viewExtent;
            }

            const f32 maxScroll = contentExtent - viewExtent;
            f32 t = maxScroll > 0.0f ? offset / maxScroll : 0.0f;

            if (!(t > 0.0f)) {
                t = 0.0f;
            } else if (t > 1.0f) {
                t = 1.0f;
            }

            const f32 radius = theme.indicatorWidth * 0.5f;

            if (vertical) {
                out.round(Rect{view.right() - theme.indicatorWidth, view.y + (viewExtent - length) * t, theme.indicatorWidth, length}, radius, theme.accent);
            } else {
                out.round(Rect{view.x + (viewExtent - length) * t, view.bottom() - theme.indicatorWidth, length, theme.indicatorWidth}, radius, theme.accent);
            }
        }
    }

    void Scroll::paintIndicators(DrawList& out) const {
        const Rect view = contentBounds();
        const Size content = contentSize();
        const Point offset = scrollOffset();

        paintIndicator(out, view, content.h, view.h, offset.y, true);
        paintIndicator(out, view, content.w, view.w, offset.x, false);
    }

    void Scroll::paint(DrawList& out) const {
        out.rect(bounds(), bricksTheme().surface);

        // A disabled container cannot be scrolled, so it does not advertise a
        // scrollbar; the surface still paints and the children keep their place.
        if (!Disabled()) {
            paintIndicators(out);
        }
    }

    char const* Scroll::viewKind() const noexcept {
        return "scroll";
    }
}
