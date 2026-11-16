#include <mol/mem/fiber.h>

#include <std/tst/ut.h>

using namespace stl;

namespace {
#if defined(__SANITIZE_ADDRESS__)
    // ASan relocates locals to a fake stack, so an address range cannot prove
    // which stack a task runs on. The semantic checks (Fiber::current, deep
    // calls, run-to-completion) still run; ASan checks the switch itself via
    // stdwin's __sanitizer_start_switch_fiber annotations.
    constexpr bool addressProbeUsable = false;
#elif defined(__has_feature)
    #if __has_feature(address_sanitizer)
    constexpr bool addressProbeUsable = false;
    #else
    constexpr bool addressProbeUsable = true;
    #endif
#else
    constexpr bool addressProbeUsable = true;
#endif

    struct FiberProbe {
        cx::Fiber* expected = nullptr;
        int runs = 0;
        bool onOwnStack = false;
        cx::Fiber* seen = nullptr;
        void* local = nullptr;

        static void task(void* ctx) {
            auto& self = *(FiberProbe*)ctx;
            int marker = 0;
            ++self.runs;
            self.local = &marker;
            self.seen = cx::Fiber::current();
            if (self.expected && addressProbeUsable) {
                auto* begin = (u8*)self.expected->stackBegin();
                auto* here = (u8*)&marker;
                self.onOwnStack = here >= begin && here < begin + self.expected->stackSize();
            } else if (self.expected) {
                self.onOwnStack = true;
            }
        }
    };

    struct ComputeProbe {
        cx::Mem<int>* input = nullptr;
        bool sawFiber = false;
        int calls = 0;

        static int compute(void* ctx) {
            auto& self = *(ComputeProbe*)ctx;
            ++self.calls;
            if (cx::Fiber::current() != nullptr) {
                self.sawFiber = true;
            }
            if (!self.input) {
                return 1;
            }
            return self.input->value() + 1;
        }
    };

    // Uses about 2 KiB of stack per level, so a 32 KiB-deep call only fits on a
    // real fiber stack, not on a few spilled registers.
    static int deepSum(int depth) {
        volatile u8 block[2048];
        block[0] = (u8)depth;
        block[2047] = (u8)depth;
        if (depth <= 0) {
            return (int)block[0];
        }
        return deepSum(depth - 1) + (int)block[2047];
    }

    struct DeepProbe {
        int depth = 0;
        int sum = 0;
        bool onFiber = false;

        static void task(void* ctx) {
            auto& self = *(DeepProbe*)ctx;
            self.onFiber = cx::Fiber::current() != nullptr;
            self.sum = deepSum(self.depth);
        }
    };
}

STD_TEST_SUITE(MemFiber) {
    STD_TEST(TaskRunsOnOwnStack) {
        cx::Pool pool;
        cx::Fiber fiber(pool);
        FiberProbe probe;
        probe.expected = &fiber;
        int callerMarker = 0;

        STD_INSIST(cx::Fiber::current() == nullptr);
        STD_INSIST(!fiber.done());
        STD_INSIST(!fiber.busy());

        fiber.run(&FiberProbe::task, &probe);

        STD_INSIST(probe.runs == 1);
        STD_INSIST(probe.onOwnStack);
        STD_INSIST(probe.seen == &fiber);
        STD_INSIST(fiber.done());
        STD_INSIST(!fiber.busy());
        STD_INSIST(cx::Fiber::current() == nullptr);

        auto* caller = (u8*)&callerMarker;
        auto* begin = (u8*)fiber.stackBegin();
        STD_INSIST(caller < begin || caller >= begin + fiber.stackSize());
    }

    STD_TEST(StackSizeStaysInBudget) {
        cx::Pool pool;
        cx::Fiber byDefault(pool);
        STD_INSIST(byDefault.stackSize() == cx::Fiber::defaultStackSize);
        STD_INSIST(byDefault.stackSize() >= cx::Fiber::minStackSize);
        STD_INSIST(byDefault.stackSize() <= cx::Fiber::maxStackSize);

        cx::Fiber smallest(pool, cx::Fiber::minStackSize);
        STD_INSIST(smallest.stackSize() == cx::Fiber::minStackSize);

        cx::Fiber largest(pool, cx::Fiber::maxStackSize);
        STD_INSIST(largest.stackSize() == cx::Fiber::maxStackSize);
    }

    STD_TEST(TaskUsesTheWholeStack) {
        cx::Pool pool;
        cx::Fiber fiber(pool);
        DeepProbe probe;
        probe.depth = 16;

        fiber.run(&DeepProbe::task, &probe);
        STD_INSIST(probe.onFiber);
        STD_INSIST(probe.sum == 136);
    }

    STD_TEST(RunsRepeatedly) {
        cx::Pool pool;
        cx::Fiber fiber(pool, cx::Fiber::minStackSize);
        FiberProbe probe;
        probe.expected = &fiber;

        fiber.run(&FiberProbe::task, &probe);
        fiber.run(&FiberProbe::task, &probe);
        fiber.run(&FiberProbe::task, &probe);

        STD_INSIST(probe.runs == 3);
        STD_INSIST(probe.onOwnStack);
        STD_INSIST(fiber.done());
    }

    STD_TEST(FiberStackComesFromThePool) {
        cx::Pool pool;
        const u64 allocations = pool.allocations();
        cx::Fiber fiber(pool, cx::Fiber::minStackSize);
        STD_INSIST(pool.allocations() == allocations + 2); // context data + stack
        STD_INSIST(pool.allocatedBytes() >= cx::Fiber::minStackSize);
    }

    STD_TEST(EngineUsesCallerStackNotFibers) {
        cx::Pool pool;
        ComputeProbe probes[16];
        cx::Mem<int>* node = pool.atom<int>(0);
        for (auto& probe : probes) {
            probe.input = node;
            node = pool.make<int>(&ComputeProbe::compute, &probe);
        }

        STD_INSIST(node->get() == 16);
        STD_INSIST(cx::Fiber::current() == nullptr);
        for (auto& probe : probes) {
            STD_INSIST(probe.calls == 1);
            STD_INSIST(!probe.sawFiber);
        }
        // Seventeen nodes and sixteen edges are tiny; one stack per node would
        // already exceed the minimum fiber stack many times over.
        STD_INSIST(pool.allocatedBytes() < cx::Fiber::minStackSize);
    }
}
