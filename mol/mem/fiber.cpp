#include "fiber.h"

#include <std/dbg/insist.h>
#include <std/sys/plat.h>
#include <std/thr/context.h>
#include <std/thr/runable.h>

#include <cstddef>

using namespace stl;

namespace cx {
    namespace {
        // The fiber whose stack the current task runs on, null on a plain thread
        // stack. Fibers are not reentrant per thread in M0.
        static Fiber* currentFiber = nullptr;
    }

    struct Fiber::Impl: public Runable {
        Fiber* self = nullptr;
        Pool* pool = nullptr;
        u8* stack = nullptr;
        size_t stackBytes = 0;
        void (*task)(void*) = nullptr;
        void* taskCtx = nullptr;
        Context* caller = nullptr;
        Context* worker = nullptr;
        bool busy = false;
        bool done = false;

        void run() override;
    };

    void Fiber::Impl::run() {
        currentFiber = self;
        task(taskCtx);
        currentFiber = nullptr;
        busy = false;
        done = true;
        worker->switchTo(*caller);
    }

    Fiber::Fiber(Pool& pool, size_t stackSize)
        : impl_(nullptr)
    {
        STD_INSIST(stackSize >= minStackSize);
        STD_INSIST(stackSize <= maxStackSize);

        void* storage = pool.allocate(sizeof(Impl), alignof(Impl));
        impl_ = ::new (storage) Impl{};
        impl_->self = this;
        impl_->pool = &pool;
        impl_->stack = (u8*)pool.allocate(stackSize, alignof(std::max_align_t));
        impl_->stackBytes = stackSize;
    }

    Fiber::~Fiber() {
        // The stack and the Impl live in the pool's arena, which outlives them.
        impl_ = nullptr;
    }

    void Fiber::run(void (*task)(void*), void* ctx) {
        STD_INSIST(!impl_->busy);
        STD_INSIST(task != nullptr);

        impl_->task = task;
        impl_->taskCtx = ctx;
        impl_->busy = true;
        impl_->done = false;

        void* callerStorage = alloca(Context::implSize());
        void* workerStorage = alloca(Context::implSize());
        impl_->caller = Context::create(callerStorage);
        impl_->worker = Context::create(workerStorage, impl_->stack, impl_->stackBytes, *impl_);

        impl_->caller->switchTo(*impl_->worker);

        impl_->busy = false;
        impl_->caller = nullptr;
        impl_->worker = nullptr;
    }

    bool Fiber::busy() const noexcept {
        return impl_->busy;
    }

    bool Fiber::done() const noexcept {
        return impl_->done;
    }

    void* Fiber::stackBegin() const noexcept {
        return impl_->stack;
    }

    size_t Fiber::stackSize() const noexcept {
        return impl_->stackBytes;
    }

    Fiber* Fiber::current() noexcept {
        return currentFiber;
    }
}
