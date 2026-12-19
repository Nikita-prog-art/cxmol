#pragma once

#include <mol/bricks/flex_box.h>
#include <mol/paint/draw_list.h>
#include <mol/prop/prop.h>
#include <mol/view/view.h>

#include <mol/text/text.h>

#include <std/lib/buffer.h>

#include <std/str/view.h>
#include <std/sys/types.h>

namespace cx {
    // The page brick: the vertical root of a screen.
    //
    // Layout is one flex column through mol/layout: children are content-sized
    // on the main axis (grow = 0, shrink = 0) and stretched across it; the one
    // child whose growsInFlex() is true (a List or a Scroll) takes the
    // remaining height. The title, when non-empty, reserves one line plus the
    // page gap above the children.
    //
    // The page paints its background and the title through its view context;
    // it never owns text state of its own beyond the property bytes. `Align`
    // places the title inside the content box and follows the title's paragraph
    // direction for Start/End, like every other brick.
    class Page: public View {
    public:
        Page() noexcept;
        ~Page() override;

        Page(const Page&) = delete;
        Page& operator=(const Page&) = delete;

        // The prop.h hook: View has no propChanged() of its own, so every brick
        // that uses CX_PROP* defines it and forwards to invalidate().
        void propChanged() {
            invalidate();
        }

        CX_PROP_TEXT(Title)
        CX_PROP(TextAlign, Align)

        // Padding is already owned by View (padding()/setPadding(f32), applied
        // by the base measure/arrange). The documented CX_PROP(f32, Padding)
        // cannot be used verbatim because it would redeclare setPadding(); the
        // property forwards to the base storage instead, so there is exactly one
        // padding value and the tree's `padding 8` calls the inherited setter.
        void setPadding(f32 value) {
            paddingExplicit_ = true;
            View::setPadding(value);
        }

        f32 Padding() const noexcept {
            return padding();
        }

        void setGap(f32 value) {
            gapExplicit_ = true;
            if (gap_ == value) {
                return;
            }
            gap_ = value;
            propChanged();
        }

        f32 Gap() const noexcept {
            return gap_;
        }

        char const* viewKind() const noexcept override;
        void dumpProps(stl::Buffer& out) const override;
        void a11yName(stl::Buffer& out) const override;

        void paint(DrawList& out) const override;

    protected:
        Size measureContent(Constraints constraints) const override;
        void arrangeContent(Rect content) override;
        void contextAttached() override;

    private:
        // One text line when the title is non-empty, 0 otherwise.
        f32 titleHeight() const;

        f32 gap_ = 0.0f;
        bool paddingExplicit_ = false;
        bool gapExplicit_ = false;
        FlexScratch flex_;
    };
}
