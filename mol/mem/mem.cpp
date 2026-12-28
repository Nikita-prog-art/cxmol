#include "mem.h"

#include <std/dbg/insist.h>
#include <std/dbg/panic.h>

#include <cstddef>
#include <cstdlib>

using namespace stl;

namespace cx {
    void memDeadNode(const u8* what, u32 line, const u8* file) noexcept {
        stl::panic(what, line, file);
        std::abort();
    }

    // Dead pool arenas are quarantined instead of being freed: a Mem handle
    // that outlives its pool must stay safely inspectable (valid(), status(),
    // unlisten(), and the hard errors on get/set/listen). The arena is released
    // when the process exits, so the quarantine is bounded by the number of
    // pools, not by frames.
    namespace {
        struct DeadArena {
            DeadArena(ObjPool::Ref arena, DeadArena* next);

            ObjPool::Ref arena;
            DeadArena* next;
        };

        // The quarantine list itself lives in an arena of its own: its nodes hold
        // the refs that keep dead pools alive, so no pool it manages could own it.
        // That arena is released when the graveyard goes, which destroys the nodes
        // and with them the pools they were holding.
        struct ArenaGraveyard {
            ObjPool::Ref nodes;
            DeadArena* head = nullptr;

            ArenaGraveyard();

            void bury(ObjPool::Ref arena);
        };

        struct FlagGuard {
            bool& flag;

            explicit FlagGuard(bool& f) noexcept;
            ~FlagGuard() noexcept;

            FlagGuard(const FlagGuard&) = delete;
            FlagGuard& operator=(const FlagGuard&) = delete;
        };

        static ArenaGraveyard& graveyard() {
            static ArenaGraveyard instance;
            return instance;
        }
    }

    DeadArena::DeadArena(ObjPool::Ref arena, DeadArena* next)
        : arena(stl::move(arena))
        , next(next)
    {
    }

    ArenaGraveyard::ArenaGraveyard()
        : nodes(ObjPool::fromMemory())
    {
    }

    void ArenaGraveyard::bury(ObjPool::Ref arena) {
        head = nodes.mutPtr()->make<DeadArena>(stl::move(arena), head);
    }

    FlagGuard::FlagGuard(bool& f) noexcept
        : flag(f)
    {
        flag = true;
    }

    FlagGuard::~FlagGuard() noexcept {
        flag = false;
    }

    Pool::Pool()
        : arena_(ObjPool::fromMemory())
    {
    }

    Pool::~Pool() {
        for (MemBase* node = nodes_; node; node = node->poolNext_) {
            node->dead_ = true;
            node->computing_ = false;
            node->dropSubscriptions();
            node->inputs_ = nullptr;
            node->dependents_ = nullptr;
            node->propNext_ = nullptr;
            node->destroyValues();
        }
        nodes_ = nullptr;
        active_ = nullptr;
        graveyard().bury(arena_);
    }

    void* Pool::allocate(size_t size, size_t align) {
        ++allocations_;
        allocatedBytes_ += size;
        if (align > alignof(std::max_align_t)) {
            return arena_->allocateOverAligned(size, align);
        }
        return arena_->allocate(size);
    }

    void Pool::fatal(StringView what) {
        if (fatalHandler_) {
            fatalHandler_(fatalCtx_, what);
        }

        // The handler had its chance to trap the error; a fatal mem error that
        // nobody handled is a bug in the graph, and continuing would hand out a
        // value nobody can trust.
        panic(what.data(), u32(__LINE__), u8"mol/mem/mem.cpp");
        std::abort();
    }

    void Pool::finalize() {
        finalized_ = true;
        for (MemBase* node = nodes_; node; node = node->poolNext_) {
            node->finalize();
        }
    }

    void Pool::link(MemBase* from, MemBase* to) {
        for (MemEdge* edge = to->inputs_; edge; edge = edge->nextIn) {
            if (edge->from == from) {
                edge->stamp = to->computeStamp_;
                return;
            }
        }
        MemEdge* edge = takeEdge();
        edge->from = from;
        edge->to = to;
        edge->version = from->version_;
        edge->stamp = to->computeStamp_;
        edge->nextIn = to->inputs_;
        to->inputs_ = edge;
        edge->nextOut = from->dependents_;
        from->dependents_ = edge;
    }

    MemEdge* Pool::takeEdge() {
        if (freeEdges_) {
            MemEdge* edge = freeEdges_;
            freeEdges_ = edge->nextOut;
            return edge;
        }
        void* storage = allocate(sizeof(MemEdge), alignof(MemEdge));
        return ::new (storage) MemEdge{};
    }

