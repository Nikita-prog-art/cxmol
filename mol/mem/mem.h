#pragma once

#include <std/dbg/insist.h>
#include <std/mem/obj_pool.h>
#include <std/str/view.h>
#include <std/sys/types.h>
#include <std/typ/support.h>

#include <new>

namespace cx {
    // A node's wire state:
    //   Stale - needs recomputation, a direct input changed;
    //   Doubt - a transitive input may have changed, validate before use;
    //   Fresh - current, may be invalidated later;
    //   Final - never changes again (constant or finalized pool), reads never
    //           recompute, invalidation is impossible.
    enum class MemStatus : u8 {
        Stale,
        Doubt,
        Fresh,
        Final,
    };

    // The equality customization point used by Mem<T>. The default calls
    // operator==; a type may instead provide `bool same(const T&, const T&)` in
    // its own namespace (ADL) or a Mem can be created with an explicit function.
    // Exactly one comparison happens per recomputation, and the comparison
    // decides whether dependents are invalidated.
    template <typename T>
    bool same(const T& left, const T& right) {
        return left == right;
    }

    using MemSubscription = u64;

    inline constexpr MemSubscription noSubscription = 0;

    // Called synchronously after a node's value actually changed.
    using MemListener = void (*)(void* ctx);

    // A pool-level fatal-error hook, installed by tests and embedders. The hook
    // runs first and may trap the error (a test uses setjmp); if it returns, the
    // pool aborts through stl::panic. Errors are never signalled by unwinding:
    // cxmol and the app are built without exceptions, and a broken dependency
    // graph is a programmer error, not a recoverable condition.
    using MemFatalHandler = void (*)(void* ctx, stl::StringView what);

    // A node whose owning pool is gone cannot even report: its handler went with
    // the pool. Touching one aborts.
    [[noreturn]] void memDeadNode(const u8* what, u32 line, const u8* file) noexcept;

    class Pool;
    class MemBase;

    // A dependency edge: `from` is an input of `to`. Both lists are intrusive
    // and the storage is recycled, so a steady-state recomputation allocates
    // nothing.
    struct MemEdge {
        MemBase* from;
        MemBase* to;
        MemEdge* nextIn;
        MemEdge* nextOut;
        u64 version;
        u64 stamp;
    };

    // A change subscription. `id` is what unlisten() takes.
    struct MemSub {
        MemListener fn;
        void* ctx;
        MemSubscription id;
        MemSub* next;
        MemSub* deadNext;
        bool dead;
    };

    // Type-independent node header: DAG bookkeeping, status, version,
    // subscriptions. Mem<T> adds the value and the compute function.
    class MemBase {
        friend class Pool;

        template <typename T>
        friend class Mem;

    public:
        MemBase(const MemBase&) = delete;
        MemBase& operator=(const MemBase&) = delete;

        // The owning pool. A dead node's pool is already destroyed, so handing
        // out that reference would dangle: this is a hard error like get/set,
        // not a safe inspection accessor.
        Pool& pool() const {
            if (dead_) {
                memDeadNode(u8"mem: pool() of a node whose pool is gone", __LINE__, u8"mol/mem/mem.h");
            }
            return *pool_;
        }

        // False once the owning pool is destroyed. Every other accessor on a
        // dead node is either safe (status, version, unlisten) or a hard error
        // (get, set, listen, pool); none of them dereference the destroyed pool.
        bool valid() const noexcept {
            return !dead_;
        }

        MemStatus status() const noexcept {
            return status_;
        }

        // Number of times the value actually changed. The initial value (the
        // first computation or an atom's construction) is version zero.
        u64 version() const noexcept {
            return version_;
        }

        bool hasValue() const noexcept {
            return hasValue_;
        }

        // Subscribes to value changes. Returns noSubscription for a dead, final
        // or already Final node; keep the id for unlisten().
        MemSubscription listen(MemListener fn, void* ctx);
        bool unlisten(MemSubscription id);

        // Marks this node Stale and propagates Stale/Doubt downstream; the next
        // read recomputes. A no-op for atoms and Final nodes.
        void invalidate();

        // Makes this node Final: no recomputation, no invalidation, no
        // subscriptions. A node that never computed is computed by its first
        // read and stays Final afterwards.
        void finalize();

