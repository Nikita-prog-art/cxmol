#pragma once

#include <mol/paint/draw_list.h>
#include <mol/prop/prop.h>
#include <mol/view/view.h>

#include <mol/text/text.h>

#include <std/lib/buffer.h>

#include <std/sys/types.h>

namespace cx {
    // A static single-line text label.
    //
    // The label paints its text through bricksTextBackend() at the theme's text
    // size. `Muted` selects the theme's secondary text tone (a typed token, not
    // a per-instance color string), so a row can grey out a completed item
    // without a style map.
    //
    // Text wider than the label is clipped to its bounds: a long item text in a
    // row never paints over the buttons that follow it. A label is presentation
    // only — never focusable, never a wheel target.
    //
    // `Align` places the run inside the label box. The default Start follows the
    // paragraph direction: an RTL value paints at the right edge, an LTR (or
    // neutral) one at the left. End is the opposite edge and Center the middle.
    class Label: public View {
    public:
        Label() noexcept;
        ~Label() override;

        Label(const Label&) = delete;
        Label& operator=(const Label&) = delete;

        void propChanged() {
            invalidate();
        }

        CX_PROP_TEXT(Text)
        CX_PROP(bool, Muted)
        CX_PROP(TextAlign, Align)

        char const* viewKind() const noexcept override;
        void dumpProps(stl::Buffer& out) const override;
        void a11yName(stl::Buffer& out) const override;

        void paint(DrawList& out) const override;

    protected:
        Size measureContent(Constraints constraints) const override;
    };
}
