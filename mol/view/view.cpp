#include <mol/view/view.h>

#include <mol/bricks/theme.h>
#include <mol/host/clipboard.h>

#include <std/dbg/insist.h>
#include <std/str/fmt.h>

using namespace stl;

namespace cx {
    namespace {
        // Next view in depth-first preorder, or null after the last one. Used
        // by Tab cycling; it allocates nothing and touches no state.
        View* nextInTree(View* view) {
            if (view->childCount() != 0) {
                return view->child(0);
            }

            while (view) {
                View* parent = view->parent();

                if (!parent) {
                    return nullptr;
                }

                for (size_t i = 0; i + 1 < parent->childCount(); ++i) {
                    if (parent->child(i) == view) {
                        return parent->child(i + 1);
                    }
                }

                view = parent;
            }

            return nullptr;
        }

        // Next (forward) or previous focusable in tree order, wrapping around.
        // Returns `from` when it is the only focusable, so Tab at the end is
        // still "handled" without moving focus.
        View* cycleFocus(View* root, View* from, bool forward) {
            View* first = nullptr;
            View* last = nullptr;
            View* next = nullptr;
            View* prev = nullptr;
            bool seenFrom = from == nullptr;

            for (View* view = root; view; view = nextInTree(view)) {
                if (view == from) {
                    seenFrom = true;
                    continue;
                }

                if (!view->canFocus()) {
                    continue;
                }

                if (!first) {
                    first = view;
                }
                if (forward) {
                    if (seenFrom && !next) {
                        next = view;
                    }
                } else if (!seenFrom) {
                    prev = view;
                }
                last = view;
            }

            if (forward) {
                if (next) {
                    return next;
                }
                if (first) {
                    return first;
                }
                return from && from->canFocus() ? from : nullptr;
            }

            if (prev) {
                return prev;
            }
            if (last && last != from) {
                return last;
            }
            return from && from->canFocus() ? from : nullptr;
        }
    }

    View::View() noexcept = default;

    View::~View() {
        if (parent_) {
            // Detach from the parent while both nodes are still alive.
            parent_->removeChild(this);
        } else if (root_) {
            // The root node itself died: the ViewRoot must not keep a dangling
            // top pointer. A window that drops its UI can then setRoot another
            // tree (or nullptr) later.
            root_->forgetRoot();
        }

        for (auto* child : children_) {
            child->parent_ = nullptr;
            child->detachRoot();
        }
    }

    View* View::parent() const noexcept {
        return parent_;
    }

    ViewRoot* View::root() const noexcept {
        return root_;
    }

    bool View::hasContext() const noexcept {
        return context_ != nullptr;
    }

    void View::useContext(BricksContext& context) noexcept {
        attachContext(&context);
    }

    Theme const& View::theme() const noexcept {
        STD_INSIST(context_ != nullptr);

        return context_->theme;
    }

    TextBackend& View::textBackend() const noexcept {
        STD_INSIST(context_ != nullptr);

        return context_->textBackend != nullptr ? *context_->textBackend
                                                : context_->stubBackend;
    }

    Clipboard& View::clipboard() const noexcept {
        STD_INSIST(context_ != nullptr && context_->clipboard != nullptr);

        return *context_->clipboard;
    }

    View* View::addChild(View* child) {
        STD_INSIST(child != nullptr);
        STD_INSIST(child != this);
        STD_INSIST(child->parent_ == nullptr);
        STD_INSIST(!child->isInParentChain(this));
        STD_INSIST(child->root_ == nullptr || child->root_ == root_);

        children_.pushBack(child);
        child->parent_ = this;
        child->dirty_ = true;

        if (root_) {
            child->attachRoot(root_);
            // The rest of the tree was bound when it was attached: bind the new
            // subtree exactly once, now that every node points at this root.
            child->bindTree();
        } else if (context_) {
            child->attachContext(context_);
        }

        invalidate();
        return child;
    }

    bool View::removeChild(View* child) {
        const size_t count = children_.length();

        for (size_t i = 0; i < count; ++i) {
            if (children_[i] != child) {
                continue;
            }

            // Keep the insertion order of the remaining children.
            for (size_t j = i; j + 1 < count; ++j) {
                children_.mut(j) = children_[j + 1];
            }
            children_.popBack();

            // The focus/hover pointers must not survive a subtree detach. The
            // subtree still has its parent chain, so this runs before
            // detachRoot() cuts it.
            if (root_) {
                root_->dropPointersUnder(child);
            }

            child->parent_ = nullptr;
            child->detachRoot();
            invalidate();
            return true;
        }

        return false;
    }