    void Pool::recycleEdge(MemEdge* edge) noexcept {
        edge->nextOut = freeEdges_;
        freeEdges_ = edge;
    }

    MemSub* Pool::takeSub() {
        if (freeSubs_) {
            MemSub* sub = freeSubs_;
            freeSubs_ = sub->next;
            return sub;
        }
        void* storage = allocate(sizeof(MemSub), alignof(MemSub));
        return ::new (storage) MemSub{};
    }

    void Pool::recycleSub(MemSub* sub) noexcept {
        if (notifyDepth_ > 0) {
            // A notification may still hold a pointer into the list; recycle
            // once the outermost notify() finishes.
            sub->deadNext = deadSubs_;
            deadSubs_ = sub;
            return;
        }
        sub->next = freeSubs_;
        freeSubs_ = sub;
    }

    void Pool::sweepSubs() noexcept {
        while (deadSubs_) {
            MemSub* sub = deadSubs_;
            deadSubs_ = sub->deadNext;
            sub->next = freeSubs_;
            freeSubs_ = sub;
        }
    }

    MemBase::MemBase(Pool& pool, bool atom) noexcept
        : pool_(&pool)
        , status_(pool.finalized_ ? MemStatus::Final : MemStatus::Stale)
        , atom_(atom)
        , frozen_(pool.finalized_)
    {
        poolNext_ = pool.nodes_;
        pool.nodes_ = this;
    }

    MemBase::~MemBase() {
    }

    void MemBase::fail(StringView what) const {
        pool_->fatal(what);
    }

    void MemBase::checkWritable() const {
        if (dead_) {
            // The pool (and its fatal handler) may be gone; a dead node is an
            // unconditional hard error, not a policy decision.
            memDeadNode(u8"mem: set() of a node whose pool is gone", __LINE__, u8"mol/mem/mem.cpp");
        }
        if (computing_) {
            fail(u8"mem: write to a node while it computes");
        }
        if (frozen_ || status_ == MemStatus::Final) {
            fail(u8"mem: write to a final node");
        }
    }

    void MemBase::noteRead() {
        if (dead_) {
            memDeadNode(u8"mem: read of a node whose pool is gone", __LINE__, u8"mol/mem/mem.cpp");
        }
        if (computing_) {
            fail(u8"mem: dependency cycle");
        }
        if (pool_->active_ && pool_->notifyDepth_ == 0 && pool_->active_ != this) {
            // This node is an input of the node that is currently computing.
            pool_->link(this, pool_->active_);
        }
    }

    void MemBase::beginCompute() {
        if (dead_) {
            memDeadNode(u8"mem: recompute of a node whose pool is gone", __LINE__, u8"mol/mem/mem.cpp");
        }
        if (computing_) {
            fail(u8"mem: dependency cycle");
        }
        computing_ = true;
        invalidatedDuringCompute_ = false;
        savedActive_ = pool_->active_;
        pool_->active_ = this;
        ++computeStamp_;
    }

    void MemBase::endCompute(bool success) noexcept {
        MemEdge** slot = &inputs_;
        while (*slot) {
            MemEdge* edge = *slot;
            if (edge->stamp != computeStamp_) {
                *slot = edge->nextIn;
                MemEdge** back = &edge->from->dependents_;
                while (*back) {
                    if (*back == edge) {
                        *back = edge->nextOut;
                        break;
                    }
                    back = &(*back)->nextOut;
                }
                pool_->recycleEdge(edge);
            } else {
                if (success) {
                    edge->version = edge->from->version_;
                }
                slot = &edge->nextIn;
            }
        }
        pool_->active_ = savedActive_;
        computing_ = false;
    }

    void MemBase::noteFirstValue() noexcept {
        hasValue_ = true;
        status_ = (frozen_ || pool_->finalized_) ? MemStatus::Final : MemStatus::Fresh;
    }

    void MemBase::noteValueSame() noexcept {
        status_ = (frozen_ || pool_->finalized_) ? MemStatus::Final : MemStatus::Fresh;
    }

    void MemBase::noteValueChanged() {
        hasValue_ = true;
        ++version_;
        status_ = (frozen_ || pool_->finalized_) ? MemStatus::Final : MemStatus::Fresh;
        propagate();
        notify();
    }

