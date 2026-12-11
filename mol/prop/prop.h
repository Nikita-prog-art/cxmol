#pragma once

#include <mol/action/action.h>
#include <mol/mem/mem.h>

#include <std/dbg/insist.h>
#include <std/lib/buffer.h>
#include <std/str/view.h>
#include <std/sys/types.h>
#include <std/typ/support.h>

namespace cx {
    // Property setters take text as a non-owning view. The alias exists so the
    // generated component headers and the property macros can spell the
    // documented `cx::StringView` instead of reaching into stl.
    using StringView = stl::StringView;

    // The four property macros below work on any class that provides the
    // propChanged() hook:
    //
    //     void propChanged() {
    //         invalidate();   // or whatever a non-view owner needs
    //     }
    //
    // A value setter calls it once, after the stored value actually changed; a
    // setter with an equal value is a no-op and does not call it. Binding a Mem
    // or assigning an Action is wiring, not a value change, so those do not
    // call the hook.
    //
    // Place each macro in a public section: it defines the property's public
    // surface together with its storage member. Declare propChanged() virtual
    // when subclasses need to observe the change too.
    //
    // Macro arguments are spelled as the public property name (UpperCamel):
    // the preprocessor cannot change case, so `CX_PROP(int, Count)` is the
    // spelling that yields `setCount`, `Count()` and `Count_`. The generated
    // tree compiler applies the same convention to `.view.tree` property names
    // (`count 7` -> `setCount(7)`).

    namespace prop_detail {
        // One entry of a member-action table. Action carries only (fn, ctx), so
        // the object and the member pointer live here and the Action's ctx
        // points at the slot. Slots are static storage: actionOf never
        // allocates and a slot is reused when the same object is bound to the
        // same method again, which keeps re-binding a rebuilt subtree stable.
        template <typename T, typename M>
        struct MemberActionSlot {
            T* object = nullptr;
            M method{};
        };

        template <typename T, typename M>
        struct MemberActionTable {
            // Distinct (object, method) pairs a single (class, method type) can
            // hold. Binding happens once per attach, not per frame, so a program
            // stays far below this; exhausting it is a programming error.
            static constexpr u32 capacity = 1024;

            inline static MemberActionSlot<T, M> slots[capacity]{};
            inline static u32 used = 0;

            static void invoke(void* ctx) {
                auto* slot = static_cast<MemberActionSlot<T, M>*>(ctx);
                (slot->object->*slot->method)();
            }
        };

        template <typename T, typename M>
        Action bindMember(T* object, M method) noexcept {
            using Table = MemberActionTable<T, M>;

            for (u32 i = 0; i < Table::used; ++i) {
                if (Table::slots[i].object == object && Table::slots[i].method == method) {
                    return Action{&Table::invoke, &Table::slots[i]};
                }
            }

            STD_INSIST(Table::used < Table::capacity);
            auto& slot = Table::slots[Table::used++];
            slot.object = object;
            slot.method = method;

            return Action{&Table::invoke, &slot};
        }
    }

    // Wraps the member function `object->*method` in a non-owning Action. The
    // object must outlive every Action that refers to it (the generated bind()
    // binds `this`, which owns the children that hold the Action). Invocation
    // goes through the member pointer, so a virtual peer dispatches to the
    // overriding class.
    //
    // `T` and `C` are deduced separately so an object of a derived type can be
    // bound to a method inherited from its base (the static_cast rejects an
    // unrelated pair at compile time).
    template <typename T, typename C, typename R>
    Action actionOf(T* object, R (C::*method)()) noexcept {
        STD_INSIST(object != nullptr);

        return prop_detail::bindMember(static_cast<C*>(object), method);
    }

    template <typename T, typename C, typename R>
    Action actionOf(T* object, R (C::*method)() const) noexcept {
        STD_INSIST(object != nullptr);

        return prop_detail::bindMember(static_cast<C*>(object), method);
    }

    namespace prop_detail {
        // The class owning a member function pointer, without deducing the
        // member pointer from a runtime argument.
        template <typename M>
        struct MemberClass;

        template <typename C, typename R>
        struct MemberClass<R (C::*)()> {
            using type = C;
        };

        template <typename C, typename R>
        struct MemberClass<R (C::*)() const> {
            using type = C;
        };

        // A stateless dispatcher: the member pointer is a template argument, so
        // one Action per object needs no slot table at all. This is what the
        // code generator and hot paths (virtualized rows) use; the runtime
        // actionOf above stays for hand-written code that cannot spell the
        // member pointer at the call site.
        template <auto Method>
        void memberThunk(void* ctx) {
            using C = typename MemberClass<decltype(Method)>::type;

            (static_cast<C*>(ctx)->*Method)();
        }
    }

    // `cx::actionOf<&Class::peer>(object)`: same Action, no static slots and no
    // capacity limit, so one binding per list row is fine.
    template <auto Method, typename T>
    Action actionOf(T* object) noexcept {
        STD_INSIST(object != nullptr);

        using C = typename prop_detail::MemberClass<decltype(Method)>::type;

        return Action{&prop_detail::memberThunk<Method>, static_cast<C*>(object)};
    }
}

// A plain value property: `T Name_`, `setName(T)`, `T Name() const`.
#define CX_PROP(T, Name)            \
    T Name##_{};                    \
    void set##Name(T value) {       \
        if (Name##_ == value) {     \
            return;                 \
        }                           \
        Name##_ = stl::move(value); \
        propChanged();              \
    }                               \
    T Name() const {                \
        return Name##_;             \
    }

// A text property: `cx::StringView Name_`, `setName(cx::StringView)`,
// `cx::StringView Name() const`. A view, not a copy: the widget holds no text of
// its own, and the caller keeps the bytes alive -- a literal, or intern them in
// the pool that owns the view tree (ObjPool::intern). Editable text does not use
// this macro: TextArea and String keep their own inline storage, because typing
// would otherwise allocate on every keystroke.
#define CX_PROP_TEXT(Name)                 \
    cx::StringView Name##_{};              \
    void set##Name(cx::StringView value) { \
        if (Name##_ == value) {            \
            return;                        \
        }                                  \
        Name##_ = value;                   \
        propChanged();                     \
    }                                      \
    cx::StringView Name() const {          \
        return Name##_;                    \
    }

// A Mem binding: `cx::Mem<T>* Name_`, `bindName(cx::Mem<T>*)`,
// `cx::Mem<T>* NameMem() const`. Null until bound. Type safety comes from the
// signature: binding a Mem of another type does not compile.
#define CX_PROP_MEM(T, Name)           \
    cx::Mem<T>* Name##_ = nullptr;     \
    void bind##Name(cx::Mem<T>* mem) { \
        Name##_ = mem;                 \
    }                                  \
    cx::Mem<T>* Name##Mem() const {    \
        return Name##_;                \
    }

// An Action binding: `cx::Action Name_`, `setName(cx::Action)`,
// `void invokeName() const`. Invoking an unbound action is a no-op.
#define CX_PROP_ACTION(Name)            \
    cx::Action Name##_{};               \
    void set##Name(cx::Action action) { \
        Name##_ = action;               \
    }                                   \
    void invoke##Name() const {         \
        if (!Name##_.empty()) {         \
            Name##_.run();              \
        }                               \
    }