    size_t View::childCount() const noexcept {
        return children_.length();
    }

    View* View::child(size_t index) const noexcept {
        STD_INSIST(index < children_.length());
        return children_[index];
    }

    const stl::Vector<View*>& View::children() const noexcept {
        return children_;
    }

    Rect View::bounds() const noexcept {
        // paintOffset_ is zero outside paintTree(); inside a scrolled subtree it
        // folds the ancestor scrolls in, so every paint() that uses bounds()
        // follows the scroll without knowing about it.
        return Rect{
            bounds_.x + paintOffset_.x,
            bounds_.y + paintOffset_.y,
            bounds_.w,
            bounds_.h,
        };
    }

    f32 View::padding() const noexcept {
        return padding_;
    }

    void View::setPadding(f32 padding) {
        STD_INSIST(padding >= 0.0f && padding < unboundedSize);
        if (padding_ == padding) {
            return;
        }
        padding_ = padding;
        invalidate();
    }

    Rect View::contentBounds() const noexcept {
        return bounds().inset(padding_);
    }

    bool View::arranged() const noexcept {
        return arranged_;
    }

    Size View::measure(Constraints constraints) const {
        const Size inner = measureContent(shrinkConstraints(constraints, padding_));
        const Size outer{inner.w + 2.0f * padding_, inner.h + 2.0f * padding_};

        return clampSize(outer, constraints);
    }

    void View::arrange(Rect bounds) {
        bounds_ = bounds;
        arranged_ = true;
        arrangeContent(contentBounds());
    }

    void View::paint(DrawList& out) const {
        (void)out;
    }

    void View::paintTree(DrawList& out) const {
        paint(out);

        if (children_.empty()) {
            return;
        }

        // Children live in the same coordinate space as this node's stored
        // bounds; scrolling moves them by -scroll_ relative to it.
        const Point childOffset{
            paintOffset_.x - scroll_.x,
            paintOffset_.y - scroll_.y,
        };
        const bool clipped = clipsChildren_;

        if (clipped) {
            // bounds() already carries paintOffset_, so the clip lands in window
            // space even inside a scrolled ancestor.
            out.clip(bounds());
        }

        for (auto* child : children_) {
            // Save/restore: paint-time scratch state must not leak into a
            // sibling's bounds() or into a post-paint bounds() query.
            const Point saved = child->paintOffset_;
            child->paintOffset_ = childOffset;
            child->paintTree(out);
            child->paintOffset_ = saved;
        }

        if (clipped) {
            out.unclip();
        }
    }

    bool View::subtreeDirty() const noexcept {
        if (dirty_) {
            return true;
        }

        for (auto* child : children_) {
            if (child->subtreeDirty()) {
                return true;
            }
        }

        return false;
    }

    void View::markDirtyTree() {
        dirty_ = true;

        for (auto* child : children_) {
            child->markDirtyTree();
        }
    }

    Rect View::windowBounds() const noexcept {
        // paintTree() translates a child by -parent.scroll_ for every ancestor;
        // folding those offsets in here gives the rectangle invalidate() must
        // damage without touching the paint-time scratch (invalidate() may run
        // outside paint).
        f32 dx = 0.0f;
        f32 dy = 0.0f;

        for (const View* ancestor = parent_; ancestor; ancestor = ancestor->parent_) {
            dx -= ancestor->scroll_.x;
            dy -= ancestor->scroll_.y;
        }

        return Rect{bounds_.x + dx, bounds_.y + dy, bounds_.w, bounds_.h};
    }

    void View::paintDamaged(DrawList& out, ViewRoot& owner, bool forced) {
        const bool selfDirty = dirty_;
        const bool forceChildren = forced || selfDirty;

        if (!forceChildren && !subtreeDirty()) {
            // The caller prunes clean subtrees before visiting them; keep this
            // total for a direct call on a clean node.
            return;
        }

        if (forceChildren) {
            paint(out);
            ++owner.drawnNodes_;
        }

        dirty_ = false;

        if (children_.empty()) {
            return;
        }

        bool paintChildren = forceChildren;

        if (!paintChildren) {
            for (auto* child : children_) {
                if (child->subtreeDirty()) {
                    paintChildren = true;
                    break;
                }
            }
        }

        if (!paintChildren) {
            return;
        }

        const Point childOffset{
            paintOffset_.x - scroll_.x,
            paintOffset_.y - scroll_.y,
        };
        const bool clipped = clipsChildren_;

        if (clipped) {
            out.clip(bounds());
        }

        for (auto* child : children_) {
            if (!forceChildren && !child->subtreeDirty()) {
                // Whole subtree is clean: its pixels are still on the target.
                ++owner.skippedNodes_;
                continue;
            }

            const Point saved = child->paintOffset_;
            child->paintOffset_ = childOffset;
            child->paintDamaged(out, owner, forceChildren);
            child->paintOffset_ = saved;
        }

        if (clipped) {
            out.unclip();
        }
    }

