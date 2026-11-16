#include <tools/molc/tests/stub_base.h>

#include <gen/Happy.view.h>

#include <mol/prop/prop.h>
#include <mol/view/view.h>

#include <std/str/view.h>
#include <std/tst/ut.h>

using namespace stl;

namespace {
    // The generated actions are virtual on purpose: an app overrides the peer
    // instead of writing bind() by hand.
    struct CountingHappy: public Happy {
        int adds = 0;
        int removes = 0;

        void add() override {
            ++adds;
        }

        void remove() override {
            ++removes;
        }
    };
}

STD_TEST_SUITE(MolcGeneratedView) {
    STD_TEST(BindCreatesChildrenWiresLiteralsAndLocalizedText) {
        cx::ViewRoot root;
        auto* happy = root.make<CountingHappy>();
        root.setRoot(happy);

        STD_INSIST(happy->input() != nullptr);
        STD_INSIST(happy->other() != nullptr);
        STD_INSIST(happy->nested() != nullptr);
        STD_INSIST(happy->childCount() == 3);
        STD_INSIST(happy->input()->parent() == happy);
        STD_INSIST(happy->nested()->parent() == happy);

        STD_INSIST(happy->Title() == StringView(u8"Hello there"));
        STD_INSIST(happy->Count() == 7);
        STD_INSIST(happy->Enabled());
        STD_INSIST(happy->input()->Hint() == StringView(u8"Type here"));
        STD_INSIST(happy->nested()->Count() == 2);
    }

    STD_TEST(BindIsIdempotent) {
        cx::ViewRoot root;
        auto* happy = root.make<CountingHappy>();
        root.setRoot(happy);

        cx::View* input = happy->input();
        cx::View* nested = happy->nested();

        happy->bind();
        happy->bind();

        STD_INSIST(happy->input() == input);
        STD_INSIST(happy->nested() == nested);
        STD_INSIST(happy->childCount() == 3);
        STD_INSIST(input->childCount() == 0);
    }

    STD_TEST(MemBindingConnectsOwnerAndChildNodes) {
        cx::ViewRoot root;
        auto* happy = root.make<CountingHappy>();
        root.setRoot(happy);

        STD_INSIST(happy->DraftMem() == nullptr);
        STD_INSIST(happy->input()->ValueMem() == nullptr);

        cx::Pool pool;
        cx::Mem<int>* draft = pool.atom(11);
        happy->bindDraft(draft);
        happy->bind();

        STD_INSIST(happy->input()->ValueMem() == draft);
        STD_INSIST(happy->input()->ValueMem()->value() == 11);
    }

    STD_TEST(ActionPeersAreBoundThroughActionOf) {
        cx::ViewRoot root;
        auto* happy = root.make<CountingHappy>();
        root.setRoot(happy);

        happy->input()->invokeClick();
        STD_INSIST(happy->adds == 1);
        STD_INSIST(happy->removes == 0);

        happy->other()->invokeClick();
        STD_INSIST(happy->adds == 1);
        STD_INSIST(happy->removes == 1);

        happy->input()->invokeClick();
        STD_INSIST(happy->adds == 2);
    }

    STD_TEST(LocalizedCatalogResolvesAndFallsBackToTheKey) {
        STD_INSIST(cx::tr(StringView(u8"Happy.title")) == StringView(u8"Hello there"));
        STD_INSIST(cx::tr(StringView(u8"Happy.input.hint")) == StringView(u8"Type here"));
        STD_INSIST(cx::tr(StringView(u8"Missing.key")) == StringView(u8"Missing.key"));
    }
}
