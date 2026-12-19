#include <mol/bricks/page.h>

#include <mol/bricks/theme.h>
#include <mol/layout/layout.h>
#include <mol/text/text.h>

namespace cx {
    Page::Page() noexcept {
        setAlign(TextAlign::Start);
    }

    Page::~Page() = default;

    void Page::contextAttached() {
        if (!paddingExplicit_) {
            View::setPadding(theme().padding);
        }
        if (!gapExplicit_) {
            setGap(theme().gap);
        }
    }

    f32 Page::titleHeight() const {
        if (Title().empty()) {
            return 0.0f;
        }

        return textBackend().metrics(theme().textStyle).lineHeight;
    }

    namespace {
        // The page is one flex column: content-sized children that do not
        // shrink (a page never squeezes a button to fit) and a stretched cross
        // axis. The growing child is marked per item by FlexScratch.
        FlexStyle pageStyle(f32 gap) noexcept {
            FlexStyle style;
            style.axis = FlexAxis::Column;
            style.gap = gap;
            style.align = FlexAlign::Stretch;
            style.justify = FlexJustify::Start;
            style.grow = 0.0f;
            style.shrink = 0.0f;
            style.basis = autoBasis;

            return style;
        }
    }

    Size Page::measureContent(Constraints constraints) const {
        const f32 title = titleHeight();
        const f32 reserved = title > 0.0f ? title + Gap() : 0.0f;
        const Size children = flex_.measure(*this, Constraints{constraints.maxWidth, shrinkExtent(constraints.maxHeight, reserved)}, pageStyle(Gap()));
        f32 width = children.w;

        if (title > 0.0f) {
            const f32 titleWidth = textBackend().measure(Title(), theme().textStyle);

            if (titleWidth > width) {
                width = titleWidth;
            }
        }

        return clampSize(Size{width, reserved + children.h}, constraints);
    }

    void Page::arrangeContent(Rect content) {
        const f32 title = titleHeight();

        if (title > 0.0f) {
            const f32 reserved = title + Gap();

            content.y += reserved;
            content.h -= reserved;

            if (!(content.h > 0.0f)) {
                content.h = 0.0f;
            }
        }

        flex_.arrange(*this, content, Size{content.w, content.h}, pageStyle(Gap()));
    }

    void Page::paint(DrawList& out) const {
        const Theme& theme = this->theme();

        out.rect(bounds(), theme.pageBackground);

        if (Title().empty()) {
            return;
        }

        const TextMetrics metrics = textBackend().metrics(theme.textStyle);
        const Rect box = contentBounds();
        const StringView title = Title();
        const f32 titleWidth = textBackend().measure(title, theme.textStyle);
        const f32 originX = box.x + textAlignOffset(Align(), textDirection(title), box.w, titleWidth);

        out.text(Point{originX, box.y + metrics.ascent}, title, theme.text);
    }

    char const* Page::viewKind() const noexcept {
        return "page";
    }

    void Page::dumpProps(stl::Buffer& out) const {
        dumpTextProp(out, u8"title", Title());
    }

    void Page::a11yName(stl::Buffer& out) const {
        stl::StringView text = Title();
        out.append(text.data(), text.length());
    }
}