    View* View::hitTest(Point point) {
        // `point` is in this node's stored coordinate space. Children are
        // painted at stored - scroll_, so their stored-space point is the
        // window point plus this node's scroll offset.
        if (!bounds_.contains(point)) {
            return nullptr;
        }

        const Point childPoint{point.x + scroll_.x, point.y + scroll_.y};

        // Last child on top: test in reverse insertion order.
        for (size_t i = children_.length(); i > 0; --i) {
            if (View* hit = children_[i - 1]->hitTest(childPoint)) {
                return hit;
            }
        }

        return this;
    }

    bool View::onEvent(Event const& event) {
        (void)event;
        return false;
    }

    bool View::onKeyDown(Event const& event) {
        (void)event;
        return false;
    }

    bool View::onKeyUp(Event const& event) {
        (void)event;
        return false;
    }

    bool View::onWheel(Event const& event) {
        (void)event;
        return false;
    }

    void View::onFocusChanged(bool focused) {
        (void)focused;
    }

    bool View::growsInFlex() const {
        return false;
    }

    bool View::canFocus() const noexcept {
        // Enabled is authoritative for focusability: a disabled view never
        // takes focus with focus(), a mouse press or Tab, even when its class
        // opted into focus. This keeps the focus state and the a11y state
        // (enabled=false and !FOCUSABLE) from disagreeing.
        return canFocus_ && a11yEnabled();
    }

    void View::setCanFocus(bool canFocus) {
        if (canFocus_ == canFocus) {
            return;
        }

        canFocus_ = canFocus;

        if (!canFocus_ && focused()) {
            // A non-focusable view never stays focused.
            blur();
        }

        invalidate();
    }

    bool View::focus() {
        if (!root_ || !canFocus()) {
            return false;
        }

        return root_->setFocused(this);
    }

    void View::blur() {
        if (root_) {
            root_->clearFocused(this);
        }
    }

    bool View::focused() const noexcept {
        return root_ && root_->focusedView_ == this;
    }

    Cursor View::cursor() const {
        return cursor_;
    }

    void View::setCursor(Cursor cursor) {
        cursor_ = cursor;
    }

    Point View::scrollOffset() const noexcept {
        return scroll_;
    }

    void View::scrollBy(f32 dx, f32 dy) {
        const Point limit = maxScroll();

        // NaN and negative results both land on 0 (the !(> 0) test also catches
        // NaN), then the upper clamp keeps the offset inside the content.
        f32 x = scroll_.x + dx;
        f32 y = scroll_.y + dy;
        x = x > 0.0f ? x : 0.0f;
        y = y > 0.0f ? y : 0.0f;
        x = x < limit.x ? x : limit.x;
        y = y < limit.y ? y : limit.y;

        if (x == scroll_.x && y == scroll_.y) {
            return;
        }

        scroll_ = Point{x, y};
        invalidate();
    }

    bool View::scrollable() const noexcept {
        if (!a11yEnabled()) {
            // A disabled container is not a wheel target; ViewRoot::handleWheel
            // keeps walking to an enabled scrollable ancestor instead.
            return false;
        }

        const Point limit = maxScroll();
        return limit.x > 0.0f || limit.y > 0.0f;
    }

    Point View::maxScroll() const noexcept {
        const Rect view = contentBounds();
        const Size content = contentSize();
        const f32 maxX = content.w - view.w;
        const f32 maxY = content.h - view.h;

        return Point{maxX > 0.0f ? maxX : 0.0f, maxY > 0.0f ? maxY : 0.0f};
    }

    Size View::contentSize() const noexcept {
        if (hasContentSize_) {
            return contentSize_;
        }

        // Computed fallback: how far arranged children reach from the content
        // origin. Uses stored bounds, never the paint translation.
        const Rect view = bounds_.inset(padding_);
        f32 width = 0.0f;
        f32 height = 0.0f;

        for (auto* child : children_) {
            const f32 childWidth = child->bounds_.right() - view.x;
            const f32 childHeight = child->bounds_.bottom() - view.y;
            if (childWidth > width) {
                width = childWidth;
            }
            if (childHeight > height) {
                height = childHeight;
            }
        }

        return Size{width, height};
    }

