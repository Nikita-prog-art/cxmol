#pragma once

// The todo list: a `cx::List` (virtualized vertical list) whose rows show one
// model item, a toggle Button and a delete Button.
//
// The list owns no data and no wiring beyond the model pointer and the row
// factory: the generated `bind()` of the app tree is the only place that binds
// the row-count Mem into the list (`rows? <=> Rows`), so this header contains no
// hand-written bind(). Row views capture the model when the list grows its pool
// (first arrange / resize), never per frame.
//
// Mutation path: a row's button Click -> TodoModel (a pool-owned Mem<u32> row
// count plus the item array) -> `TodoList::refresh()` -> `root()->invalidate()`
// -> next frame arranges (rebinding the visible window) and repaints. There is
// no subscription to fire per mutation: one input event stays one frame.
//
// Header-only on purpose (the test binary does not link app .cpp files).

#include <app/todo/todo_model.h>

#include <mol/bricks/button.h>
#include <mol/bricks/label.h>
#include <mol/bricks/list.h>
#include <mol/bricks/label.h>
#include <mol/mem/mem.h>
#include <mol/paint/draw_list.h>
#include <mol/paint/geom.h>
#include <mol/prop/prop.h>
#include <mol/view/view.h>

#include <std/sys/types.h>

class TodoList;

// ---- typed layout tokens (no CSS-like style maps) -------------------------

// A todo row is taller than one text line so the buttons inside it keep the
// theme's button insets; 1000x700 shows about a dozen rows and 1440p about
// thirty, which is the number of row views the pool creates.
inline constexpr cx::f32 todoRowHeight = 44.0f;

// Horizontal inset of the row content and the gap between the text and each
// button.
inline constexpr cx::f32 todoRowInsetX = 12.0f;
inline constexpr cx::f32 todoRowGap = 8.0f;

// One reusable row of TodoList.
//
// It lays its three children out itself instead of nesting a Row: the text
// takes the leftover width up to the right-aligned buttons, which is exactly one
// flexible item plus two fixed ones, and it keeps the node count (and the paint
// command count) down for the 10k-row benchmark.
class TodoRow final: public cx::ListRow {
public:
    explicit TodoRow(TodoList* list) noexcept
        : list_(list) {
    }

    ~TodoRow() override = default;

    // Creates the label and the two buttons from the root's pool and wires the
    // Click actions. Called by the list's row factory while the pool grows.
    void build(cx::ViewRoot& root);

    // Rebinds the row from the model at `index`. Property writes only: no tree
    // edit, no allocation beyond the label's reused text buffer.
    void bindRow(u32 index) override;

    cx::Label* textLabel() const noexcept {
        return text_;
    }

    cx::Button* toggleButton() const noexcept {
        return toggle_;
    }

    cx::Button* deleteButton() const noexcept {
        return remove_;
    }

protected:
    cx::Size measureContent(cx::Constraints constraints) const override;
    void arrangeContent(cx::Rect content) override;

private:
    void toggle();
    void erase();

    TodoModel* model() const noexcept;

    TodoList* list_ = nullptr;
    cx::Label* text_ = nullptr;
    cx::Button* toggle_ = nullptr;
    cx::Button* remove_ = nullptr;
    bool built_ = false;
};

// The virtualized todo list. Install the model with setModel() before the first
// arrange; the row factory is part of that call.
class TodoList final: public cx::List {
public:
    TodoList() noexcept;
    explicit TodoList(TodoModel* model) noexcept;

    ~TodoList() override = default;

    // Installs the model (and the row factory that closes over this list). Call
    // once, before the tree's first arrange: existing row views keep the model
    // they captured, so swapping the model later requires a fresh list.
    void setModel(TodoModel* model) noexcept;

    TodoModel* model() const noexcept {
        return model_;
    }

    // A model mutation happened. The item data and the row count live outside
    // the tree, so the change is not observable through a list property write:
    // invalidate the list's own subtree and the whole root, which makes the next
    // frame arrange (rebind the visible window) and repaint. Safe before the
    // list is attached, and idempotent within one frame.
    void refresh() noexcept;

private:
    static cx::ListRow* makeRow(void* ctx, cx::ViewRoot& root);

    TodoModel* model_ = nullptr;
};

// ---- TodoList -------------------------------------------------------------

inline TodoList::TodoList() noexcept
    : cx::List() {
    setRowHeight(todoRowHeight);
}

inline TodoList::TodoList(TodoModel* model) noexcept
    : TodoList() {
    setModel(model);
}

inline void TodoList::setModel(TodoModel* model) noexcept {
    model_ = model;

    // Installing a factory invalidates; the pool is created on the next
    // arrange, which is why this runs before the first layout.
    setRowFactory(&TodoList::makeRow, this);
}

inline void TodoList::refresh() noexcept {
    // Rebind the whole pool from the model. The List's own rule ("rebind a slot
    // when its index changes") is not enough for a model mutation: an erase
    // shifts item content down while the visible index window stays the same, so
    // the slot's index does not change and its text would go stale. The pool is
    // visible + 1 rows, and this runs on a mutation, never per frame.
    for (size_t i = 0; i < childCount(); ++i) {
        auto* row = static_cast<TodoRow*>(child(i));
        const u32 index = row->rowIndex();

        if (index == cx::ListRow::noRow) {
            continue;
        }

        row->bindRow(index);

        // The labels may have changed width (done <-> undo, a new item text), so
        // the row's children are laid out again against the same slot.
        row->arrange(row->slot());
    }

    invalidate();

    if (root() != nullptr) {
        root()->invalidate();
    }
}

