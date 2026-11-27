#include <mol/bricks/list.h>

#include <mol/bricks/flex_box.h>
#include <mol/bricks/theme.h>
#include <mol/text/text.h>

#include <std/dbg/insist.h>

namespace cx {
    ListRow::ListRow() noexcept = default;

    ListRow::~ListRow() = default;

    u32 ListRow::rowIndex() const noexcept {
        return rowIndex_;
    }

    Rect ListRow::slot() const noexcept {
        return slot_;
    }

    bool ListRow::placed() const noexcept {
        return placed_;
    }

    void ListRow::place(Rect slot, u32 index) {
        const bool sameSlot = placed_ && slot_.x == slot.x && slot_.y == slot.y && slot_.w == slot.w && slot_.h == slot.h;

        if (sameSlot && rowIndex_ == index) {
            return;
        }

        slot_ = slot;
        rowIndex_ = index;
        placed_ = true;

        arrange(slot);
    }

    List::List() noexcept
        : Scroll()
        , rows_() {
        setRowHeight(effectiveRowHeight());
    }

    List::~List() = default;

    void List::setRowFactory(RowFactory factory, void* ctx) noexcept {
        factory_ = factory;
        factoryCtx_ = ctx;

        // The next arrange creates the pool through the new factory.
        invalidate();
    }

    List::RowFactory List::rowFactory() const noexcept {
        return factory_;
    }

    void* List::rowFactoryCtx() const noexcept {
        return factoryCtx_;
    }

    u32 List::rowCount() const {
        Mem<u32>* mem = RowsMem();

        return mem ? mem->get() : 0u;
    }

    f32 List::effectiveRowHeight() const {
        if (RowHeight() > 0.0f) {
            return RowHeight();
        }

        return bricksTextBackend().metrics(bricksTheme().textStyle).lineHeight;
    }

    u32 List::createdRows() const noexcept {
        return static_cast<u32>(rows_.length());
    }

    u32 List::visibleRows() const noexcept {
        return visible_;
    }

    Size List::measureContent(Constraints constraints) const {
        // A list has no intrinsic width: its parent stretches it across the
        // cross axis. Its height is the full virtual content, clamped.
        const f32 height = static_cast<f32>(rowCount()) * effectiveRowHeight();

        return clampSize(Size{0.0f, height}, constraints);
    }

    u32 List::poolCapacity(f32 viewportHeight) const {
        const f32 rowHeight = rowHeight_ > 0.0f ? rowHeight_ : effectiveRowHeight();

        if (!(rowHeight > 0.0f)) {
            return 0;
        }

        // One extra slot over the rows that fit: at a fractional scroll phase
        // one more row sticks into the viewport. `ceilCount(...) + 1` is at most
        // the contract's `visible + 2` and is exactly what the window can show.
        u32 capacity = ceilCount(viewportHeight, rowHeight) + 1;

        if (capacity > rowCount_) {
            capacity = rowCount_;
        }

        return capacity;
    }

    void List::ensurePool(u32 capacity) {
        ViewRoot* owner = root();

        if (!owner || !factory_ || capacity <= rows_.length()) {
            return;
        }

        if (rows_.capacity() < capacity) {
            rows_.grow(capacity);
        }

        while (rows_.length() < capacity) {
            ListRow* row = factory_(factoryCtx_, *owner);

            STD_INSIST(row != nullptr);
            STD_INSIST(row->parent() == nullptr);

            addChild(row);
            rows_.pushBack(row);
        }
    }

    void List::arrangeContent(Rect content) {
        content_ = content;
        rowHeight_ = effectiveRowHeight();
        rowCount_ = rowCount();

        setContentSize(Size{content.w, static_cast<f32>(rowCount_) * rowHeight_});
        ensurePool(poolCapacity(content.h));
        syncRows();
    }

    void List::syncRows() {
        const f32 rowHeight = rowHeight_;
        const u32 total = rowCount_;
        const u32 pool = static_cast<u32>(rows_.length());
        u32 first = 0;
        u32 needed = 0;

        if (rowHeight > 0.0f && total > 0 && content_.h > 0.0f) {
            const f32 scrollY = scrollOffset().y;
            u32 whole = static_cast<u32>(scrollY / rowHeight);

            if (whole >= total) {
                whole = total - 1;
            }

            first = whole;

            // The first visible row is partially scrolled out by `phase`, so the
            // window spans viewport + phase of content.
            const f32 phase = scrollY - static_cast<f32>(first) * rowHeight;

            needed = ceilCount(content_.h + phase, rowHeight);

            if (needed > total - first) {
                needed = total - first;
            }
        }

        if (needed > pool) {
            needed = pool;
        }

        for (u32 slot = 0; slot < pool; ++slot) {
            ListRow* row = rows_[slot];

            if (slot < needed) {
                const u32 index = first + slot;

                if (row->rowIndex() != index) {
                    row->bindRow(index);
                }

                row->place(Rect{content_.x, content_.y + static_cast<f32>(index) * rowHeight, content_.w, rowHeight}, index);
            } else {
                // Park the spare slot above the content origin: it is outside the
                // viewport, outside the clip, and cannot be hit-tested.
                row->place(Rect{content_.x, content_.y - static_cast<f32>(slot + 1) * rowHeight, content_.w, rowHeight}, ListRow::noRow);
            }
        }

        visible_ = needed;
    }

    char const* ListRow::viewKind() const noexcept {
        return "list-row";
    }

    bool ListRow::a11yIgnored() const noexcept {
        return rowIndex_ == noRow;
    }

    void ListRow::dumpProps(stl::Buffer& out) const {
        dumpIntProp(out, u8"row", static_cast<u64>(rowIndex_));
    }

    void ListRow::a11yName(stl::Buffer& out) const {
        for (size_t slot = 0; slot < childCount(); ++slot) {
            View* child = this->child(slot);

            if (child != nullptr && stl::StringView(child->viewKind()) == u8"label") {
                child->a11yName(out);

                return;
            }
        }
    }

    char const* List::viewKind() const noexcept {
        return "list";
    }

    void List::dumpProps(stl::Buffer& out) const {
        dumpIntProp(out, u8"rows", static_cast<u64>(rowCount()));
        out.append(u8" ", 1);
        dumpNumberProp(out, u8"rowHeight", RowHeight());
    }
}
