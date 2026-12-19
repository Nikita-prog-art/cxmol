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

    void Scroll::arrangeChildren(Rect content) {
        View::arrangeContent(content);
    }

    bool Scroll::onWheel(Event const& event) {
        if (!scrollable()) {
            return false;
        }

        const f32 dx = event.wheel.x * wheelScrollStep;
        const f32 dy = -event.wheel.y * wheelScrollStep;

        if (dy < 0.0f && stickyEnabled_ && stickToBottom_) {
            // The reader is scrolling away from the bottom. Disarm here, not in
            // the next arrange: a touchpad delivers dozens of small deltas and
            // the 12 px "still at the bottom" window would snap every step back.
            stickToBottom_ = false;
        }

        scrollBy(dx, dy);
        return true;
    }

    void Scroll::setStickToBottom(bool stick) noexcept {
        stickyEnabled_ = stick;
        stickToBottom_ = stick;
        if (stick) {
            snapPending_ = true;
        }
    }

    bool Scroll::stickToBottom() const noexcept {
        return stickToBottom_;
    }

    void Scroll::scrollToBottom() {
        stickyEnabled_ = true;
        stickToBottom_ = true;
        snapPending_ = true;

        const Point limit = maxScroll();

        if (scrollOffset().y < limit.y) {
            scrollBy(0.0f, limit.y - scrollOffset().y);
        }
    }

    void Scroll::holdScrollOnNextArrange() noexcept {
        holdNextArrange_ = true;
    }

    void Scroll::arrangeContent(Rect content) {
        // The previous bottom must be read before arranging children changes the
        // content size: comparing against the new extent would read every
        // streaming update as "the reader scrolled away".
        const Point previousLimit = maxScroll();

        arrangeChildren(content);

        if (ContentHeight() > 0.0f) {
            setContentSize(Size{content.w, ContentHeight()});
        }

        const bool hold = holdNextArrange_;
        holdNextArrange_ = false;

        if (!stickyEnabled_ || hold) {
            return;
        }

        const Point limit = maxScroll();

        if (snapPending_) {
            snapPending_ = false;
            stickToBottom_ = true;

            if (scrollOffset().y < limit.y) {
                scrollBy(0.0f, limit.y - scrollOffset().y);
            }

            return;
        }

        const bool atBottom = limit.y - scrollOffset().y < 2.0f;

        if (stickToBottom_) {
            if (previousLimit.y - scrollOffset().y > 12.0f) {
                stickToBottom_ = false;
            } else if (atBottom) {
                stickToBottom_ = true;
            }
        } else if (atBottom) {
            // The reader scrolled back to the bottom: re-arm the pin.
            stickToBottom_ = true;
        }

        if (stickToBottom_ && scrollOffset().y < limit.y) {
            scrollBy(0.0f, limit.y - scrollOffset().y);
        }
    }

    namespace {
        // One axis of the indicator: length proportional to the visible share,
        // position proportional to the clamped offset. Returns early when that
        // axis does not scroll.
        void paintIndicator(DrawList& out, const Theme& theme, Rect view, f32 contentExtent, f32 viewExtent, f32 offset, bool vertical) {
            if (!(contentExtent > viewExtent) || !(viewExtent > 0.0f)) {
                return;
            }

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

        const Theme& current = theme();

        paintIndicator(out, current, view, content.h, view.h, offset.y, true);
        paintIndicator(out, current, view, content.w, view.w, offset.x, false);
    }

    void Scroll::paint(DrawList& out) const {
        out.rect(bounds(), theme().surface);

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
