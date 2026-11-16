#pragma once

#include <mol/frame/frame.h>
#include <mol/host/host.h>
#include <mol/paint/draw_list.h>
#include <mol/paint/geom.h>

#include <std/lib/vector.h>
#include <std/mem/obj_pool.h>
#include <std/sys/types.h>

namespace cx {
    // Layout extent that means "this axis is not limited". A parent hands it to
    // a child that may take as much room as it wants; a view that measures
    // itself larger than this is unbounded too. The value is far outside any
    // real window, so adding a few paddings cannot overflow it into something
    // finite.
    inline constexpr f32 unboundedSize = 1.0e9f;

    // Constraints passed down the tree. `maxWidth`/`maxHeight` are the largest
    // outer sizes the parent can afford; `unboundedSize` (or anything larger)
    // means "no limit on this axis".
    struct Constraints {
        f32 maxWidth = unboundedSize;
        f32 maxHeight = unboundedSize;

        constexpr bool unboundedWidth() const noexcept {
            return !(maxWidth < unboundedSize);
        }

        constexpr bool unboundedHeight() const noexcept {
            return !(maxHeight < unboundedSize);
        }
    };

    constexpr Constraints unconstrained() noexcept {
        return Constraints{};
    }

    // Clamps a desired size to the constraints. An unbounded axis keeps the
    // desired extent; NaN extents pass through untouched so a layout bug stays
    // visible to isEmpty() instead of silently becoming zero.
    constexpr Size clampSize(Size size, Constraints constraints) noexcept {
        const f32 w = constraints.unboundedWidth() || !(size.w > constraints.maxWidth) ? size.w : constraints.maxWidth;
        const f32 h = constraints.unboundedHeight() || !(size.h > constraints.maxHeight) ? size.h : constraints.maxHeight;

        return Size{w, h};
    }

    // Constraints available inside a node after reserving `inset` on every
    // side. Over-insetting a bounded axis yields zero (the child has no room);
    // an unbounded axis stays unbounded.
    constexpr f32 shrinkExtent(f32 max, f32 inset) noexcept {
        if (!(max < unboundedSize)) {
            return max;
        }

        return max > inset ? max - inset : 0.0f;
    }

    constexpr Constraints shrinkConstraints(Constraints constraints, f32 inset) noexcept {
        return Constraints{shrinkExtent(constraints.maxWidth, inset), shrinkExtent(constraints.maxHeight, inset)};
    }

    class ViewRoot;

    // One node of the view tree.
    //
    // A View is a value-like node: it is constructed once (on the stack, in the
    // root's pool, or wherever the app keeps it), attached with addChild(), and
    // never allocated from inside measure/arrange/paint. The parent owns its
    // children logically: destroying a parent detaches its children, and
    // destroying a child removes it from its parent.
    //
    // Layout is a three-step contract:
    //
    //   measure(constraints)  pure, returns the desired outer size, clamped;
    //                         the base implementation reserves `padding` and
    //                         asks measureContent() for the inside;
    //   arrange(bounds)       assigns bounds and lays out children inside
    //                         bounds.inset(padding); calling it twice with the
    //                         same rectangle gives identical bounds;
    //   paint(drawList)       appends this node's own commands; paintTree()
    //                         walks the tree in insertion order (parent first).
    //
    // Subclasses override the *Content hooks for layout, paint() for drawing,
    // onEvent() for input and bind() for manual wiring. Measure must stay pure
    // (const, no caching, no state writes) and paint must only append to the
    // DrawList.
    class View {
    public:
        View() noexcept;
        virtual ~View();

        View(const View&) = delete;
        View& operator=(const View&) = delete;

        // ---- tree -------------------------------------------------------

        // Null for a detached node or for the tree root.
        View* parent() const noexcept;

        // The root driving dirtiness for this node, or null when detached.
        ViewRoot* root() const noexcept;

        // Appends an already constructed child. Children are arranged, painted
        // and hit-tested in insertion order, so the last child is on top. The
        // child must be detached (`child->parent() == nullptr`) and must not be
        // an ancestor of this node; violating that is fatal. A child attached
        // to a node that already has a root joins that root and runs
        // bindTree() on its own subtree exactly once.
        View* addChild(View* child);

        // Detaches `child`, keeping the order of the remaining children. The
        // node stays alive: the tree owns children logically, the pool (or the
        // app) owns their memory. Returns false when `child` is not a child.
        bool removeChild(View* child);

        size_t childCount() const noexcept;
        View* child(size_t index) const noexcept;
        const stl::Vector<View*>& children() const noexcept;

        // ---- geometry ---------------------------------------------------

        // Bounds assigned by the last arrange(), in the parent's coordinates.
        Rect bounds() const noexcept;

        // Uniform inner padding. The default layout reserves it on all four
        // sides; changing it marks the node dirty.
        f32 padding() const noexcept;
        void setPadding(f32 padding);

        // bounds() inset by padding; may be empty when the node is too small.
        Rect contentBounds() const noexcept;

        // True after the first arrange().
        bool arranged() const noexcept;

        // ---- measure / arrange / paint ----------------------------------

        // Pure: the desired outer size for `constraints`, padding included and
        // the result clamped to the constraints. Never writes state.
        Size measure(Constraints constraints) const;

        // Assigns bounds, then lays out the content rectangle. Idempotent: two
        // calls with the same rectangle leave identical bounds in the subtree.
        void arrange(Rect bounds);

