#include <mol/mem/mem.h>

#include <std/tst/ut.h>

#include <setjmp.h>

using namespace stl;

namespace {
    // A fatal mem error is fatal: without a handler the pool aborts. Tests trap
    // it instead, so the state the pool was left in can be inspected. Nothing
    // between the trap and the failure owns anything, which is what makes the
    // longjmp safe here and only here.
    struct FatalTrap {
        jmp_buf env = {};
        int hits = 0;

        static void onFatal(void* ctx, StringView) {
            auto* self = (FatalTrap*)ctx;

            ++self->hits;
            ::longjmp(self->env, 1);
        }

        void install(cx::Pool& pool) {
            pool.setFatalHandler(&FatalTrap::onFatal, this);
        }

        template <typename F>
        bool capture(F&& call) {
            if (::setjmp(env) == 0) {
                call();

                return false;
            }

            return true;
        }
    };

    struct HitCounter {
        int hits = 0;

        static void onHit(void* ctx) {
            ++((HitCounter*)ctx)->hits;
        }

        static void onFatal(void* ctx, StringView) {
            ++((HitCounter*)ctx)->hits;
        }
    };

    struct Doubling {
        cx::Mem<int>* source = nullptr;
        int calls = 0;

        static int compute(void* ctx) {
            auto& self = *(Doubling*)ctx;
            ++self.calls;
            return self.source->value() * 2;
        }
    };

    struct Reading {
        cx::Mem<int>* input = nullptr;
        int calls = 0;

        static int compute(void* ctx) {
            auto& self = *(Reading*)ctx;
            ++self.calls;
            return self.input->value();
        }
    };

    struct Halving {
        cx::Mem<int>* input = nullptr;
        int calls = 0;

        static int compute(void* ctx) {
            auto& self = *(Halving*)ctx;
            ++self.calls;
            return self.input->value() / 2;
        }
    };

    struct Gating {
        cx::Mem<int>* input = nullptr;
        int calls = 0;

        static int compute(void* ctx) {
            auto& self = *(Gating*)ctx;
            ++self.calls;
            return self.input->value() > 0 ? 1 : 0;
        }
    };

    struct Sum {
        cx::Mem<int>* left = nullptr;
        cx::Mem<int>* right = nullptr;
        int calls = 0;

        static int compute(void* ctx) {
            auto& self = *(Sum*)ctx;
            ++self.calls;
            return self.left->value() + self.right->value();
        }
    };

    struct Tick {
        int v = 0;
    };

    static int tickComparisons = 0;

    static bool operator==(const Tick& left, const Tick& right) {
        ++tickComparisons;
        return left.v == right.v;
    }

    struct TickBump {
        cx::Mem<Tick>* input = nullptr;
        int calls = 0;

        static Tick compute(void* ctx) {
            auto& self = *(TickBump*)ctx;
            ++self.calls;
            return Tick{self.input->value().v + 1};
        }
    };

    static bool explicitSame(const int&, const int&) {
        ++tickComparisons;
        return true;
    }

    struct SelfCycle {
        cx::Mem<int>* self = nullptr;
        int calls = 0;

        static int compute(void* ctx) {
            auto& s = *(SelfCycle*)ctx;
            ++s.calls;
            return s.self->value() + 1;
        }
    };

    struct TwoCycle {
        cx::Mem<int>* a = nullptr;
        cx::Mem<int>* b = nullptr;
        int calls = 0;

        static int computeA(void* ctx) {
            auto& s = *(TwoCycle*)ctx;
            ++s.calls;
            return s.b->value() + 1;
        }

        static int computeB(void* ctx) {
            auto& s = *(TwoCycle*)ctx;
            ++s.calls;
            return s.a->value() + 1;
        }
    };

    struct ReentrantRead {
        cx::Mem<int>* other = nullptr;
        int reads = 0;
        int seen = -1;

        static void onHit(void* ctx) {
            auto& self = *(ReentrantRead*)ctx;
            ++self.reads;
            self.seen = self.other->value();
        }
    };

    struct ChainSet {
        cx::Mem<int>* target = nullptr;
        int fired = 0;

        static void onHit(void* ctx) {
            auto& self = *(ChainSet*)ctx;
            ++self.fired;
            self.target->set(self.fired);
        }
    };

    struct SideEffect {
        cx::Mem<int>* input = nullptr;
        cx::Mem<int>* side = nullptr;
        int calls = 0;