    void View::setContentSize(Size size) {
        if (hasContentSize_ && contentSize_.w == size.w && contentSize_.h == size.h) {
            return;
        }

        hasContentSize_ = true;
        contentSize_ = size;

        // Only a moved offset changes what is painted; the content extent
        // itself is metadata used for clamping and wheel routing.
        const Point limit = maxScroll();
        const f32 x = scroll_.x < limit.x ? scroll_.x : limit.x;
        const f32 y = scroll_.y < limit.y ? scroll_.y : limit.y;

        if (x != scroll_.x || y != scroll_.y) {
            scroll_ = Point{x, y};
        }

        // The viewport shows the content and its scroll indicators: a changed
        // extent must repaint it even when the offset did not move (for
        // example an expanded block inside a scroll held at its position).
        invalidate();
    }

    bool View::clipsChildren() const noexcept {
        return clipsChildren_;
    }

    void View::setClipsChildren(bool clipsChildren) {
        if (clipsChildren_ == clipsChildren) {
            return;
        }

        clipsChildren_ = clipsChildren;
        invalidate();
    }

    void View::invalidate() {
        dirty_ = true;

        if (root_) {
            // Window-space arranged bounds: this is the damage a host needs to
            // repaint what this node can draw.
            root_->noteDamaged(windowBounds());
            root_->noteChanged();
        }
    }

    bool View::dirty() const noexcept {
        return dirty_;
    }

    void View::bind() {
    }

    void View::bindTree() {
        bind();

        for (auto* child : children_) {
            child->bindTree();
        }
    }

    Size View::measureContent(Constraints constraints) const {
        Size res{0.0f, 0.0f};

        for (auto* child : children_) {
            const Size size = child->measure(constraints);
            if (size.w > res.w) {
                res.w = size.w;
            }
            if (size.h > res.h) {
                res.h = size.h;
            }
        }

        return res;
    }

    void View::arrangeContent(Rect content) {
        for (auto* child : children_) {
            child->arrange(content);
        }
    }

    void View::attachRoot(ViewRoot* root) {
        STD_INSIST(root != nullptr);
        STD_INSIST(root_ == nullptr || root_ == root);
        root_ = root;
        context_ = &root->context();
        contextAttached();

        for (auto* child : children_) {
            child->attachRoot(root);
        }
    }

    void View::detachRoot() {
        // A detached view keeps its presentation context: it is still owned by
        // the same arena and may be reattached (chat rows live in a spare list
        // while the transcript is hidden). Attaching to another root replaces it.
        root_ = nullptr;

        for (auto* child : children_) {
            child->detachRoot();
        }
    }

    void View::attachContext(BricksContext* context) {
        context_ = context;
        contextAttached();

        for (auto* child : children_) {
            child->attachContext(context);
        }
    }

    bool View::isInParentChain(const View* node) const noexcept {
        for (const View* view = this; view; view = view->parent_) {
            if (view == node) {
                return true;
            }
        }

        return false;
    }

    stl::StringView ViewRoot::intern(stl::StringView text) {
    if (text.empty()) {
        return stl::StringView();
    }

    return pool_.mutPtr()->intern(text);
}

BricksContext& ViewRoot::context() noexcept {
    return *context_;
}

BricksContext const& ViewRoot::context() const noexcept {
    return *context_;
}

Theme const& ViewRoot::theme() const noexcept {
    return context_->theme;
}

TextBackend& ViewRoot::textBackend() const noexcept {
    return context_->textBackend != nullptr ? *context_->textBackend
                                            : context_->stubBackend;
}

Clipboard& ViewRoot::clipboard() const noexcept {
    return *context_->clipboard;
}

ThemeKind ViewRoot::themeKind() const noexcept {
    return context_->kind;
}

void ViewRoot::setTheme(Theme const& theme) {
    context_->theme = theme;
}

void ViewRoot::setTheme(ThemeKind kind) noexcept {
    context_->kind = kind;
    context_->theme = kind == ThemeKind::Light ? lightTheme() : darkTheme();
}

void ViewRoot::setTextBackend(TextBackend* backend) noexcept {
    context_->textBackend = backend;
}

void ViewRoot::setClipboard(Clipboard* clipboard) noexcept {
    if (clipboard != nullptr) {
        context_->clipboard = clipboard;
    }
}

ViewRoot::ViewRoot(stl::ObjPool* pool)
        : frame_()
        , pool_(pool != nullptr ? ObjPool::Ref(pool) : ObjPool::fromMemory()) {
    context_ = pool_->make<BricksContext>();
    context_->clipboard = pool_->make<Clipboard>();
}

