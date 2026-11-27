#pragma once

#include <mol/paint/draw_list.h>
#include <mol/prop/prop.h>
#include <mol/view/view.h>

#include <mol/text/text.h>

#include <std/lib/buffer.h>

#include <std/sys/types.h>

namespace cx {
    // A focusable rounded button with a label.
    //
    // Input: a left mouse-button press bubbles to the button only when the hit
    // test landed on it (or on a descendant), so the button never needs to
    // re-check the point against `bounds()` — that check would be wrong inside
    // a scrolled ancestor, where bounds() is in the parent's coordinate space.
    // Space and Enter activate the focused button. A disabled button ignores
    // every input path but keeps its place (and its focus ring) in the tree.
    //
    // Every activation calls `invokeClick()` exactly once and invalidates once;
    // the invalidate merges with whatever the action itself invalidates, so one
    // press is still one frame.
    //
    // `Align` places the label inside the button's inner box; the default is
    // Center (the M1 look). Start/End follow the label's paragraph direction,
    // so an RTL label with Start sits at the right edge of a stretched button.
    class Button: public View {
    public:
        Button() noexcept;
        ~Button() override;

        Button(const Button&) = delete;
        Button& operator=(const Button&) = delete;

        void propChanged() {
            invalidate();
        }

        CX_PROP_TEXT(Label)
        CX_PROP(bool, Disabled)
        CX_PROP(TextAlign, Align)
        CX_PROP_ACTION(Click)

        char const* viewKind() const noexcept override;
        void dumpProps(stl::Buffer& out) const override;
        void a11yName(stl::Buffer& out) const override;
        bool a11yEnabled() const noexcept override;

        Cursor cursor() const override;
        bool onEvent(Event const& event) override;
        bool onKeyDown(Event const& event) override;
        void paint(DrawList& out) const override;

    protected:
        Size measureContent(Constraints constraints) const override;

    private:
        bool hoveredNow() const noexcept;
        void activate();
    };
}