inline cx::ListRow* TodoList::makeRow(void* ctx, cx::ViewRoot& root) {
    auto* list = static_cast<TodoList*>(ctx);
    auto* row = root.make<TodoRow>(list);

    row->build(root);

    return row;
}

// ---- TodoRow --------------------------------------------------------------

inline void TodoRow::build(cx::ViewRoot& root) {
    if (built_) {
        return;
    }

    text_ = root.make<cx::Label>();
    toggle_ = root.make<cx::Button>();
    remove_ = root.make<cx::Button>();

    // Small labels: the toggle states the action on the item, the delete button
    // is one character so two buttons and the text fit on a narrow window.
    toggle_->setLabel(u8"done");
    remove_->setLabel(u8"x");

    toggle_->setClick(cx::actionOf<&TodoRow::toggle>(this));
    remove_->setClick(cx::actionOf<&TodoRow::erase>(this));

    addChild(text_);
    addChild(toggle_);
    addChild(remove_);

    built_ = true;
}

inline TodoModel* TodoRow::model() const noexcept {
    return list_ != nullptr ? list_->model() : nullptr;
}

inline void TodoRow::bindRow(u32 index) {
    if (!built_) {
        return;
    }

    TodoModel* m = model();

    if (m == nullptr || index >= m->count()) {
        text_->setText(cx::StringView());
        text_->setMuted(false);
        toggle_->setLabel(u8"done");
        remove_->setLabel(u8"x");

        return;
    }

    const bool completed = m->done(index);

    text_->setText(m->text(index));
    text_->setMuted(completed);

    if (completed) {
        toggle_->setLabel(u8"undo");
    } else {
        toggle_->setLabel(u8"done");
    }

    remove_->setLabel(u8"x");
}

inline void TodoRow::toggle() {
    TodoModel* m = model();

    if (m == nullptr || rowIndex() == cx::ListRow::noRow) {
        return;
    }

    if (!m->toggle(rowIndex())) {
        return;
    }

    // Rebinds the visible rows (labels and tone) and requests the frame.
    if (list_ != nullptr) {
        list_->refresh();
    }
}

inline void TodoRow::erase() {
    TodoModel* m = model();

    if (m == nullptr || rowIndex() == cx::ListRow::noRow) {
        return;
    }

    if (!m->erase(rowIndex())) {
        return;
    }

    // The following arrange shifts the visible window and rebinds this row; the
    // refresh makes sure that arrange happens in this same frame.
    if (list_ != nullptr) {
        list_->refresh();
    }
}

inline cx::Size TodoRow::measureContent(cx::Constraints constraints) const {
    if (!built_) {
        return cx::clampSize(cx::Size{todoRowInsetX * 2.0f, todoRowHeight}, constraints);
    }

    const cx::Constraints inner{constraints.maxWidth, constraints.maxHeight};
    const cx::Size text = text_->measure(inner);
    const cx::Size toggle = toggle_->measure(inner);
    const cx::Size remove = remove_->measure(inner);
    cx::f32 height = text.h;

    if (toggle.h > height) {
        height = toggle.h;
    }
    if (remove.h > height) {
        height = remove.h;
    }

    const cx::f32 width = todoRowInsetX * 2.0f + text.w + todoRowGap + toggle.w + todoRowGap + remove.w;

    return cx::clampSize(cx::Size{width, height}, constraints);
}

inline void TodoRow::arrangeContent(cx::Rect content) {
    if (!built_) {
        return;
    }

    const cx::Constraints inner{content.w, content.h};
    const cx::Size toggleSize = toggle_->measure(inner);
    const cx::Size removeSize = remove_->measure(inner);

    const cx::f32 right = content.right() - todoRowInsetX;
    const cx::f32 removeW = removeSize.w < content.w ? removeSize.w : content.w;
    const cx::f32 removeX = right - removeW > content.x ? right - removeW : content.x;
    const cx::f32 toggleRoom = removeX - todoRowGap - content.x;
    const cx::f32 toggleW = toggleSize.w < toggleRoom ? toggleSize.w : (toggleRoom > 0.0f ? toggleRoom : 0.0f);
    const cx::f32 toggleX = removeX - todoRowGap - toggleW > content.x ? removeX - todoRowGap - toggleW : content.x;
    const cx::f32 labelX = content.x + todoRowInsetX;
    const cx::f32 labelRight = toggleX - todoRowGap > labelX ? toggleX - todoRowGap : labelX;

    // Buttons keep their measured height, vertically centred in the row; the
    // stretched variant would make short labels look like tall pills.
    const cx::f32 buttonH = toggleSize.h < content.h ? toggleSize.h : content.h;
    const cx::f32 buttonY = content.y + (content.h - buttonH) * 0.5f;
    const cx::f32 removeH = removeSize.h < content.h ? removeSize.h : content.h;
    const cx::f32 removeY = content.y + (content.h - removeH) * 0.5f;

    text_->arrange(cx::Rect{labelX, content.y, labelRight - labelX, content.h});
    toggle_->arrange(cx::Rect{toggleX, buttonY, toggleW, buttonH});
    remove_->arrange(cx::Rect{removeX, removeY, removeW, removeH});
}