    ViewRoot::~ViewRoot() {
        // Detach before the pool destroys the nodes: a node destructor that
        // finds no root neither touches the frame nor this ViewRoot.
        focusedView_ = nullptr;
        hoveredView_ = nullptr;

        if (root_) {
            root_->detachRoot();
            root_ = nullptr;
        }
    }

    void ViewRoot::setRoot(View* root) {
        STD_INSIST(root == nullptr || root->parent() == nullptr);

        if (root == root_) {
            if (root) {
                // Same tree re-attached: state may have changed outside
                // invalidate(), so repaint the whole tree in one frame. No
                // rebind and no focus/hover change.
                root_->markDirtyTree();
                noteDamaged(root_->windowBounds());
                noteChanged();
            }
            return;
        }

        if (root_) {
            // Re-rooting drops focus and hover: the pointers belong to the old
            // tree and must not survive the detach.
            if (focusedView_) {
                focusedView_->onFocusChanged(false);
            }
            focusedView_ = nullptr;
            hoveredView_ = nullptr;
            root_->detachRoot();
        }

        // Damage recorded for the old tree says nothing about the new one.
        damage_.clear();

        root_ = root;

        if (root_) {
            root_->attachRoot(this);
            root_->bindTree();
            // A freshly attached tree has never been shown in this frame: every
            // node is dirty and the root's window bounds are the damage. It may
            // not be arranged yet, which is why paint() has a whole-root
            // fallback.
            root_->markDirtyTree();
            noteDamaged(root_->windowBounds());
        }

        noteChanged();
    }

    View* ViewRoot::root() const noexcept {
        return root_;
    }

    bool ViewRoot::frameNeeded() const noexcept {
        return dirty_ || frame_.frameNeeded();
    }

    bool ViewRoot::dirty() const noexcept {
        return dirty_;
    }

    u64 ViewRoot::changedCount() const noexcept {
        return changes_;
    }

    bool ViewRoot::paint(DrawList& out) {
        // Counters describe the frame that is about to run (or just ran).
        drawnNodes_ = 0;
        skippedNodes_ = 0;

        if (!dirty_) {
            // The tree is clean, but the Frame may still hold a latched request:
            // frame().post()/schedule() outside noteChanged(), or a root that
            // died while attached (View dtor -> forgetRoot()). paint() is the
            // complete frame body, so consume that request here. Nothing was
            // painted, so return false (the host skips rasterize/present) and
            // frameNeeded() settles instead of spinning the host loop forever.
            //
            // A clean paint also drops any damage a host never took: there is no
            // frame to present.
            damage_.clear();

            if (frame_.frameNeeded()) {
                frame_.run();
            }
            return false;
        }

        // A change was already accounted for as a frame: consume the request
        // even when there is no tree to paint, so the counters stay 1:1 with
        // change epochs. run() is a no-op if the host already ran the frame.
        frame_.run();
        frameScheduled_ = false;
        dirty_ = false;

        if (!root_) {
            damage_.clear();
            return false;
        }

        // Every change that bypassed View::invalidate() (most notably arrange()
        // after setRoot) has no rect of its own: repaint the whole root rather
        // than present nothing. Normal invalidations record exact rects and take
        // the partial path.
        if (damage_.empty()) {
            damage_.add(root_->windowBounds());
        }

        root_->paintDamaged(out, *this, false);
        return true;
    }

    Damage const& ViewRoot::damage() const noexcept {
        return damage_;
    }

    void ViewRoot::takeDamage(Damage& out) noexcept {
        out = damage_;
        damage_.clear();
    }

    u64 ViewRoot::drawnNodes() const noexcept {
        return drawnNodes_;
    }

    u64 ViewRoot::skippedNodes() const noexcept {
        return skippedNodes_;
    }

