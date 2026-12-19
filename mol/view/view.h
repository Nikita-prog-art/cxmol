#pragma once

#include <mol/frame/frame.h>
#include <mol/host/host.h>
#include <mol/layout/layout.h>
#include <mol/paint/damage.h>
#include <mol/paint/draw_list.h>
#include <mol/paint/geom.h>

#include <std/lib/buffer.h>
#include <std/lib/vector.h>
#include <std/mem/obj_pool.h>
#include <std/str/view.h>
#include <std/sys/types.h>

namespace cx {
    // Constraints, unboundedSize and the clamp/shrink helpers are the flex
    // vocabulary of mol/layout (included above), shared with mol/view so both
    // modules speak one layout language.

    class ViewRoot;
    class TextBackend;
    class Clipboard;
    struct BricksContext;
    struct Theme;
    enum class ThemeKind : u8;

    // Cursor is defined by mol/host (host.h): a view requests a shape while it
    // is hovered, ViewRoot::cursor() reports the request of the hover chain and
    // the app loop forwards it to Host::setCursor().

    // Logical pixels scrolled by one wheel notch. A wheel event carries notches
    // (see cx::Event::wheel), so ViewRoot::handle() multiplies by this value.
    inline constexpr f32 wheelScrollStep = 40.0f;

    // "This view has no text caret/selection", returned by the a11y*Offset
    // accessors below. A real offset is always < a11ySnapshotMaxText.
    inline constexpr u32 a11yNoOffset = 0xFFFFFFFFu;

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

        // Presentation context: resolved through the attached root, or the
        // explicit context installed with useContext() for a standalone view.
        bool hasContext() const noexcept;
        // Explicit context binding for standalone views and composites; a view
        // made by/attached to a ViewRoot already gets the root's context.
        void useContext(BricksContext& context) noexcept;
        Theme const& theme() const noexcept;
        TextBackend& textBackend() const noexcept;
        Clipboard& clipboard() const noexcept;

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
        // While paintTree() runs inside a scrolled ancestor, this returns the
        // bounds translated into window space (stored bounds minus every
        // ancestor's scroll offset), so paint() code keeps using bounds() and
        // automatically follows the scroll. Outside painting the translation is
        // zero and this is exactly the last arranged rectangle.
        Rect bounds() const noexcept;

        // Uniform inner padding. The default layout reserves it on all four
        // sides; changing it marks the node dirty.
        f32 padding() const noexcept;
        void setPadding(f32 padding);

        // bounds() inset by padding; may be empty when the node is too small.
        Rect contentBounds() const noexcept;

        // Arranged bounds in window space with every ancestor's scroll offset
        // folded in: the rectangle invalidate() damages and the one a host-side
        // overlay (an IME candidate window, a caret) must use. Outside a scrolled
        // subtree this equals bounds(). Unarranged returns an empty rect.
        Rect windowBounds() const noexcept;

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
        // Children are translated by -scrollOffset(); when clipsChildren() is
        // set the subtree is wrapped in DrawList::clip(bounds()) ... unclip().
        // Painting never allocates. The translation is paint-time scratch state
        // (paintOffset_), restored after the subtree, so stored geometry is
        // never rewritten and arrange() stays idempotent.
        //
        // paintTree() always paints the whole subtree. ViewRoot::paint() uses
        // the damage-aware walk instead: it visits only the dirty paths and
        // force-paints the subtree of a dirty node (a dirty parent may overdraw
        // its children), and it counts what it visited.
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

        // Keyboard hooks. ViewRoot::handle() delivers a key event to the
        // focused view first, then walks its ancestors; the first hook that
        // returns true stops the bubble. Returning false lets the parent try.
        // Tab / Shift+Tab cycling happens in ViewRoot::handle() only after the
        // whole focused chain declined a Tab key down.
        virtual bool onKeyDown(Event const& event);
        virtual bool onKeyUp(Event const& event);