    void MemBase::ensureFresh() {
        if (dead_) {
            memDeadNode(u8"mem: get() of a node whose pool is gone", __LINE__, u8"mol/mem/mem.cpp");
        }
        if (computing_) {
            fail(u8"mem: dependency cycle");
        }
        if (validating_) {
            fail(u8"mem: dependency cycle");
        }
        if (!hasValue_) {
            recompute();
            return;
        }
        if (frozen_ || status_ == MemStatus::Final) {
            return;
        }
        if (atom_) {
            noteValueSame();
            return;
        }
        if (status_ == MemStatus::Stale) {
            recompute();
            return;
        }
        {
            FlagGuard guard(validating_);
            for (MemEdge* edge = inputs_; edge; edge = edge->nextIn) {
                edge->from->ensureFresh();
            }
        }
        if (status_ == MemStatus::Stale) {
            recompute();
            return;
        }
        for (MemEdge* edge = inputs_; edge; edge = edge->nextIn) {
            if (edge->version != edge->from->version_) {
                recompute();
                return;
            }
        }
        noteValueSame();
    }

    void MemBase::propagate() {
        const u64 stamp = pool_->nextStamp();
        MemBase* queue = nullptr;
        for (MemEdge* edge = dependents_; edge; edge = edge->nextOut) {
            MemBase* dependent = edge->to;
            if (dependent->frozen_ || dependent->propStamp_ == stamp) {
                continue;
            }
            if (dependent->computing_) {
                dependent->invalidatedDuringCompute_ = true;
            }
            dependent->propStamp_ = stamp;
            if (dependent->status_ != MemStatus::Stale) {
                dependent->status_ = MemStatus::Stale;
            }
            dependent->propNext_ = queue;
            queue = dependent;
        }
        while (queue) {
            MemBase* node = queue;
            queue = node->propNext_;
            for (MemEdge* edge = node->dependents_; edge; edge = edge->nextOut) {
                MemBase* dependent = edge->to;
                if (dependent->frozen_ || dependent->propStamp_ == stamp) {
                    continue;
                }
                if (dependent->computing_) {
                    dependent->invalidatedDuringCompute_ = true;
                }
                dependent->propStamp_ = stamp;
                if (dependent->status_ != MemStatus::Stale) {
                    dependent->status_ = MemStatus::Doubt;
                }
                dependent->propNext_ = queue;
                queue = dependent;
            }
        }
    }

    void MemBase::notify() {
        if (!subs_) {
            return;
        }
        ++pool_->notifyDepth_;
        for (MemSub* sub = subs_; sub;) {
            MemSub* next = sub->next;
            if (!sub->dead) {
                sub->fn(sub->ctx);
            }
            sub = next;
        }
        --pool_->notifyDepth_;
        if (pool_->notifyDepth_ == 0) {
            pool_->sweepSubs();
        }
    }

    void MemBase::dropSubscriptions() noexcept {
        MemSub* sub = subs_;
        subs_ = nullptr;
        while (sub) {
            MemSub* next = sub->next;
            sub->dead = true;
            pool_->recycleSub(sub);
            sub = next;
        }
    }

    MemSubscription MemBase::listen(MemListener fn, void* ctx) {
        if (dead_ || frozen_ || status_ == MemStatus::Final) {
            // Nothing will ever change again, so a subscription is pointless.
            return noSubscription;
        }
        if (!fn) {
            return noSubscription;
        }
        MemSub* sub = pool_->takeSub();
        sub->fn = fn;
        sub->ctx = ctx;
        sub->id = pool_->nextSubId_++;
        sub->dead = false;
        sub->next = subs_;
        sub->deadNext = nullptr;
        subs_ = sub;
        return sub->id;
    }

    bool MemBase::unlisten(MemSubscription id) {
        if (id == noSubscription || dead_) {
            return false;
        }
        MemSub* prev = nullptr;
        MemSub* sub = subs_;
        while (sub) {
            if (sub->id == id) {
                if (prev) {
                    prev->next = sub->next;
                } else {
                    subs_ = sub->next;
                }
                sub->dead = true;
                pool_->recycleSub(sub);
                return true;
            }
            prev = sub;
            sub = sub->next;
        }
        return false;
    }

    void MemBase::invalidate() {
        if (dead_) {
            memDeadNode(u8"mem: invalidate() of a node whose pool is gone", __LINE__, u8"mol/mem/mem.cpp");
        }
        if (frozen_ || status_ == MemStatus::Final) {
            return;
        }
        if (atom_) {
            return;
        }
        status_ = MemStatus::Stale;
        propagate();
    }

    void MemBase::finalize() {
        if (dead_) {
            memDeadNode(u8"mem: finalize() of a node whose pool is gone", __LINE__, u8"mol/mem/mem.cpp");
        }
        frozen_ = true;
        status_ = MemStatus::Final;
        dropSubscriptions();
    }
}