    bool ViewRoot::handle(Event const& event) {
        if (!root_) {
            return false;
        }

        switch (event.type) {
            case EventType::KeyDown:
            case EventType::KeyUp:
                return handleKey(event);
            case EventType::CompositionStart:
            case EventType::CompositionUpdate:
            case EventType::CompositionCommit:
            case EventType::CompositionCancel:
                // IME goes to the focused field, like keys: composition is an
                // editing operation, not a pointer hit test.
                if (focusedView_ && focusedView_->root_ == this) {
                    return focusedView_->onEvent(event);
                }

                return false;
            case EventType::Wheel:
                return handleWheel(event);
            case EventType::MouseMove: {
                // Hover hysteresis lives here and only here: the pointer moves
                // inside one view thousands of times per second and costs no
                // frame; crossing into another view (or out of the tree) is
                // one change. Both views repaint because a hover tone or focus
                // ring depends on the hover state.
                View* target = root_->hitTest(event.pos);
                const bool hoverChanged = target != hoveredView_;

                if (hoverChanged) {
                    View* previous = hoveredView_;

                    hoveredView_ = target;

                    if (previous) {
                        previous->invalidate();
                    }
                    if (target) {
                        target->invalidate();
                    }
                }

                return bubble(target, event) || hoverChanged;
            }
            case EventType::MouseDown: {
                View* target = root_->hitTest(event.pos);
                bool focusChanged = false;

                // A press on a non-focusable child (a label inside a button)
                // focuses the nearest focusable ancestor.
                for (View* view = target; view; view = view->parent()) {
                    if (view->canFocus()) {
                        focusChanged = setFocused(view);
                        break;
                    }
                }

                return bubble(target, event) || focusChanged;
            }
            default:
                return bubble(root_->hitTest(event.pos), event);
        }
    }

    bool ViewRoot::handleKey(Event const& event) {
        if (focusedView_ && focusedView_->root_ != this) {
            // Defensive: a stale pointer would route input into a detached
            // subtree. Clearing it costs no frame.
            focusedView_ = nullptr;
        }

        for (View* view = focusedView_; view; view = view->parent()) {
            const bool handled = event.type == EventType::KeyDown ? view->onKeyDown(event) : view->onKeyUp(event);

            if (handled) {
                return true;
            }
        }

        if (event.type != EventType::KeyDown || event.key != Key::Tab) {
            return false;
        }

        const bool forward = !hasMod(event.mods, Mods::Shift);
        View* target = cycleFocus(root_, focusedView_, forward);

        if (!target) {
            return false;
        }

        setFocused(target);
        return true;
    }

    bool ViewRoot::handleWheel(Event const& event) {
        for (View* view = root_->hitTest(event.pos); view; view = view->parent()) {
            if (view->onWheel(event)) {
                return true;
            }

            if (view->scrollable()) {
                // Positive wheel y scrolls away from the user, i.e. the content
                // moves down and the offset decreases. Positive x scrolls right,
                // i.e. the content moves left and the offset increases.
                view->scrollBy(event.wheel.x * wheelScrollStep, -event.wheel.y * wheelScrollStep);
                return true;
            }
        }

        return false;
    }

    bool ViewRoot::bubble(View* target, Event const& event) {
        for (View* view = target; view; view = view->parent()) {
            if (view->onEvent(event)) {
                return true;
            }
        }

        return false;
    }

    Frame& ViewRoot::frame() noexcept {
        return frame_;
    }

    const Frame& ViewRoot::frame() const noexcept {
        return frame_;
    }

    void ViewRoot::invalidate() {
        if (root_) {
            // Whole-tree invalidation: every node repaints and the root's window
            // bounds summarise the damage (a union of all arranged nodes).
            root_->markDirtyTree();
            root_->invalidate();
        } else {
            noteChanged();
        }
    }

    View* ViewRoot::focused() const noexcept {
        return focusedView_;
    }

    View* ViewRoot::hovered() const noexcept {
        return hoveredView_;
    }

    Cursor ViewRoot::cursor() const noexcept {
        for (View* view = hoveredView_; view; view = view->parent()) {
            const Cursor cursor = view->cursor();

            if (cursor != Cursor::Arrow) {
                return cursor;
            }
        }

        return Cursor::Arrow;
    }

    bool ViewRoot::setFocused(View* view) {
        STD_INSIST(view == nullptr || view->root_ == this);

        if (focusedView_ == view) {
            return false;
        }

        View* previous = focusedView_;
        focusedView_ = view;

        if (previous) {
            previous->onFocusChanged(false);
        }
        if (view) {
            view->onFocusChanged(true);
        }

        // A focus ring (or any focus-dependent paint) only repaints when the
        // affected views are dirty and damaged. The invalidations also latch the
        // single frame this change costs.
        if (previous) {
            previous->invalidate();
        }
        if (view) {
            view->invalidate();
        }
        if (!previous && !view) {
            noteChanged();
        }

        return true;
    }

    void ViewRoot::clearFocused(View* view) {
        if (!view || focusedView_ != view) {
            return;
        }

        focusedView_ = nullptr;
        view->onFocusChanged(false);
        view->invalidate();
    }

