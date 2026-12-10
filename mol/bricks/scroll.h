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

        bool growsInFlex() const override;

        void paint(DrawList& out) const override;

    protected:
        Size measureContent(Constraints constraints) const override;
        void arrangeContent(Rect content) override;

        // A subclass that paints its own background (a transcript on the page
        // background, a tinted panel) still wants the standard indicator bars.
        void paintIndicators(DrawList& out) const;
    };
}
