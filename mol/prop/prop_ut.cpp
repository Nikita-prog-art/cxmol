#include <mol/prop/prop.h>

#include <mol/mem/mem.h>

#include <std/lib/buffer.h>
#include <std/str/view.h>
#include <std/tst/ut.h>

using namespace stl;

namespace {
    struct Target {
        int changes = 0;
        int bumps = 0;

        void propChanged() {
            ++changes;
        }

        void bump() {
            ++bumps;
        }

        CX_PROP(int, Count)
        CX_PROP_TEXT(Title)
        CX_PROP_MEM(int, Draft)
        CX_PROP_ACTION(Selected)
    };

    struct ActionHost {
        int adds = 0;
        int removes = 0;

        void propChanged() {
        }

        void add() {
            ++adds;
        }

        void remove() {
            ++removes;
        }
    };

    struct VirtualHost {
        int hits = 0;

        virtual void fire() {
            ++hits;
        }
    };

    struct DerivedHost: public VirtualHost {
        void fire() override {
            hits += 10;
        }
    };
}

STD_TEST_SUITE(MolProp) {
    STD_TEST(ValueSetterIsEqualAndCallsHookOnce) {
        Target target;

        target.setCount(0);
        STD_INSIST(target.changes == 0);

        target.setCount(5);
        STD_INSIST(target.Count() == 5);
        STD_INSIST(target.changes == 1);

        target.setCount(5);
        STD_INSIST(target.changes == 1);

        target.setCount(6);
        STD_INSIST(target.Count() == 6);
        STD_INSIST(target.changes == 2);
    }

    STD_TEST(TextIsEmptyByDefaultAndIsAView) {
        Target target;
        STD_INSIST(target.Title().empty());
        STD_INSIST(target.changes == 0);

        u8 bytes[] = u8"hello";
        target.setTitle(StringView(bytes));
        STD_INSIST(target.Title() == StringView(u8"hello"));
        STD_INSIST(target.changes == 1);

        // A view, not a copy: the widget holds no bytes of its own, so the
        // caller's data is what it reports. Keeping the text alive across the
        // widget's life is the caller's job (a literal, or an interned string).
        bytes[0] = u8'j';
        STD_INSIST(target.Title() == StringView(u8"jello"));

        target.setTitle(StringView(u8"jello"));
        STD_INSIST(target.changes == 1);

        target.setTitle(StringView(u8"other"));
        STD_INSIST(target.Title() == StringView(u8"other"));
        STD_INSIST(target.changes == 2);
    }

    STD_TEST(MemBindingIsNullUntilBoundAndIsNotAValueChange) {
        Target target;
        cx::Pool pool;
        cx::Mem<int>* node = pool.atom(3);

        STD_INSIST(target.DraftMem() == nullptr);

        target.bindDraft(node);
        STD_INSIST(target.DraftMem() == node);
        STD_INSIST(target.DraftMem()->value() == 3);
        STD_INSIST(target.changes == 0);

        target.bindDraft(nullptr);
        STD_INSIST(target.DraftMem() == nullptr);
    }

    STD_TEST(ActionInvocationRunsOnceAndEmptyIsNoOp) {
        Target target;

        target.invokeSelected();
        STD_INSIST(target.bumps == 0);

        target.setSelected(cx::actionOf(&target, &Target::bump));
        target.invokeSelected();
        target.invokeSelected();
        STD_INSIST(target.bumps == 2);
    }

    STD_TEST(ActionOfKeepsMethodsApartAndSurvivesCopies) {
        ActionHost host;

        cx::Action add = cx::actionOf(&host, &ActionHost::add);
        cx::Action remove = cx::actionOf(&host, &ActionHost::remove);
        cx::Action addCopy = add;

        add.run();
        remove.run();
        addCopy.run();

        STD_INSIST(host.adds == 2);
        STD_INSIST(host.removes == 1);
    }

    STD_TEST(RuntimeActionsCarryMembersInline) {
        for (u32 i = 0; i < 2048; ++i) {
            Target target;
            const cx::Action action = cx::actionOf(&target, &Target::bump);
            action.run();
            STD_INSIST(target.bumps == 1);
            STD_INSIST(target.changes == 0);
        }
    }

    // The stateless form has no slot table: one binding per list row must scale
    // to thousands of live objects (a 4K virtualized list binds two actions per
    // row, which overflowed the old 64-slot table).
    STD_TEST(MemberThunksScaleToManyObjects) {
        for (u32 i = 0; i < 10'000; ++i) {
            Target target;
            const cx::Action action = cx::actionOf<&Target::bump>(&target);
            action.run();
            STD_INSIST(target.bumps == 1);
            STD_INSIST(target.changes == 0);
        }
    }

    STD_TEST(ActionOfDispatchesVirtualPeers) {
        VirtualHost base;
        DerivedHost derived;

        cx::Action baseAction = cx::actionOf(&base, &VirtualHost::fire);
        cx::Action derivedAction = cx::actionOf(&derived, &VirtualHost::fire);

        baseAction.run();
        derivedAction.run();

        STD_INSIST(base.hits == 1);
        STD_INSIST(derived.hits == 10);
    }
}
