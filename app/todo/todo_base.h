#pragma once

// The todo component tree.
//
// `todo.view.tree` is compiled by molc into `gen/Todo.view.h`: the generated
// `TodoView : TodoBase` owns the children (Input, Add, Items), the literal and
// localized properties and the whole bind() wiring. This header supplies the two
// pieces codegen cannot write:
//
//   * `TodoBase` — the hand-written base the tree derives from. It declares the
//     `Rows` Mem property (`rows? <=> Rows`) and remembers the model, so the
//     generated bind() can bind the model's row count into the list.
//   * `TodoApp` — overrides the generated `virtual void add()`, the peer both
//     `submit?` and `click?` are wired to.
//
// There is no hand-written bind(): the generated one is the only wiring.
//
// Call order (the generated bind() creates the children when the root attaches
// them, so the list can only receive the model afterwards):
//
//     TodoApp app;                     // or root.make<TodoApp>()
//     app.setModel(&model);            // before setRoot: binds the Rows Mem
//     root.setRoot(&app);              // bind(): creates Input/Add/Items
//     app.wire();                      // now Items() exists: hand it the model

#include <app/todo/todo_list.h>
#include <app/todo/todo_model.h>

#include <mol/bricks/bricks.h>
#include <mol/mem/mem.h>
#include <mol/prop/prop.h>
#include <mol/view/view.h>

#include <std/str/view.h>

// The tree's hand-written base: the row-count Mem the list binds and the model
// the add() peer mutates.
struct TodoBase: public cx::Page {
    // `rows? <=> Rows`: the generated bind() calls Items()->bindRows(RowsMem()).
    CX_PROP_MEM(u32, Rows)

    TodoModel* model() const noexcept {
        return model_;
    }

    // Binds the model and its row count. Must run before setRoot(): the tree's
    // children do not exist before the generated bind() creates them.
    void setModel(TodoModel* model) {
        model_ = model;
        bindRows(model != nullptr ? model->rowsMem() : nullptr);
    }

private:
    TodoModel* model_ = nullptr;
};

// The generated component needs the complete TodoBase above; it is included
// here, after the base, and defines `TodoView : TodoBase`.
#include <gen/TodoView.view.h>

// The app: the generated tree plus the one peer override.
class TodoApp final: public TodoView {
public:
    // Hands the model to the virtualized list. Call once, after setRoot().
    void wire() {
        if (Items() != nullptr) {
            Items()->setModel(model());
        }
    }

    // The `add` peer. Both bindings reach it through the generated
    // actionOf(this, &TodoView::add), so the virtual dispatch lands here.
    void add() override;
};

inline void TodoApp::add() {
    TodoModel* m = model();

    if (m == nullptr || Input() == nullptr) {
        return;
    }

    // An empty or full model means there is nothing to add: leave the draft
    // untouched (the user can fix it) and request no frame.
    if (!m->add(Input()->Value())) {
        return;
    }

    Input()->setValue(cx::StringView());
    invalidate();
}
