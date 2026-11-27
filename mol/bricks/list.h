#pragma once

#include <mol/bricks/scroll.h>
#include <mol/paint/draw_list.h>
#include <mol/prop/prop.h>
#include <mol/view/view.h>

#include <std/lib/buffer.h>

#include <std/lib/vector.h>
#include <std/sys/types.h>

namespace cx {
    class List;

    // One reused row of a virtualized List.
    //
    // A row view outlives the data index it shows: the List keeps a small fixed
    // pool of them attached to the tree and rebinds a slot whenever scrolling
    // moves a different model row under it. `bindRow()` is the app's hook to
    // fill the row from its model; it is called only when the slot's index
    // actually changes (a scroll that stays inside one row costs no rebind).
    //
    // `slot()` is the rectangle the list last assigned, in the list's content
    // coordinates; the list compares it to skip a redundant arrange, which keeps
    // arrange idempotent and allocation-free.
    class ListRow: public View {
    public:
        // rowIndex() value of a slot that is parked outside the viewport.
        static constexpr u32 noRow = 0xFFFFFFFFu;

        ListRow() noexcept;
        ~ListRow() override;

        ListRow(const ListRow&) = delete;
        ListRow& operator=(const ListRow&) = delete;

        // Fills this row from the model at `index`. Implementations must not
        // change the tree (no addChild/removeChild) and should only write
        // properties, so a rebind stays a bounded, allocation-free operation.
        virtual void bindRow(u32 index) = 0;

        u32 rowIndex() const noexcept;

        char const* viewKind() const noexcept override;
        void dumpProps(stl::Buffer& out) const override;
        // Name from contents: a row's accessible name is the text of its first
        // label child, the same text a sighted user reads. Empty when the row
        // has no label (the label child still exposes its own name).
        void a11yName(stl::Buffer& out) const override;

        // Rectangle of the last placement, in the list's content coordinates.
        Rect slot() const noexcept;

        bool placed() const noexcept;

        // A parked pool slot is not rendered, holds no bound row and cannot be
        // hit; keeping it out of the accessible tree is what makes a deleted
        // row vanish instead of lingering with its last text.
        bool a11yIgnored() const noexcept override;

    private:
        friend class List;

        // Assigns the slot rectangle and index. Arranges the row only when
        // either changed, so repeated syncs are free and idempotent.
        void place(Rect slot, u32 index);

        Rect slot_{};
        u32 rowIndex_ = noRow;
        bool placed_ = false;
    };

    // A virtualized vertical list.
    //
    // Only the rows intersecting the viewport exist: the list keeps one fixed
    // pool of row views (at most `visible + 2`, i.e. ceil(viewport/rowHeight) + 1)
    // attached to the tree for its whole life. Arrange rebinds the pool to the
    // visible index window, positions each row at its true content offset so the
    // View scroll translation moves it smoothly, and parks the spare slots above
    // the content origin — outside the viewport and outside the clip. Nothing is
    // added to or removed from the tree while scrolling, and neither arrange nor
    // paint allocates once the pool exists.
    //
    // The row views come from a factory the app installs in C++:
    //
    //     cx::ListRow* makeRow(void* ctx, cx::ViewRoot& root) {
    //         return root.make<TodoRow>(static_cast<TodoModel*>(ctx));
    //     }
    //     list->setRowFactory(&makeRow, &model);
    //
    // The factory runs only while the pool grows (a first arrange, a resize, a
    // new factory); it never runs per frame or per scroll event.
    //
    // Loop contract: like every brick, the list is laid out before it is
    // painted. The host loop must arrange the tree after handling input
    // (`handle` -> `arrange` -> `paint`), which is what rebinds the rows for the
    // new scroll offset; a paint on a stale arrangement shows the stale window.
    // Rebinds are property writes, so they merge into the input's single frame.
    //
    // Content height is `rows * rowHeight`; the Scroll::ContentHeight property is
    // not used by a List (the row count owns the extent). RowHeight defaults to
    // the text backend's line height.
    //
    // `Disabled` is inherited from Scroll: a disabled list keeps its rows, its
    // offset and its place in the tree, but the wheel routes past it and the
    // snapshot reports enabled=false.
    class List: public Scroll {
    public:
        // Creates one row view through the root's pool; the context is the one
        // installed with setRowFactory().
        using RowFactory = ListRow* (*)(void* ctx, ViewRoot& root);

        List() noexcept;
        ~List() override;

        List(const List&) = delete;
        List& operator=(const List&) = delete;

        void propChanged() {
            invalidate();
        }

        CX_PROP_MEM(u32, Rows)
        CX_PROP(f32, RowHeight)

        char const* viewKind() const noexcept override;
        void dumpProps(stl::Buffer& out) const override;

        // Installs the row factory. Set it before the first arrange: the pool is
        // created on the first arrange that sees a factory and is grown (never
        // shrunk) when the viewport grows. Replacing the factory keeps the rows
        // that already exist.
        void setRowFactory(RowFactory factory, void* ctx) noexcept;

        RowFactory rowFactory() const noexcept;
        void* rowFactoryCtx() const noexcept;

        // Current row count: the bound Rows value, or 0 when unbound.
        u32 rowCount() const;

        // Row views the pool has created (bounded by the first-arrange
        // viewport); a diagnostic for tests and benchmarks.
        u32 createdRows() const noexcept;

        // Rows bound to the visible window by the last arrange.
        u32 visibleRows() const noexcept;

    protected:
        Size measureContent(Constraints constraints) const override;
        void arrangeContent(Rect content) override;

    private:
        f32 effectiveRowHeight() const;
        u32 poolCapacity(f32 viewportHeight) const;
        void ensurePool(u32 capacity);
        void syncRows();

        stl::Vector<ListRow*> rows_;
        Rect content_{};
        f32 rowHeight_ = 0.0f;
        u32 rowCount_ = 0;
        u32 visible_ = 0;
        RowFactory factory_ = nullptr;
        void* factoryCtx_ = nullptr;
    };
}