        // Wheel hook, tried on the view under the pointer and then on its
        // ancestors; the first true stops the bubble. Only when every hook
        // returns false does the nearest scrollable ancestor scroll by one
        // wheelScrollStep (clamped to its content), which also stops the walk.
        virtual bool onWheel(Event const& event);

        // Called after the root's focus pointer changed: true when this view
        // became focused, false when it lost it. Re-rooting and destruction
        // report the false case without a matching paint.
        virtual void onFocusChanged(bool focused);

        // ---- layout intent ----------------------------------------------

        // True when this node wants the leftover main-axis space of a flex
        // container (mol/bricks Page/Row ask their children instead of
        // inspecting their type). A scroll container returns true because its
        // viewport, not its content, sizes it; a plain view keeps its measured
        // content size. Default false.
        virtual bool growsInFlex() const;

        // ---- enabled -----------------------------------------------------

        // Whether this node is disabled. This is the one state source behind
        // every "enabled" question: a disabled node is not focusable (see
        // canFocus()), is not a wheel target (see scrollable()), ignores the
        // input its subclass implements, and reports a11yEnabled() false, which
        // the snapshot publishes as AT-SPI !ENABLED/!SENSITIVE and UIA
        // IsEnabled=false. It stays in the tree and in the a11y snapshot, so a
        // reader can still announce it.
        //
        // Spelled here by hand rather than with CX_PROP(bool, Disabled) because
        // disabling is a state change with one extra rule: the focused view
        // blurs immediately, so a disabled node never keeps the keyboard (its
        // a11y state says it is not focusable). The rest is exactly CX_PROP:
        // `setDisabled(value)` is a no-op on an equal value and invalidates once.
        void setDisabled(bool disabled) {
            if (disabled_ == disabled) {
                return;
            }

            disabled_ = disabled;

            if (disabled_) {
                blur();
            }

            invalidate();
        }

        bool Disabled() const noexcept {
            return disabled_;
        }

        // ---- focus -------------------------------------------------------

        // Focusability is opt-in: a plain container is not focusable, and a
        // disabled view is never focusable even when its class opted in. A
        // focusable view can take focus with focus(), a mouse press on it (or
        // on a non-focusable descendant of it) and Tab / Shift+Tab.
        bool canFocus() const noexcept;

        // Changing the flag marks the tree dirty (the view may paint a focus
        // ring). Clearing it on the focused view blurs that view first, so a
        // non-focusable view is never focused.
        void setCanFocus(bool canFocus);

        // Moves focus to this view when it is focusable and attached to a
        // root. Returns true only when this call moved focus: unattached,
        // non-focusable or already-focused views return false and request no
        // frame.
        bool focus();

        // Clears focus when this view owns it; a no-op otherwise.
        void blur();

        // True when this node is the root's focused view.
        bool focused() const noexcept;

        // Cursor the host should show while this view is hovered. ViewRoot
        // walks the hover chain and reports the first cursor that is not
        // Arrow, so a parent's cursor covers its children. Override to derive
        // it from state; setCursor() covers the plain case.
        virtual Cursor cursor() const;

        // Sets the value returned by the default cursor(). A cursor is not
        // painted, so this does not invalidate and costs no frame.
        void setCursor(Cursor cursor);

        // ---- scroll and clipping ----------------------------------------

        // Offset of this view's children, in logical pixels. Always >= 0 and
        // clamped to [0, maxScroll()]. Children are painted and hit-tested at
        // bounds() - scrollOffset(): positive y scrolls the content up.
        Point scrollOffset() const noexcept;

        // Moves the offset by (dx, dy), clamped per axis. Marks the tree dirty
        // only when the offset actually moved, so a wheel event at either end
        // of the content costs no frame. A notch maps to
        // (+wheel.x, -wheel.y) * wheelScrollStep (see cx::Event::wheel).
        void scrollBy(f32 dx, f32 dy);

