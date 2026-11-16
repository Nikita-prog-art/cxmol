#include <mol/action/action.h>

#include <std/tst/ut.h>

using namespace stl;

namespace {
    struct Ticker {
        int* calls = nullptr;

        void operator()() const {
            ++*calls;
        }
    };
}

STD_TEST_SUITE(MolAction) {
    STD_TEST(EmptyByDefault) {
        cx::Action action;
        STD_INSIST(action.empty());
        STD_INSIST(!action);
        STD_INSIST(action.fn == nullptr);
        STD_INSIST(action.ctx == nullptr);
    }

    STD_TEST(NonEmptyWhenWrapped) {
        int calls = 0;
        Ticker ticker{&calls};
        cx::Action action = cx::makeAction(ticker);
        STD_INSIST(!action.empty());
        STD_INSIST(static_cast<bool>(action));
        STD_INSIST(action.ctx == &ticker);
    }

    STD_TEST(RunsEveryCallWithoutMemoizing) {
        int calls = 0;
        Ticker ticker{&calls};
        cx::Action action = cx::makeAction(ticker);
        action.run();
        action.run();
        action.run();
        STD_INSIST(calls == 3);
    }

    STD_TEST(CopiesShareTheBody) {
        int calls = 0;
        Ticker ticker{&calls};
        cx::Action first = cx::makeAction(ticker);
        cx::Action second = first;
        first.run();
        second.run();
        first.run();
        STD_INSIST(calls == 3);
    }

    STD_TEST(WrapsCapturingLambda) {
        int calls = 0;
        auto body = [&calls] {
            ++calls;
        };
        cx::Action action = cx::makeAction(body);
        action.run();
        action.run();
        STD_INSIST(calls == 2);
    }
}