    protected:
        explicit MemBase(Pool& pool, bool atom) noexcept;
        virtual ~MemBase();

        // Brings this node up to date, computing or validating as needed.
        void ensureFresh();

        // Records this node as an input of the node currently computing, if any.
        void noteRead();

        // Compute protocol for Mem<T>::recompute.
        void beginCompute();
        void endCompute(bool success) noexcept;
        void noteFirstValue() noexcept;
        void noteValueChanged();
        void noteValueSame() noexcept;

        bool invalidatedDuringCompute() const noexcept {
            return invalidatedDuringCompute_;
        }

        void checkWritable() const;

        [[noreturn]] void fail(stl::StringView what) const;

        virtual void recompute() = 0;
        virtual void destroyValues() noexcept = 0;

    private:
        void propagate();
        void notify();
        void dropSubscriptions() noexcept;

        Pool* pool_;
        MemBase* poolNext_ = nullptr;
        MemEdge* inputs_ = nullptr;
        MemEdge* dependents_ = nullptr;
        MemSub* subs_ = nullptr;
        MemBase* savedActive_ = nullptr;
        MemBase* propNext_ = nullptr;
        u64 version_ = 0;
        u64 computeStamp_ = 0;
        u64 propStamp_ = 0;
        MemStatus status_;
        bool atom_ = false;
        bool hasValue_ = false;
        bool computing_ = false;
        bool validating_ = false;
        bool invalidatedDuringCompute_ = false;
        bool frozen_ = false;
        bool dead_ = false;
    };

    // A value node. Created and owned by a Pool:
    //
    //     auto* count = pool.atom<int>(0);
    //     auto* label = pool.make<int>([](void* ctx) {
    //         return ((cx::Mem<int>*)ctx)->value() * 2;
    //     }, count);
    //
    // `label` is computed on its first read and recomputed after `count`
    // changes. Mem<T> is lazy, deduplicating, and stops propagation when the
    // recomputed value compares equal through same().
    template <typename T>
    class Mem: public MemBase {
        friend class Pool;

    public:
        using Compute = T (*)(void* ctx);
        using Same = bool (*)(const T&, const T&);

        const T& get() {
            this->noteRead();
            this->ensureFresh();
            return *valueRef();
        }

        const T& value() {
            return get();
        }

        // Replaces the value immediately. Equal values do not bump the version
        // and do not invalidate dependents.
        void set(T next);

    private:
        Mem(Pool& pool, Compute compute, void* ctx, Same equal);
        Mem(Pool& pool, T initial) noexcept;
        ~Mem() override;

        void recompute() override;
        void destroyValues() noexcept override;

        T* valueRef() noexcept {
            return std::launder(reinterpret_cast<T*>(value_));
        }

        T* scratchRef() noexcept {
            return std::launder(reinterpret_cast<T*>(scratch_));
        }

        bool sameOnce(const T& left, const T& right) {
            if (equal_) {
                return equal_(left, right);
            }
            return same(left, right);
        }

        void destroyValue() noexcept {
            if (this->hasValue_) {
                valueRef()->~T();
                this->hasValue_ = false;
            }
        }

        void destroyScratch() noexcept {
            if (scratchLive_) {
                scratchRef()->~T();
                scratchLive_ = false;
            }
        }

        Compute compute_;
        void* ctx_;
        Same equal_;
        alignas(T) u8 value_[sizeof(T)];
        alignas(T) u8 scratch_[sizeof(T)];
        bool scratchLive_ = false;
    };

    // Owns nodes, dependency edges and subscriptions. Destroying the pool
    // marks every node dead, removes every subscription and destroys the
    // values; node storage is quarantined so handles stay safely inspectable
    // (see the module notes in mem.cpp).
    class Pool {
        friend class MemBase;
        friend class Fiber;

        template <typename T>
        friend class Mem;

    public:
        Pool();
        ~Pool();
        Pool(const Pool&) = delete;
        Pool& operator=(const Pool&) = delete;

        template <typename T>
        Mem<T>* make(typename Mem<T>::Compute compute, void* ctx, typename Mem<T>::Same equal = nullptr) {
            void* storage = allocate(sizeof(Mem<T>), alignof(Mem<T>));
            return ::new (storage) Mem<T>(*this, compute, ctx, equal);
        }