    void ViewRoot::dropPointersUnder(const View* subtree) {
        const auto isUnder = [subtree](const View* node) {
            for (const View* view = node; view; view = view->parent_) {
                if (view == subtree) {
                    return true;
                }
            }

            return false;
        };

        if (focusedView_ && isUnder(focusedView_)) {
            View* previous = focusedView_;
            focusedView_ = nullptr;
            // The node is still alive here; a destructing node dispatches the
            // hook to View::onFocusChanged, which is a no-op.
            previous->onFocusChanged(false);
        }

        if (hoveredView_ && isUnder(hoveredView_)) {
            hoveredView_ = nullptr;
        }
    }

    const ObjPool::Ref& ViewRoot::pool() const noexcept {
        return pool_;
    }

    void ViewRoot::noteChanged() {
        ++changes_;
        dirty_ = true;

        if (!frameScheduled_) {
            // Latch: every further change before the next paint joins this
            // frame instead of requesting another one.
            frameScheduled_ = true;
            frame_.request_frame();
        }
    }

    void ViewRoot::noteDamaged(Rect rect) {
        damage_.add(rect);
    }

    void ViewRoot::forgetRoot() {
        // The top node died while attached. The tree state goes away, but the
        // already latched Frame request stays: paint()'s clean path consumes it
        // as this epoch's single frame pass, without painting or presenting a
        // phantom frame. Clearing frameScheduled_ lets a later setRoot() latch
        // a fresh request. Focus/hover cannot outlive the tree they point into.
        root_ = nullptr;
        focusedView_ = nullptr;
        hoveredView_ = nullptr;
        damage_.clear();
        dirty_ = false;
        frameScheduled_ = false;
    }

    namespace {
        // The line encoding of dumpViewTree(): literals, base-10 integers,
        // rounded coordinates and the exact decimal-2 float form of
        // DrawList::toText(). Everything writes into the caller's buffer, so a
        // warmed buffer makes a dump allocation-free.
        void appendLiteral(stl::Buffer& out, StringView text) {
            out.append(text.data(), text.length());
        }

        void appendU64(stl::Buffer& out, u64 value) {
            u8 buffer[20];
            u8* end = static_cast<u8*>(formatU64Base10(value, buffer));

            out.append(buffer, static_cast<size_t>(end - buffer));
        }

        void appendI64(stl::Buffer& out, i64 value) {
            u8 buffer[24];
            u8* end = static_cast<u8*>(formatI64Base10(value, buffer));

            out.append(buffer, static_cast<size_t>(end - buffer));
        }

        // Nearest integer, half away from zero. Non-finite coordinates are
        // clamped instead of undefined: a dump must stay printable.
        i64 roundedCoordinate(f32 value) {
            const double asDouble = static_cast<double>(value);

            if (__builtin_isnan(asDouble)) {
                return 0;
            }
            if (asDouble > 9.0e15) {
                return 9000000000000000ll;
            }
            if (asDouble < -9.0e15) {
                return -9000000000000000ll;
            }

            return static_cast<i64>(asDouble < 0.0 ? asDouble - 0.5 : asDouble + 0.5);
        }

        void appendRect(stl::Buffer& out, Rect rect) {
            appendI64(out, roundedCoordinate(rect.x));
            appendLiteral(out, u8",");
            appendI64(out, roundedCoordinate(rect.y));
            appendLiteral(out, u8",");
            appendI64(out, roundedCoordinate(rect.w));
            appendLiteral(out, u8",");
            appendI64(out, roundedCoordinate(rect.h));
        }

        void dumpViewLine(View const& view, stl::Buffer& out, u32 depth) {
            for (u32 level = 0; level < depth; ++level) {
                appendLiteral(out, u8"  ");
            }

            appendLiteral(out, StringView(view.viewKind()));
            appendLiteral(out, u8" bounds=");
            appendRect(out, view.bounds());

            if (view.arranged()) {
                appendLiteral(out, u8" arranged");
            }
            if (view.dirty()) {
                appendLiteral(out, u8" dirty");
            }
            if (view.focused()) {
                appendLiteral(out, u8" focused");
            }
            if (view.root() != nullptr && view.root()->hovered() == &view) {
                appendLiteral(out, u8" hovered");
            }
            if (view.clipsChildren()) {
                appendLiteral(out, u8" clipping");
            }

            appendLiteral(out, u8" children=");
            appendU64(out, static_cast<u64>(view.childCount()));

            // Call the hook after one separator and drop both when it wrote
            // nothing, so an empty dumpProps() leaves no trailing space.
            const size_t beforeProps = out.length();

            appendLiteral(out, u8" ");
            view.dumpProps(out);
            if (out.length() == beforeProps + 1) {
                out.seekAbsolute(beforeProps);
            }

            appendLiteral(out, u8"\n");

            for (size_t index = 0; index < view.childCount(); ++index) {
                dumpViewLine(*view.child(index), out, depth + 1);
            }
        }
    }