        static int compute(void* ctx) {
            auto& self = *(SideEffect*)ctx;
            ++self.calls;
            const int v = self.input->value();
            self.side->set(v * 10);
            return v;
        }
    };

    struct SideEffectProbe {
        cx::Mem<int>* probe = nullptr;
        int hits = 0;

        static void onHit(void* ctx) {
            auto& self = *(SideEffectProbe*)ctx;
            ++self.hits;
            (void)self.probe->value();
        }
    };
}

namespace {
    namespace custom {
        struct Mod {
            int v = 0;
        };

        static int sameCalls = 0;

        // The per-type equality customization point: found by ADL from Mem<Mod>.
        static bool same(const Mod& left, const Mod& right) {
            ++sameCalls;
            return (left.v % 10) == (right.v % 10);
        }

        struct Bump {
            cx::Mem<Mod>* input = nullptr;
            int calls = 0;

            static Mod compute(void* ctx) {
                auto& self = *(Bump*)ctx;
                ++self.calls;
                return Mod{self.input->value().v + 1};
            }
        };
    }
}

STD_TEST_SUITE(Mem) {
    STD_TEST(AtomSetAndVersion) {
        cx::Pool pool;
        auto* atom = pool.atom<int>(5);
        STD_INSIST(atom->valid());
        STD_INSIST(atom->hasValue());
        STD_INSIST(atom->get() == 5);
        STD_INSIST(atom->status() == cx::MemStatus::Fresh);
        STD_INSIST(atom->version() == 0);

        atom->set(7);
        STD_INSIST(atom->value() == 7);
        STD_INSIST(atom->version() == 1);

        atom->set(7);
        STD_INSIST(atom->version() == 1);
        STD_INSIST(atom->status() == cx::MemStatus::Fresh);

        // An atom has nothing to recompute: invalidation is a no-op.
        atom->invalidate();
        STD_INSIST(atom->get() == 7);
        STD_INSIST(atom->status() == cx::MemStatus::Fresh);
    }

    STD_TEST(ComputesOnlyWhenRead) {
        cx::Pool pool;
        auto* source = pool.atom<int>(2);
        Doubling doubling{source, 0};
        auto* twice = pool.make<int>(&Doubling::compute, &doubling);

        STD_INSIST(doubling.calls == 0);
        STD_INSIST(!twice->hasValue());
        STD_INSIST(twice->status() == cx::MemStatus::Stale);

        source->set(3);
        STD_INSIST(doubling.calls == 0);

        STD_INSIST(twice->get() == 6);
        STD_INSIST(doubling.calls == 1);
        STD_INSIST(twice->status() == cx::MemStatus::Fresh);

        STD_INSIST(twice->get() == 6);
        STD_INSIST(twice->version() == 0);
        STD_INSIST(doubling.calls == 1);
    }

    STD_TEST(RecomputesAfterChange) {
        cx::Pool pool;
        auto* source = pool.atom<int>(1);
        Doubling doubling{source, 0};
        auto* twice = pool.make<int>(&Doubling::compute, &doubling);

        STD_INSIST(twice->get() == 2);
        STD_INSIST(doubling.calls == 1);

        source->set(4);
        STD_INSIST(twice->status() == cx::MemStatus::Stale);
        STD_INSIST(twice->get() == 8);
        STD_INSIST(doubling.calls == 2);
        STD_INSIST(twice->version() == 1);

        // An equal source value stops propagation: nothing to recompute.
        source->set(4);
        STD_INSIST(twice->status() == cx::MemStatus::Fresh);
        STD_INSIST(twice->get() == 8);
        STD_INSIST(doubling.calls == 2);
    }

    STD_TEST(OneRecomputeServesAllReaders) {
        cx::Pool pool;
        auto* base = pool.atom<int>(1);
        Doubling shared{base, 0};
        auto* twice = pool.make<int>(&Doubling::compute, &shared);
        Reading first{twice, 0};
        Reading second{twice, 0};
        auto* firstReader = pool.make<int>(&Reading::compute, &first);
        auto* secondReader = pool.make<int>(&Reading::compute, &second);

        STD_INSIST(firstReader->get() == 2);
        STD_INSIST(shared.calls == 1);
        STD_INSIST(secondReader->get() == 2);
        STD_INSIST(shared.calls == 1);

        base->set(3);
        STD_INSIST(twice->status() == cx::MemStatus::Stale);
        STD_INSIST(firstReader->status() == cx::MemStatus::Doubt);
        STD_INSIST(secondReader->status() == cx::MemStatus::Doubt);

        STD_INSIST(firstReader->get() == 6);
        STD_INSIST(shared.calls == 2);
        STD_INSIST(first.calls == 2);
        STD_INSIST(secondReader->get() == 6);
        STD_INSIST(shared.calls == 2);
        STD_INSIST(second.calls == 2);
    }

    STD_TEST(EqualityStopsPropagation) {
        cx::Pool pool;
        auto* base = pool.atom<int>(2);
        Halving halving{base, 0};
        auto* half = pool.make<int>(&Halving::compute, &halving);
        Reading reader{half, 0};
        auto* pair = pool.make<int>(&Reading::compute, &reader);

        STD_INSIST(pair->get() == 1);
        STD_INSIST(halving.calls == 1);
        STD_INSIST(reader.calls == 1);

        // 3 / 2 == 2 / 2: half stays 1, so pair must not recompute.
        base->set(3);
        STD_INSIST(half->status() == cx::MemStatus::Stale);
        STD_INSIST(pair->status() == cx::MemStatus::Doubt);
        STD_INSIST(pair->get() == 1);
        STD_INSIST(halving.calls == 2);
        STD_INSIST(reader.calls == 1);
        STD_INSIST(half->status() == cx::MemStatus::Fresh);
        STD_INSIST(pair->status() == cx::MemStatus::Fresh);
        STD_INSIST(pair->version() == 0);

        // A real change propagates.
        base->set(4);
        STD_INSIST(pair->get() == 2);
        STD_INSIST(halving.calls == 3);
        STD_INSIST(reader.calls == 2);
        STD_INSIST(pair->version() == 1);
    }

    STD_TEST(SameIsCalledOncePerRecompute) {
        cx::Pool pool;
        tickComparisons = 0;
        auto* source = pool.atom<Tick>(Tick{1});
        TickBump bump{source, 0};
        auto* bumped = pool.make<Tick>(&TickBump::compute, &bump);

        STD_INSIST(bumped->get().v == 2);
        STD_INSIST(tickComparisons == 0);

        source->set(Tick{2}); // set compares once
        STD_INSIST(tickComparisons == 1);
        STD_INSIST(bumped->get().v == 3); // recompute compares once
        STD_INSIST(tickComparisons == 2);
        STD_INSIST(bumped->get().v == 3); // a fresh read never compares
        STD_INSIST(tickComparisons == 2);

        source->set(Tick{2}); // equal: one comparison, no propagation
        STD_INSIST(tickComparisons == 3);
        STD_INSIST(bumped->status() == cx::MemStatus::Fresh);
    }

    STD_TEST(ExplicitSameOverridesEquality) {
        cx::Pool pool;
        tickComparisons = 0;
        auto* source = pool.atom<int>(1);
        Doubling doubling{source, 0};
        auto* twice = pool.make<int>(&Doubling::compute, &doubling, &explicitSame);

        STD_INSIST(twice->get() == 2);
        source->set(2);
        STD_INSIST(twice->get() == 2); // recomputes to 4 but explicitSame says equal
        STD_INSIST(doubling.calls == 2);
        STD_INSIST(tickComparisons == 1);
        STD_INSIST(twice->version() == 0);
        STD_INSIST(twice->status() == cx::MemStatus::Fresh);
    }

    STD_TEST(CustomSameByAdlStopsPropagation) {
        cx::Pool pool;
        custom::sameCalls = 0;
        auto* source = pool.atom<custom::Mod>(custom::Mod{1});
        custom::Bump bump{source, 0};
        auto* bumped = pool.make<custom::Mod>(&custom::Bump::compute, &bump);

        STD_INSIST(bumped->get().v == 2);
        STD_INSIST(custom::sameCalls == 0);

        // 11 is "the same" as 1 modulo ten through custom::same.
        source->set(custom::Mod{11});
        STD_INSIST(custom::sameCalls == 1);
        STD_INSIST(source->version() == 0);
        STD_INSIST(bumped->status() == cx::MemStatus::Fresh);
        STD_INSIST(bumped->get().v == 2);
        STD_INSIST(bump.calls == 1);
    }

    STD_TEST(DoubtValidatesWithoutRecompute) {
        cx::Pool pool;
        auto* root = pool.atom<int>(1);
        Gating gate{root, 0};
        auto* gateMem = pool.make<int>(&Gating::compute, &gate);
        Reading reader{gateMem, 0};
        auto* tail = pool.make<int>(&Reading::compute, &reader);

        STD_INSIST(tail->get() == 1);
        STD_INSIST(gate.calls == 1);
        STD_INSIST(reader.calls == 1);

        // 2 > 0 is still 1: gate recomputes equal, so tail only validates.
        root->set(2);
        STD_INSIST(gateMem->status() == cx::MemStatus::Stale);
        STD_INSIST(tail->status() == cx::MemStatus::Doubt);
        STD_INSIST(tail->get() == 1);
        STD_INSIST(gate.calls == 2);
        STD_INSIST(reader.calls == 1);
        STD_INSIST(tail->status() == cx::MemStatus::Fresh);

        // 0 is a real change: validation discovers it and recomputes tail.
        root->set(0);
        STD_INSIST(tail->status() == cx::MemStatus::Doubt);
        STD_INSIST(tail->get() == 0);
        STD_INSIST(gate.calls == 3);
        STD_INSIST(reader.calls == 2);
    }

    STD_TEST(UnsubscribeStopsCallbacks) {
        cx::Pool pool;
        auto* source = pool.atom<int>(1);
        HitCounter hits;
        const auto first = source->listen(&HitCounter::onHit, &hits);
        STD_INSIST(first != cx::noSubscription);

        source->set(2);
        STD_INSIST(hits.hits == 1);

        STD_INSIST(source->unlisten(first));
        STD_INSIST(!source->unlisten(first));
        STD_INSIST(!source->unlisten(cx::noSubscription));

        source->set(3);
        STD_INSIST(hits.hits == 1);

        const auto second = source->listen(&HitCounter::onHit, &hits);
        STD_INSIST(second != cx::noSubscription);
        STD_INSIST(second != first);
        source->set(4);
        STD_INSIST(hits.hits == 2);
    }

    STD_TEST(DerivedListenerFiresOnlyOnChange) {
        cx::Pool pool;
        auto* base = pool.atom<int>(2);
        Halving halving{base, 0};
        auto* half = pool.make<int>(&Halving::compute, &halving);
        HitCounter hits;
        half->listen(&HitCounter::onHit, &hits);

        STD_INSIST(half->get() == 1);
        STD_INSIST(hits.hits == 0);

        base->set(3); // equal value: dependents are not invalidated
        STD_INSIST(half->status() == cx::MemStatus::Stale);
        STD_INSIST(half->get() == 1);
        STD_INSIST(hits.hits == 0);

        base->set(6);
        STD_INSIST(half->get() == 3);
        STD_INSIST(hits.hits == 1);
    }

    STD_TEST(ReentrantReadsFromListener) {
        cx::Pool pool;
        auto* watched = pool.atom<int>(1);
        auto* other = pool.atom<int>(10);
        ReentrantRead listener{other, 0, -1};
        watched->listen(&ReentrantRead::onHit, &listener);

        watched->set(2);
        STD_INSIST(listener.reads == 1);
        STD_INSIST(listener.seen == 10);
        STD_INSIST(other->version() == 0);
    }

    STD_TEST(ReentrantWritesFromListenerChain) {
        cx::Pool pool;
        auto* trigger = pool.atom<int>(1);
        auto* target = pool.atom<int>(0);
        ChainSet chain{target, 0};
        HitCounter hits;
        trigger->listen(&ChainSet::onHit, &chain);
        target->listen(&HitCounter::onHit, &hits);

        trigger->set(5);
        STD_INSIST(chain.fired == 1);
        STD_INSIST(target->value() == 1);
        STD_INSIST(hits.hits == 1);

        trigger->set(6);
        STD_INSIST(chain.fired == 2);
        STD_INSIST(target->value() == 2);
        STD_INSIST(hits.hits == 2);
    }

    STD_TEST(ReentrantWriteInsideCompute) {
        cx::Pool pool;
        auto* input = pool.atom<int>(1);
        auto* side = pool.atom<int>(0);
        auto* probe = pool.atom<int>(0);
        SideEffect effect{input, side, 0};
        auto* node = pool.make<int>(&SideEffect::compute, &effect);
        SideEffectProbe listener{probe, 0};
        side->listen(&SideEffectProbe::onHit, &listener);

        STD_INSIST(node->get() == 1);
        STD_INSIST(effect.calls == 1);
        STD_INSIST(side->value() == 10);
        STD_INSIST(listener.hits == 1);

        // The listener read probe while node() was computing; that is not a
        // dependency of node, so changing probe must not invalidate it.
        probe->set(1);
        STD_INSIST(node->status() == cx::MemStatus::Fresh);
        STD_INSIST(node->get() == 1);
        STD_INSIST(effect.calls == 1);
    }

    STD_TEST(DetectsSelfCycle) {
        cx::Pool pool;
        FatalTrap trap;
        trap.install(pool);
        SelfCycle cycle;
        auto* node = pool.make<int>(&SelfCycle::compute, &cycle);
        cycle.self = node;

        STD_INSIST(trap.capture([&] { (void)node->get(); }));
        STD_INSIST(trap.hits == 1);
        STD_INSIST(node->status() == cx::MemStatus::Stale);
        STD_INSIST(!node->hasValue());
    }

    STD_TEST(DetectsTwoNodeCycle) {
        cx::Pool pool;
        FatalTrap trap;
        trap.install(pool);
        TwoCycle cycle;
        auto* a = pool.make<int>(&TwoCycle::computeA, &cycle);
        auto* b = pool.make<int>(&TwoCycle::computeB, &cycle);
        cycle.a = a;
        cycle.b = b;

        STD_INSIST(trap.capture([&] { (void)a->get(); }));
        STD_INSIST(trap.hits == 1);
        STD_INSIST(a->status() == cx::MemStatus::Stale);
        STD_INSIST(!a->hasValue());

        // A retry fails the same way: no hang, no silently wrong value.
        STD_INSIST(trap.capture([&] { (void)a->get(); }));
        STD_INSIST(trap.hits == 2);
        STD_INSIST(!a->hasValue());
    }

    STD_TEST(PoolDeathDropsSubscriptions) {
        cx::Mem<int>* atom = nullptr;
        cx::Mem<int>* derived = nullptr;
        cx::MemSubscription subscription = cx::noSubscription;
        HitCounter hits;
        Reading reader;
        int derivedCalls = 0;
        {
            cx::Pool pool;
            atom = pool.atom<int>(1);
            reader.input = atom;
            derived = pool.make<int>(&Reading::compute, &reader);
            (void)derived->get();
            derivedCalls = reader.calls;
            subscription = atom->listen(&HitCounter::onHit, &hits);
            atom->set(2);
            STD_INSIST(hits.hits == 1);
            STD_INSIST(derived->status() == cx::MemStatus::Stale);
        }

        STD_INSIST(atom->valid() == false);
        STD_INSIST(derived->valid() == false);
        STD_INSIST(atom->listen(&HitCounter::onHit, &hits) == cx::noSubscription);
        STD_INSIST(atom->unlisten(subscription) == false);
        STD_INSIST(hits.hits == 1);

        // A dead node has no pool left to report to, so touching one aborts
        // through memDeadNode rather than returning a value; only the safe
        // accessors above are exercised here.
        STD_INSIST(reader.calls == derivedCalls);
    }

    STD_TEST(DeadNodeDoesNotHandOutItsPool) {
        cx::Mem<int>* node = nullptr;

        {
            cx::Pool pool;
            node = pool.atom<int>(1);
            STD_INSIST(node->valid());
            STD_INSIST(&node->pool() == &pool);
        }

        STD_INSIST(!node->valid());

        // The Pool object is gone; a reference to it would dangle, so pool()
        // aborts through memDeadNode instead of handing out destroyed storage.
        // There is no handler left to trap it, so the check is structural.
    }

    STD_TEST(AllocationCounterIsFlatWhenSteady) {
        cx::Pool pool;
        STD_INSIST(pool.allocations() == 0);
        STD_INSIST(pool.allocatedBytes() == 0);

        auto* source = pool.atom<int>(1); // one node
        STD_INSIST(pool.allocations() == 1);
        Doubling doubling{source, 0};
        auto* twice = pool.make<int>(&Doubling::compute, &doubling); // a second node
        Reading reader{twice, 0};
        auto* tail = pool.make<int>(&Reading::compute, &reader); // a third node
        HitCounter hits;
        tail->listen(&HitCounter::onHit, &hits); // a subscription
        const u64 wiring = pool.allocations();
        STD_INSIST(wiring >= 4);
        STD_INSIST(pool.allocatedBytes() > 0);

        STD_INSIST(tail->get() == 2);
        const u64 settled = pool.allocations();
        STD_INSIST(settled > wiring); // dependency edges are built once

        for (int i = 0; i < 16; ++i) {
            source->set(i + 2);
            STD_INSIST(tail->get() == (i + 2) * 2);
            STD_INSIST(pool.allocations() == settled);
        }

        // Subscription churn reuses recycled storage.
        const auto id = tail->listen(&HitCounter::onHit, &hits);
        const u64 withSub = pool.allocations();
        STD_INSIST(tail->unlisten(id));
        const auto again = tail->listen(&HitCounter::onHit, &hits);
        STD_INSIST(again != id);
        STD_INSIST(pool.allocations() == withSub);
    }

    STD_TEST(NodeFinalizeStopsRecompute) {
        cx::Pool pool;
        auto* source = pool.atom<int>(1);
        Doubling doubling{source, 0};
        auto* twice = pool.make<int>(&Doubling::compute, &doubling);
        twice->finalize();
        STD_INSIST(twice->status() == cx::MemStatus::Final);
        STD_INSIST(!twice->hasValue());

        twice->invalidate();
        STD_INSIST(twice->status() == cx::MemStatus::Final);

        STD_INSIST(twice->get() == 2); // first read computes exactly once
        STD_INSIST(doubling.calls == 1);
        STD_INSIST(twice->status() == cx::MemStatus::Final);

        source->set(5);
        STD_INSIST(twice->status() == cx::MemStatus::Final);
        STD_INSIST(twice->get() == 2);
        STD_INSIST(doubling.calls == 1);

        // A final value never changes, so it accepts no subscriptions.
        HitCounter late;
        STD_INSIST(twice->listen(&HitCounter::onHit, &late) == cx::noSubscription);
    }

    STD_TEST(InvalidateForcesRecompute) {
        cx::Pool pool;
        auto* source = pool.atom<int>(1);
        Doubling doubling{source, 0};
        auto* twice = pool.make<int>(&Doubling::compute, &doubling);

        STD_INSIST(twice->get() == 2);
        STD_INSIST(doubling.calls == 1);

        twice->invalidate();
        STD_INSIST(twice->status() == cx::MemStatus::Stale);
        STD_INSIST(twice->get() == 2);
        STD_INSIST(doubling.calls == 2);
        STD_INSIST(twice->version() == 0);
        STD_INSIST(twice->status() == cx::MemStatus::Fresh);
    }

    STD_TEST(PoolFinalizeMakesNodesFinal) {
        cx::Pool pool;
        FatalTrap trap;
        trap.install(pool);
        auto* source = pool.atom<int>(3);
        Doubling doubling{source, 0};
        auto* twice = pool.make<int>(&Doubling::compute, &doubling);
        HitCounter hits;
        twice->listen(&HitCounter::onHit, &hits);

        STD_INSIST(twice->get() == 6);
        pool.finalize();
        STD_INSIST(pool.finalized());
        STD_INSIST(source->status() == cx::MemStatus::Final);
        STD_INSIST(twice->status() == cx::MemStatus::Final);

        source->invalidate();
        STD_INSIST(source->status() == cx::MemStatus::Final);
        STD_INSIST(twice->get() == 6);
        STD_INSIST(doubling.calls == 1);
        STD_INSIST(hits.hits == 0);

        // A final value cannot change: writing is a hard error, not silence.
        STD_INSIST(trap.capture([&] { source->set(4); }));
        STD_INSIST(trap.hits == 1);
        STD_INSIST(source->get() == 3);
    }

    STD_TEST(FinalNodeSkipsValidation) {
        cx::Pool pool;
        auto* root = pool.atom<int>(1);
        Gating gate{root, 0};
        auto* gateMem = pool.make<int>(&Gating::compute, &gate);
        Reading reader{gateMem, 0};
        auto* tail = pool.make<int>(&Reading::compute, &reader);

        STD_INSIST(tail->get() == 1);
        tail->finalize();
        root->set(0);
        STD_INSIST(tail->status() == cx::MemStatus::Final);
        STD_INSIST(tail->get() == 1);
        STD_INSIST(reader.calls == 1);
    }
}