        template <typename T>
        Mem<T>* atom(T initial) {
            void* storage = allocate(sizeof(Mem<T>), alignof(Mem<T>));
            return ::new (storage) Mem<T>(*this, stl::move(initial));
        }

        // Number of arena allocation requests (nodes, edges, subscriptions,
        // fiber stacks). A steady-state frame must not increase it.
        u64 allocations() const noexcept {
            return allocations_;
        }

        // Bytes requested from the arena, for tests that assert the reactive
        // engine does not reserve per-node stacks.
        u64 allocatedBytes() const noexcept {
            return allocatedBytes_;
        }

        bool finalized() const noexcept {
            return finalized_;
        }

        // Makes every node Final and drops every subscription.
        void finalize();

        void setFatalHandler(MemFatalHandler fn, void* ctx) noexcept {
            fatalHandler_ = fn;
            fatalCtx_ = ctx;
        }

    private:
        void* allocate(size_t size, size_t align);
        [[noreturn]] void fatal(stl::StringView what);

        u64 nextStamp() noexcept {
            return ++stamps_;
        }

        void link(MemBase* from, MemBase* to);
        MemEdge* takeEdge();
        void recycleEdge(MemEdge* edge) noexcept;
        MemSub* takeSub();
        void recycleSub(MemSub* sub) noexcept;
        void sweepSubs() noexcept;

        stl::ObjPool::Ref arena_;
        MemBase* nodes_ = nullptr;
        MemBase* active_ = nullptr;
        MemEdge* freeEdges_ = nullptr;
        MemSub* freeSubs_ = nullptr;
        MemSub* deadSubs_ = nullptr;
        MemFatalHandler fatalHandler_ = nullptr;
        void* fatalCtx_ = nullptr;
        u64 allocations_ = 0;
        u64 allocatedBytes_ = 0;
        u64 stamps_ = 0;
        u64 nextSubId_ = 1;
        i32 notifyDepth_ = 0;
        bool finalized_ = false;
    };

    template <typename T>
    Mem<T>::Mem(Pool& pool, Compute compute, void* ctx, Same equal)
        : MemBase(pool, false)
        , compute_(compute)
        , ctx_(ctx)
        , equal_(equal)
    {
        STD_INSIST(compute != nullptr);
    }

    template <typename T>
    Mem<T>::Mem(Pool& pool, T initial) noexcept
        : MemBase(pool, true)
        , compute_(nullptr)
        , ctx_(nullptr)
        , equal_(nullptr)
    {
        ::new (static_cast<void*>(value_)) T(stl::move(initial));
        this->noteFirstValue();
    }

    template <typename T>
    Mem<T>::~Mem() {
        destroyValues();
    }

    template <typename T>
    void Mem<T>::set(T next) {
        this->checkWritable();
        const bool had = this->hasValue_;
        if (had && sameOnce(*valueRef(), next)) {
            this->noteValueSame();
            return;
        }
        destroyValue();
        ::new (static_cast<void*>(value_)) T(stl::move(next));
        if (had) {
            this->noteValueChanged();
        } else {
            this->noteFirstValue();
        }
    }

    template <typename T>
    void Mem<T>::recompute() {
        for (u32 attempt = 0;; ++attempt) {
            const bool had = this->hasValue_;
            bool changed = false;
            this->beginCompute();
            ::new (static_cast<void*>(scratch_)) T(compute_(ctx_));
            scratchLive_ = true;
            changed = !had || !sameOnce(*valueRef(), *scratchRef());
            if (this->invalidatedDuringCompute()) {
                // A reentrant side effect invalidated this node while it
                // computed. Try again with the settled inputs; a value that
                // never stabilizes is a hard error, not a silently wrong value.
                destroyScratch();
                this->endCompute(false);
                if (attempt >= 7) {
                    this->fail(u8"mem: value did not stabilize while recomputing");
                }
                continue;
            }
            this->endCompute(true);
            if (!changed) {
                destroyScratch();
                this->noteValueSame();
                return;
            }
            destroyValue();
            ::new (static_cast<void*>(value_)) T(stl::move(*scratchRef()));
            destroyScratch();
            if (had) {
                this->noteValueChanged();
            } else {
                this->noteFirstValue();
            }
            return;
        }
    }

    template <typename T>
    void Mem<T>::destroyValues() noexcept {
        destroyScratch();
        destroyValue();
    }
}
