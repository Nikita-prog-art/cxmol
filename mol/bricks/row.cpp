#include <mol/bricks/row.h>

#include <mol/bricks/theme.h>

namespace cx {
    namespace {
        FlexStyle rowStyle(f32 gap) noexcept {
            FlexStyle style;
            style.axis = FlexAxis::Row;
            style.gap = gap;
            style.align = FlexAlign::Stretch;
            style.justify = FlexJustify::Start;
            style.grow = 0.0f;
            style.shrink = 0.0f;
            style.basis = autoBasis;

            return style;
        }
    }

    Row::Row() noexcept = default;

    Row::~Row() = default;

    void Row::contextAttached() {
        if (!gapExplicit_) {
            setGap(theme().gap);
        }
    }

    Size Row::measureContent(Constraints constraints) const {
        return flex_.measure(*this, constraints, rowStyle(Gap()));
    }

    void Row::arrangeContent(Rect content) {
        flex_.arrange(*this, content, Size{content.w, content.h}, rowStyle(Gap()));
    }

    char const* Row::viewKind() const noexcept {
        return "row";
    }
}
