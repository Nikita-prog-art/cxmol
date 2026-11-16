#include <mol/view/view.h>

#include <std/dbg/insist.h>

using namespace stl;

namespace cx {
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
        return bounds_;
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
        return bounds_.inset(padding_);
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

        for (auto* child : children_) {
            child->paintTree(out);
        }
    }

    View* View::hitTest(Point point) {
        if (!bounds_.contains(point)) {
            return nullptr;
        }

        // Last child on top: test in reverse insertion order.
        for (size_t i = children_.length(); i > 0; --i) {
            if (View* hit = children_[i - 1]->hitTest(point)) {
                return hit;
            }
        }

        return this;
    }

    bool View::onEvent(Event const& event) {
        (void)event;
        return false;
    }

    void View::invalidate() {
        dirty_ = true;

        if (root_) {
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

        for (auto* child : children_) {
            child->attachRoot(root);
        }
    }

    void View::detachRoot() {
        root_ = nullptr;

        for (auto* child : children_) {
            child->detachRoot();
        }
    }

    void View::clearDirty() {
        dirty_ = false;

        for (auto* child : children_) {
            child->clearDirty();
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

    ViewRoot::ViewRoot()
        : frame_()
        , pool_(ObjPool::fromMemory()) {
    }

    ViewRoot::~ViewRoot() {
        // Detach before the pool destroys the nodes: a node destructor that
        // finds no root neither touches the frame nor this ViewRoot.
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
                // invalidate(). One change, one frame, no rebind.
                noteChanged();
            }
            return;
        }

        if (root_) {
            root_->detachRoot();
        }

        root_ = root;

        if (root_) {
            root_->attachRoot(this);
            root_->bindTree();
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
        if (!dirty_) {
            // The tree is clean, but the Frame may still hold a latched request:
            // frame().post()/schedule() outside noteChanged(), or a root that
            // died while attached (View dtor -> forgetRoot()). paint() is the
            // complete frame body, so consume that request here. Nothing was
            // painted, so return false (the host skips rasterize/present) and
            // frameNeeded() settles instead of spinning the host loop forever.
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
            return false;
        }

        root_->clearDirty();
        root_->paintTree(out);
        return true;
    }

    bool ViewRoot::handle(Event const& event) {
        if (!root_) {
            return false;
        }

        View* target = root_->hitTest(event.pos);

        if (!target) {
            return false;
        }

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
            root_->invalidate();
        } else {
            noteChanged();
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

    void ViewRoot::forgetRoot() {
        // The top node died while attached. The tree state goes away, but the
        // already latched Frame request stays: paint()'s clean path consumes it
        // as this epoch's single frame pass, without painting or presenting a
        // phantom frame. Clearing frameScheduled_ lets a later setRoot() latch
        // a fresh request.
        root_ = nullptr;
        dirty_ = false;
        frameScheduled_ = false;
    }
}