        // True when contentSize() is larger than the viewport, i.e. when
        // scrollBy() can move in at least one axis. Only such a view is a
        // wheel target. A disabled container is never a wheel target: the notch
        // bubbles to an enabled scrollable ancestor instead of being consumed.
        bool scrollable() const noexcept;

        // Largest reachable offset: max(0, contentSize() - viewport) per axis.
        Point maxScroll() const noexcept;

        // Content extent used for clamping and wheel routing. The viewport is
        // contentBounds(). When setContentSize() was never called, contentSize()
        // is computed from the children's arranged extents relative to the
        // content origin, so a plain container of arranged children scrolls
        // without extra wiring. An explicit size wins over the computed one.
        Size contentSize() const noexcept;
        void setContentSize(Size size);

        // When set, paintTree() wraps this node's children in DrawList::clip
        // (bounds()) ... unclip(), and the children are clipped away for
        // painting. Input is already clipped to bounds() at every level, so
        // this only changes the display list.
        bool clipsChildren() const noexcept;
        void setClipsChildren(bool clipsChildren);

        // ---- change tracking --------------------------------------------

        // Marks this node dirty and asks the owning root for one frame. Any
        // number of invalidations before the next paint coalesce into a single
        // frame. The node's arranged bounds, translated into window space (the
        // ancestor scroll offsets that paintTree() would apply are subtracted),
        // are recorded in the root's damage list, so the host can repaint and
        // present only the changed region.
        void invalidate();

        bool dirty() const noexcept;

        // ---- introspection ----------------------------------------------

        // Stable, lower-case name of this node's type, used by the inspector
        // dump (`cx::dumpViewTree`). Bricks override it with their tree-facing
        // names: "page", "row", "button", "string", "label", "scroll", "list",
        // "list-row". Deterministic, never localized, never a platform name.
        virtual char const* viewKind() const noexcept;

        // Appends this node's interesting properties to the inspector dump as
        // space-separated `name=value` tokens, one line at most. The default
        // appends nothing; bricks dump their text and number properties with
        // `dumpQuotedText`/`dumpFixed2` so the encoding stays uniform.
        virtual void dumpProps(stl::Buffer& out) const;

        // ---- accessibility ----------------------------------------------

        // The node's accessible name: the stable, user-facing label a screen
        // reader announces (a button's label, a page title, a label's text, an
        // entry's hint). Bricks write it here; the default is empty (a
        // container). It must not change just because the user types.
        virtual void a11yName(stl::Buffer& out) const;

        // The node's accessible value: the mutable content (an entry's text).
        // Default empty. `name` and `value` are separate channels: AT-SPI maps
        // them to Accessible.Name and Text/EditableText, UIA to Name and
        // ValuePattern.
        virtual void a11yValue(stl::Buffer& out) const;

        // Whether the node accepts interaction. A disabled node still appears
        // in the tree (a screen reader must be able to read it) but is reported
        // as not ENABLED/SENSITIVE by AT-SPI and IsEnabled=false by UIA.
        // Default: !Disabled(), so every brick and every plain View shares one
        // enabled state source; a subclass may override it only when it has a
        // different state to report (none does today).
        virtual bool a11yEnabled() const noexcept;

        // Whether the node and its whole subtree stay out of the accessible
        // tree. A virtualized list parks its spare row slots outside the
        // viewport (outside the clip, not hit-testable, not bound to data), and
        // those are not rendered objects a reader may announce: ListRow reports
        // true for them, so a deleted row disappears from the tree (and from
        // the AT-SPI cache) instead of lingering with stale text. Default false.
        virtual bool a11yIgnored() const noexcept;

        // Writable accessible value: called on the app thread when an
        // accessibility client writes the node (AT-SPI
        // EditableText.SetTextContents, UIA IValueProvider::SetValue). Returns
        // true when the value changed and the node invalidated itself, i.e.
        // exactly one frame. The default reports "not writable".
        virtual bool a11ySetValue(stl::StringView text);

