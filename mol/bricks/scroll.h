#pragma once

#include <mol/paint/draw_list.h>
#include <mol/prop/prop.h>
#include <mol/view/view.h>

#include <std/lib/buffer.h>

#include <std/sys/types.h>

namespace cx {
    // A clipping scroll container.
    //
    // `clipsChildren()` is on, so children are clipped to the bounds and the
    // display list carries a matching clip/unclip pair. The wheel is handled by
    // ViewRoot: it routes a notch to the nearest scrollable ancestor and clamps
    // the offset to the content, so this class only has to report a content size:
    //
    //   * ContentHeight > 0 sets it explicitly (the optional property);
    //   * otherwise View's computed content size (how far arranged children
    //     reach) is used, so a plain container of arranged children scrolls with
    //     no extra wiring.
    //
    // A scroll container grows in a flex container: its viewport, not its
    // content, has the size its parent gives it.
    //
    // `Disabled` is the View-level state source (see view.h) and this brick (and
    // its List subclass) gives it meaning: View::scrollable() is false while
    // disabled, so ViewRoot::handleWheel() passes the notch to an enabled
    // scrollable ancestor instead of consuming it, and no scroll indicator is
    // painted. The content, the offset and the place in the tree stay as they
    // are, and the a11y snapshot reports enabled=false.
    class Scroll: public View {
    public:
        Scroll() noexcept;
        ~Scroll() override;

        Scroll(const Scroll&) = delete;
        Scroll& operator=(const Scroll&) = delete;

        void propChanged() {
            invalidate();
        }

        // Optional explicit content height; 0 (the default) means "computed from
        // the children".
        CX_PROP(f32, ContentHeight)

        char const* viewKind() const noexcept override;

        // Wheel input on this container: scrolling up by even a sub-notch
        // (a touchpad's high-resolution wheel) disarms the sticky pin at once,
        // so the next arrange does not read it as "still at the bottom" and
        // snap it back. Mouse notches behave the same way.
        bool onWheel(Event const& event) override;

        bool growsInFlex() const override;

        void paint(DrawList& out) const override;

        // ---- sticky bottom -------------------------------------------------
        //
        // When enabled, arrangeContent keeps the offset pinned to the bottom of
        // the content as it grows (a streaming transcript, a log), unless the
        // reader scrolled away from the bottom: a prior offset further than 12
        // px above the previous bottom disarms the pin, and scrolling back
        // within 2 px of the bottom re-arms it. Arranging itself never changes
        // a disarmed offset. setStickToBottom(true) and scrollToBottom() request
        // a snap to the new bottom on the next arrange, so a caller can switch
        // transcripts before the new content has been measured.
        void setStickToBottom(bool stick) noexcept;
        bool stickToBottom() const noexcept;
        void scrollToBottom();

        // Keeps the current offset for the next arrange even while the sticky
        // pin is armed: a local expansion inside the content (a collapsible
        // block opened by the reader) must not pull the viewport to the new
        // bottom. The offset is still clamped when content shrinks. The pin
        // state itself is left alone, so a later arrange re-evaluates it.
        void holdScrollOnNextArrange() noexcept;

    protected:
        Size measureContent(Constraints constraints) const override;
        void arrangeContent(Rect content) override;

        // Where a subclass places its children: the default arranges every child
        // at `content`. Override this rather than arrangeContent to keep the
        // sticky-bottom behaviour around a custom layout; set the content size
        // (or ContentHeight) inside it.
        virtual void arrangeChildren(Rect content);

        // A subclass that paints its own background (a transcript on the page
        // background, a tinted panel) still wants the standard indicator bars.
        void paintIndicators(DrawList& out) const;

    private:
        bool stickyEnabled_ = false;
        bool stickToBottom_ = false;
        bool snapPending_ = false;
        bool holdNextArrange_ = false;
    };
}