        // Appends this node's own drawing commands. A container is transparent
        // by default; children are painted by paintTree() afterwards, in
        // insertion order.
        virtual void paint(DrawList& out) const;

        // paint(self), then every child's paintTree() in insertion order.
        void paintTree(DrawList& out) const;

        // ---- input -------------------------------------------------------

        // Deepest view under `point`, using half-open bounds ([x, right) x
        // [y, bottom)). Children are tested last-to-first, so the last child
        // wins (z-order). A child is only reachable inside its parent's bounds:
        // the parent is clipped for input. Returns null when the point misses.
        virtual View* hitTest(Point point);

        // Handles one event. Returning false bubbles it to the parent; true
        // stops the bubble. Implementations that change state call
        // invalidate().
        virtual bool onEvent(Event const& event);

        // ---- change tracking --------------------------------------------

        // Marks this node dirty and asks the owning root for one frame. Any
        // number of invalidations before the next paint coalesce into a single
        // frame.
        void invalidate();

        bool dirty() const noexcept;

        // ---- manual bind ------------------------------------------------

        // Manual wiring hook: the app overrides this to connect Mem/Action
        // callbacks to the node. M0 has no codegen and no .view.tree; bind runs
        // once per attach (ViewRoot::setRoot and a late addChild into an
        // attached tree call bindTree on the newly attached subtree).
        virtual void bind();

        // Calls bind() on this node and every descendant, parents first.
        void bindTree();

    protected:
        // Desired inner size for constraints that already exclude the padding.
        // Default: the largest child measure (a transparent container).
        virtual Size measureContent(Constraints constraints) const;

        // Lays out children inside the content rectangle. Default: every child
        // gets the whole content rectangle (stacked children, insertion order).
        virtual void arrangeContent(Rect content);

    private:
        friend class ViewRoot;

        void attachRoot(ViewRoot* root);
        void detachRoot();
        void clearDirty();
        bool isInParentChain(const View* node) const noexcept;

        View* parent_ = nullptr;
        ViewRoot* root_ = nullptr;
        stl::Vector<View*> children_;
        Rect bounds_{};
        f32 padding_ = 0.0f;
        bool arranged_ = false;
        bool dirty_ = true;
    };

    // Owns the top node, the node pool and the single cx::Frame.
    //
    // The root is the only object that talks to the frame queue: a change
    // (invalidate, addChild/removeChild, setRoot) latches `dirty_` and calls
    // Frame::request_frame() at most once per epoch, so N changes produce one
    // frame. paint() is the frame body: it consumes the pending frame, clears
    // the dirty flags and paints. With no tree change, paint() appends nothing
    // and returns false, but it still consumes any latched Frame work (a posted
    // action or a due deadline) so frameNeeded() settles and the host loop
    // cannot spin.
    //
    // Host loop:
    //
    //     for (;;) {
    //         if (root.frameNeeded()) {
    //             if (root.paint(drawList)) {   // runs one Frame pass
    //                 rasterize(drawList, canvas);
    //                 host.present(canvas);
    //             }
    //         } else {
    //             host.wait(root.frame().nextDeadline());
    //         }
    //     }
    class ViewRoot {
    public:
        // Creates the node pool and the frame; allocates nothing else.
        ViewRoot();
        ~ViewRoot();

        ViewRoot(const ViewRoot&) = delete;
        ViewRoot& operator=(const ViewRoot&) = delete;

        // Attaches the top node and points every node of the subtree at this
        // root, then runs bindTree() once. The node must be detached. Attaching
        // marks the tree dirty, so the first paint after setRoot() paints it.
        void setRoot(View* root);
        View* root() const noexcept;

        // Build-time allocation from this root's pool. Views created with make()
        // die with the ViewRoot; together with addChild these are the only
        // allocation points in a tree's life, never inside a frame.
        template <typename T, typename... A>
        T* make(A&&... a) {
            return pool_->make<T>(static_cast<A&&>(a)...);
        }

        // True when a change is pending or the backing Frame has work: the host
        // loop paints when this is true.
        bool frameNeeded() const noexcept;

        // True until the next paint().
        bool dirty() const noexcept;

        // Number of recorded changes (invalidate calls, structural edits,
        // setRoot). Monotonic; one frame may coalesce many. Lets tests and the
        // app assert that a no-op input produced no change.
        u64 changedCount() const noexcept;

        // Paints the tree when dirty and returns true; when clean it appends
        // nothing and returns false. Either way it runs pending frame work, so
        // Frame::frames() counts frame passes (exactly one per change epoch, no
        // matter how many nodes were invalidated) and a latched request from
        // frame().post()/schedule() cannot leave frameNeeded() stuck.
        bool paint(DrawList& out);

        // Hit-tests event.pos, bubbles the event from the hit node up to the
        // root and returns whether a view handled it. Views that change state
        // call invalidate(), which schedules the frame.
        bool handle(Event const& event);

        // The backing frame (deadline/counters). paint() already runs it; the
        // host may read nextDeadline() while idle.
        Frame& frame() noexcept;
        const Frame& frame() const noexcept;

        // Marks the whole tree dirty (one frame).
        void invalidate();

        const stl::ObjPool::Ref& pool() const noexcept;

    private:
        friend class View;

        void noteChanged();
        void forgetRoot();

        Frame frame_;
        stl::ObjPool::Ref pool_;
        View* root_ = nullptr;
        bool dirty_ = false;
        bool frameScheduled_ = false;
        u64 changes_ = 0;
    };
}