        // ---- accessible text geometry and granular edits -----------------
        //
        // Offsets below are UTF-8 byte offsets into a11yValue() — the live
        // unit a String edits in. The AT-SPI adapter converts its character
        // offsets (at-spi2-core's Text contract counts code points, not bytes)
        // and UIA its UTF-16 units at the wire boundary; nothing else should
        // have to. a11yNoOffset means "this node has no text caret/selection".
        //
        // Edits are queued by a provider thread and applied here on the app
        // thread, like a11ySetValue(): one state change, one frame. They clamp
        // to the value and to editing-cluster boundaries, so an accessible
        // write can never split a grapheme or a UTF-8 sequence. A node that
        // does not edit reports false.
        virtual u32 a11yCaretOffset() const noexcept;
        virtual u32 a11ySelectionStart() const noexcept;
        virtual u32 a11ySelectionEnd() const noexcept;
        virtual bool a11yInsertText(u32 offset, stl::StringView text);
        virtual bool a11yDeleteText(u32 start, u32 end);
        virtual bool a11ySetCaretOffset(u32 offset);
        // Selects [start, end); start == end collapses the selection onto the
        // caret, which is also how an AT-SPI RemoveSelection is applied.
        virtual bool a11ySetSelection(u32 start, u32 end);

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
        void attachContext(BricksContext* context);
        // Called whenever a presentation context is attached; bricks whose
        // default properties come from Theme tokens initialize them here, since
        // constructors may run before the view is attached to a root.
        virtual void contextAttached() {}
        bool isInParentChain(const View* node) const noexcept;

        // True when this node or any descendant is dirty. Used by the
        // damage-aware paint walk to prune clean child subtrees.
        bool subtreeDirty() const noexcept;

        // Marks this node and every descendant dirty. ViewRoot::invalidate()
        // uses it for a whole-tree repaint.
        void markDirtyTree();

        // Damage-aware paint walk, used by ViewRoot::paint(). Visits only dirty
        // paths; a dirty node paints itself and force-paints its whole subtree
        // (its own commands may cover its children), a clean node with no dirty
        // descendant is pruned by the caller and counted in
        // ViewRoot::skippedNodes(). Clears the dirty flag of every visited node
        // and bumps ViewRoot::drawnNodes() for every paint() call.
        void paintDamaged(DrawList& out, ViewRoot& owner, bool forced);

