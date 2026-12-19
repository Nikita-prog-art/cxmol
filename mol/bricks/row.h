#pragma once

#include <mol/bricks/flex_box.h>
#include <mol/paint/draw_list.h>
#include <mol/prop/prop.h>
#include <mol/view/view.h>

#include <std/lib/buffer.h>

#include <std/sys/types.h>

namespace cx {
    // A horizontal flex container.
    //
    // Children keep their measured width (grow = 0, shrink = 0) unless they
    // report growsInFlex(), in which case they share the leftover width; the
    // cross axis is stretched, so every child fills the tallest content line.
    // A Row paints nothing itself: its parent's surface shows through.
    class Row: public View {
    public:
        Row() noexcept;
        ~Row() override;

        Row(const Row&) = delete;
        Row& operator=(const Row&) = delete;

        void propChanged() {
            invalidate();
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

    protected:
        Size measureContent(Constraints constraints) const override;
        void arrangeContent(Rect content) override;
        void contextAttached() override;

    private:
        f32 gap_ = 0.0f;
        bool gapExplicit_ = false;
        FlexScratch flex_;
    };
}