    char const* View::viewKind() const noexcept {
        return "view";
    }

    void View::dumpProps(stl::Buffer& out) const {
        (void)out;
    }

    void View::a11yName(stl::Buffer& out) const {
        (void)out;
    }

    void View::a11yValue(stl::Buffer& out) const {
        (void)out;
    }

    bool View::a11yEnabled() const noexcept {
        return !disabled_;
    }

    bool View::a11yIgnored() const noexcept {
        return false;
    }

    bool View::a11ySetValue(stl::StringView text) {
        (void)text;

        return false;
    }

    u32 View::a11yCaretOffset() const noexcept {
        return a11yNoOffset;
    }

    u32 View::a11ySelectionStart() const noexcept {
        return a11yNoOffset;
    }

    u32 View::a11ySelectionEnd() const noexcept {
        return a11yNoOffset;
    }

    bool View::a11yInsertText(u32 offset, stl::StringView text) {
        (void)offset;
        (void)text;

        return false;
    }

    bool View::a11yDeleteText(u32 start, u32 end) {
        (void)start;
        (void)end;

        return false;
    }

    bool View::a11ySetCaretOffset(u32 offset) {
        (void)offset;

        return false;
    }

    bool View::a11ySetSelection(u32 start, u32 end) {
        (void)start;
        (void)end;

        return false;
    }

    void dumpViewTree(View const& root, stl::Buffer& out) {
        dumpViewLine(root, out, 0);
    }

    void dumpQuotedText(stl::Buffer& out, StringView text) {
        static constexpr u8 hex[] = u8"0123456789abcdef";

        appendLiteral(out, u8"\"");
        for (u8 ch : text) {
            switch (ch) {
                case u8'"':
                    appendLiteral(out, u8"\\\"");
                    break;
                case u8'\\':
                    appendLiteral(out, u8"\\\\");
                    break;
                case u8'\n':
                    appendLiteral(out, u8"\\n");
                    break;
                case u8'\r':
                    appendLiteral(out, u8"\\r");
                    break;
                case u8'\t':
                    appendLiteral(out, u8"\\t");
                    break;
                default:
                    if (ch >= 0x20 && ch < 0x7f) {
                        out.append(&ch, 1);
                    } else {
                        const u8 escaped[4] = {u8'\\', u8'x', hex[(ch >> 4) & 0xf], hex[ch & 0xf]};

                        out.append(escaped, 4);
                    }
                    break;
            }
        }
        appendLiteral(out, u8"\"");
    }

    void dumpFixed2(stl::Buffer& out, f32 value) {
        const double asDouble = static_cast<double>(value);

        if (__builtin_isnan(asDouble)) {
            appendLiteral(out, u8"nan");
            return;
        }
        if (__builtin_isinf(asDouble)) {
            appendLiteral(out, StringView(asDouble < 0.0 ? "-inf" : "inf"));
            return;
        }
        if (!(asDouble > -1.0e15 && asDouble < 1.0e15)) {
            appendLiteral(out, StringView(asDouble < 0.0 ? "-inf" : "inf"));
            return;
        }

        const bool negative = asDouble < 0.0;
        const double magnitude = negative ? -asDouble : asDouble;
        const u64 scaled = static_cast<u64>(magnitude * 100.0 + 0.5);

        if (negative && scaled != 0) {
            appendLiteral(out, u8"-");
        }
        appendU64(out, scaled / 100);
        appendLiteral(out, u8".");
        const u8 fraction = static_cast<u8>(scaled % 100);
        const char digits[2] = {static_cast<char>('0' + fraction / 10), static_cast<char>('0' + fraction % 10)};

        out.append(digits, 2);
    }

    void dumpTextProp(stl::Buffer& out, StringView name, StringView value) {
        appendLiteral(out, name);
        appendLiteral(out, u8"=");
        dumpQuotedText(out, value);
    }

    void dumpNumberProp(stl::Buffer& out, StringView name, f32 value) {
        appendLiteral(out, name);
        appendLiteral(out, u8"=");
        dumpFixed2(out, value);
    }

    void dumpIntProp(stl::Buffer& out, StringView name, u64 value) {
        appendLiteral(out, name);
        appendLiteral(out, u8"=");
        appendU64(out, value);
    }
}