        View* parent_ = nullptr;
        ViewRoot* root_ = nullptr;
        BricksContext* context_ = nullptr;
        stl::Vector<View*> children_;
        Rect bounds_{};
        Point scroll_{};
        Size contentSize_{};
        // Paint-time scratch: translation from stored bounds to window space,
        // set by the parent's paintTree() for the duration of the subtree and
        // restored afterwards. Zero outside paintTree().
        Point paintOffset_{};
        f32 padding_ = 0.0f;
        Cursor cursor_ = Cursor::Arrow;
        bool arranged_ = false;
        bool dirty_ = true;
        bool disabled_ = false;
        bool canFocus_ = false;
        bool clipsChildren_ = false;
        bool hasContentSize_ = false;
    };

    // ---- introspection -----------------------------------------------------
    //
    // The runtime inspector: a deterministic, allocation-free text dump of a
    // view tree. One line per view, in pre-order (the node, then its children
    // in insertion order):
    //
    //     <indent><kind> bounds=<x>,<y>,<w>,<h>[ <flag>]... children=<n>[ <props>]
    //
    //   * <indent> is two spaces per depth level;
    //   * <kind> is View::viewKind() (never localized);
    //   * bounds are the arranged rectangle, every component rounded to the
    //     nearest integer (half away from zero); a stored geometry of
    //     `Rect{0.5f, 1.5f, 2.25f, 100.0f}` prints `bounds=1,2,2,100`;
    //   * the flags are printed in this fixed order when set: `arranged`,
    //     `dirty`, `focused`, `hovered`, `clipping`; a view with no flag prints
    //     none, so the token before `children=` is `children=` itself;
    //   * children is the direct child count;
    //   * props are View::dumpProps() output, appended after one space when the
    //     override writes anything.
    //
    // Examples (two nodes, root and a child):
    //
    //     page bounds=0,0,1000,700 arranged children=1 title="Todos"
    //       button bounds=16,48,120,32 arranged focused children=0 label="Add"
    //
    // The dump contains no addresses, no pointer values, no locale-dependent
    // formatting and no platform text, so it is stable across runs and hosts.
    // `out` is appended to (never cleared); after it has warmed up, dumping the
    // same tree writes no allocation and produces byte-identical bytes.
    void dumpViewTree(View const& root, stl::Buffer& out);

    // Appends `text` as a double-quoted single-line token: printable ASCII is
    // copied verbatim, '"' and '\\' are backslash-escaped, '\n'/'\r'/'\t' become
    // their escapes and every other byte becomes `\xNN`. The inspector uses it
    // so a property value can never break the one-line-per-view format.
    void dumpQuotedText(stl::Buffer& out, stl::StringView text);

    // Appends a float with exactly two decimals, half away from zero and no
    // locale: the same encoding as `DrawList::toText()`. Non-finite values
    // print `nan`/`inf`/`-inf`.
    void dumpFixed2(stl::Buffer& out, f32 value);

    // The three property encodings used by dumpProps() overrides: `name=` plus
    // a quoted text, a two-decimal number or a base-10 unsigned integer. One
    // call writes one token; a caller with several properties separates them
    // with a single space. No allocation beyond the buffer growth itself.
    void dumpTextProp(stl::Buffer& out, stl::StringView name, stl::StringView value);
    void dumpNumberProp(stl::Buffer& out, stl::StringView name, f32 value);
    void dumpIntProp(stl::Buffer& out, stl::StringView name, u64 value);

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
    //                 Damage damage;
    //                 root.takeDamage(damage);
    //                 rasterize(drawList, canvas, damage);
    //                 host.present(canvas, damage);
    //             }
    //         } else {
    //             host.wait(root.frame().nextDeadline());
    //         }
    //     }
    class ViewRoot {
    public:
        // Creates the node pool and the frame; allocates nothing else.
        // `pool` backs every view made through make(); nullptr creates a
        // private arena owned by this root. Pass the app arena when the tree
        // shares one unit of work with the rest of the app.
        explicit ViewRoot(stl::ObjPool* pool = nullptr);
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
            T* view = pool_->make<T>(static_cast<A&&>(a)...);
            view->attachContext(&context());
            return view;
        }

        // Text a node points at must outlive the node's frame. A label holds a
        // view, not a copy, so text built during a frame is interned here: the
        // bytes live in this root's pool and the same string is handed out once.
        // Never freed while the tree lives, which is what makes the view safe.
        stl::StringView intern(stl::StringView text);

        // Per-root presentation context, allocated in this root's arena in the
        // constructor. Views made by or attached to the root resolve theme, text
        // backend and clipboard through it.
        BricksContext& context() noexcept;
        BricksContext const& context() const noexcept;
        Theme const& theme() const noexcept;
        TextBackend& textBackend() const noexcept;
        Clipboard& clipboard() const noexcept;
        ThemeKind themeKind() const noexcept;
        void setTheme(Theme const& theme);
        void setTheme(ThemeKind kind) noexcept;
        void setTextBackend(TextBackend* backend) noexcept;
        void setClipboard(Clipboard* clipboard) noexcept;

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
        //
        // Dirty nodes only: a clean child subtree is pruned (counted in
        // skippedNodes()), a dirty node paints itself and its whole subtree.
        // The frame's damage list is left for takeDamage(); a clean paint clears
        // it and resets both counters.
        bool paint(DrawList& out);

        // Damage recorded since the last takeDamage()/clean paint: the union of
        // every invalidate() during the current change epoch, in window space.
        // Valid until the next takeDamage() or clean paint.
        Damage const& damage() const noexcept;

        // Moves the pending damage into `out` (overwriting it) and clears the
        // root's list. The host calls this after a paint that returned true and
        // passes the result to rasterize()/present().
        void takeDamage(Damage& out) noexcept;

        // Views whose paint() was actually called by the last dirty paint().
        // Descendants force-painted because an ancestor was dirty count too;
        // clean nodes visited only to reach a dirty descendant do not. A clean
        // paint() (one that returns false) resets this to 0.
        u64 drawnNodes() const noexcept;

        // Clean child subtrees pruned by the last dirty paint(): counted once per
        // pruned child (not per node inside it). A dirty node never prunes its
        // children, because its own commands may cover them. A clean paint()
        // resets this to 0.
        u64 skippedNodes() const noexcept;

        // Routes one input event through the tree and returns whether anything
        // handled it. Routing, in one place so views never see raw host input:
        //
        //   MouseMove   updates hover (the deepest hit view; null outside the
        //               tree) and marks the tree dirty only when it changed,
        //               then bubbles the event through onEvent();
        //   MouseDown   focuses the nearest focusable view at or above the hit
        //               target, then bubbles through onEvent();
        //   MouseUp     bubbles through onEvent();
        //   Wheel       tries onWheel() from the hit view up, then scrolls the
        //               nearest scrollable ancestor by one wheelScrollStep,
        //               clamped to its content; a clamped wheel costs no frame;
        //   KeyDown/Up  goes to the focused view, then its ancestors through
        //               onKeyDown()/onKeyUp(); an unhandled Tab key down cycles
        //               focus to the next/previous focusable (Shift reverses)
        //               in tree order and wraps;
        //   other       bubbles through onEvent() from the hit view.
        //
        // Focus, hover and scroll changes call noteChanged(), so one change is
        // one frame at most, and an event that changes nothing requests none.
        bool handle(Event const& event);

        // The backing frame (deadline/counters). paint() already runs it; the
        // host may read nextDeadline() while idle.
        Frame& frame() noexcept;
        const Frame& frame() const noexcept;

        // Marks the whole tree dirty (one frame).
        void invalidate();

        // The focused view, or null. Cleared when the focused view (or one of
        // its ancestors) is detached or destroyed, so it never dangles.
        View* focused() const noexcept;

        // Deepest view under the last mouse move, or null when the pointer left
        // the tree. Also cleared when the hovered subtree goes away.
        View* hovered() const noexcept;

        // Cursor requested by the hover chain: the first non-Arrow cursor from
        // the hovered view up to the root, or Arrow. The app loop forwards it to
        // Host::setCursor() (see mol/host/host.h), which is the only place that
        // touches a window.
        Cursor cursor() const noexcept;

        const stl::ObjPool::Ref& pool() const noexcept;

    private:
        friend class View;

        void noteChanged();
        void noteDamaged(Rect rect);
        void forgetRoot();
        bool setFocused(View* view);
        void clearFocused(View* view);
        void dropPointersUnder(const View* subtree);
        bool bubble(View* target, Event const& event);
        bool handleKey(Event const& event);
        bool handleWheel(Event const& event);

        Frame frame_;
        stl::ObjPool::Ref pool_;
        BricksContext* context_ = nullptr;
        View* root_ = nullptr;
        View* focusedView_ = nullptr;
        View* hoveredView_ = nullptr;
        // Dirty rectangles recorded by View::invalidate() during this change
        // epoch, and the last frame's paint counters.
        Damage damage_{};
        u64 drawnNodes_ = 0;
        u64 skippedNodes_ = 0;
        bool dirty_ = false;
        bool frameScheduled_ = false;
        u64 changes_ = 0;
    };
}
