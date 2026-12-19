#pragma once

#include <std/sys/types.h>

namespace cx {
    // Non-memoized runnable: a plain function pointer plus an opaque context.
    // Every run() call executes the body; there is no caching, no equality check
    // and no dependency tracking. Action is the escape hatch for side effects
    // and is deliberately not a Mem. It is a small trivially copyable value and
    // never allocates.
    struct Action {
        using Fn = void (*)(void* ctx);
        // A runtime-bound member action carries its object and member pointer
        // inline. This replaces the old process-wide slot table: no static
        // state, no capacity limit, and the Action stays trivially copyable.
        using MemberFn = void (*)(void* object, const void* method);

        static constexpr u32 memberStorageAlign = 16;

        Fn fn = nullptr;
        void* ctx = nullptr;
        MemberFn memberFn = nullptr;
        void* object = nullptr;
        alignas(memberStorageAlign) u8 memberStorage[16]{};

        constexpr Action() noexcept = default;

        constexpr Action(Fn fn, void* ctx) noexcept
            : fn(fn)
            , ctx(ctx)
        {
        }

        constexpr bool empty() const noexcept {
            return fn == nullptr && memberFn == nullptr;
        }

        constexpr explicit operator bool() const noexcept {
            return !empty();
        }

        // Runs the body once. Calling a default-constructed Action is a
        // programming error and panics; guard with empty() when in doubt.
        void run() const;
    };

    // Wraps a callable lvalue in an Action. The callable must outlive every
    // Action that refers to it: no ownership is taken and nothing is copied
    // beyond the pointer. F is called as `f()`.
    template <typename F>
    constexpr Action makeAction(F& target) noexcept {
        const Action::Fn fn = [](void* p) {
            (*static_cast<F*>(p))();
        };
        return Action{fn, &target};
    }
}
