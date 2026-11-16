#include <mol/bricks/flex_box.h>

#include <std/dbg/insist.h>

namespace cx {
    Size FlexScratch::measure(View const& parent, Constraints constraints, FlexStyle const& container) const {
        const u32 count = static_cast<u32>(parent.childCount());
        ensure(count);

        for (u32 i = 0; i < count; ++i) {
            View* child = parent.child(i);
            FlexItem& item = items_.mut(i);
            item.style = childStyle(container, *child);
            item.content = child->measure(constraints);
        }

        return flexMeasure(items_.mutData(), count, constraints);
    }

    void FlexScratch::arrange(View const& parent, Rect content, Size container, FlexStyle const& containerStyle) const {
        const u32 count = static_cast<u32>(parent.childCount());
        ensure(count);

        // The children are measured again on purpose: flexArrange needs their
        // content cross size, and the caller may arrange without measuring first.
        for (u32 i = 0; i < count; ++i) {
            View* child = parent.child(i);
            FlexItem& item = items_.mut(i);
            item.style = childStyle(containerStyle, *child);
            item.content = child->measure(Constraints{container.w, container.h});
        }

        flexArrange(items_.mutData(), count, content, container);

        for (u32 i = 0; i < count; ++i) {
            const FlexItem& item = items_[i];
            parent.child(i)->arrange(Rect{item.offset.x, item.offset.y, item.size.w, item.size.h});
        }
    }

    u32 FlexScratch::count() const noexcept {
        return static_cast<u32>(items_.length());
    }

    FlexStyle FlexScratch::childStyle(FlexStyle const& container, View const& child) noexcept {
        FlexStyle style = container;

        if (child.growsInFlex()) {
            // A growing child is sized by the free space, never by its content:
            // a virtualized list's measured content is the whole list.
            style.grow = 1.0f;
            style.basis = 0.0f;
            style.shrink = 0.0f;
        }

        return style;
    }

    void FlexScratch::ensure(u32 count) const {
        if (items_.capacity() < count) {
            items_.grow(count);
        }

        items_.clear();

        for (u32 i = 0; i < count; ++i) {
            items_.pushBack(FlexItem{});
        }
    }
}
