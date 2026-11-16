#pragma once

#include <mol/mem/mem.h>

namespace cx {
    // A task with its own stack. run() switches to a private 64-256 KiB stack,
    // executes the task to completion and switches back. Fibers are for work
    // that needs a stack (scripts, blocking calls), never for individual Mems:
    // the reactive engine recomputes on the caller's stack and allocates no
    // fiber per node.
    class Fiber {
    public:
        struct Impl;

        static constexpr size_t minStackSize = 64 * 1024;
        static constexpr size_t maxStackSize = 256 * 1024;
        static constexpr size_t defaultStackSize = 128 * 1024;

        explicit Fiber(Pool& pool, size_t stackSize = defaultStackSize);
        ~Fiber();
        Fiber(const Fiber&) = delete;
        Fiber& operator=(const Fiber&) = delete;

        // Runs the task on this fiber's stack and returns when it finishes.
        // Must not be called while the fiber is busy.
        void run(void (*task)(void* ctx), void* ctx);

        bool busy() const noexcept;
        bool done() const noexcept;

        // The fiber's stack range, for tests that assert a task really runs
        // there. The stack grows down from begin() + stackSize().
        void* stackBegin() const noexcept;
        size_t stackSize() const noexcept;

        // The fiber whose task is running on the current stack, or null on a
        // plain thread stack.
        static Fiber* current() noexcept;

    private:
        Impl* impl_;
    };
}
