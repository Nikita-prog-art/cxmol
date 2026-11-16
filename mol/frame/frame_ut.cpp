#include <mol/frame/frame.h>

#include <std/tst/ut.h>

using namespace stl;

namespace {
    struct Ticker {
        int* calls = nullptr;

        void operator()() const {
            ++*calls;
        }
    };

    // Posts a second action from inside the first one. Used to prove that
    // actions queued while run() is draining are neither lost nor repeated.
    struct Reposter {
        cx::Frame* frame = nullptr;
        cx::Action again;
        int calls = 0;

        void operator()() {
            ++calls;
            frame->post(again);
        }
    };

    // Asks for another frame from inside an action. The request must fold into
    // the pass that is already running.
    struct Requester {
        cx::Frame* frame = nullptr;
        int calls = 0;

        void operator()() {
            ++calls;
            frame->request_frame();
        }
    };
}

STD_TEST_SUITE(MolFrame) {
    STD_TEST(IdleProducesNoFrames) {
        cx::Frame frame;
        STD_INSIST(frame.pending() == 0);
        STD_INSIST(frame.nextDeadline() == cx::foreverUs);
        STD_INSIST(!frame.frameNeeded());
        STD_INSIST(!frame.run());
        STD_INSIST(frame.frames() == 0);
        STD_INSIST(frame.actionsRun() == 0);
        STD_INSIST(frame.lastFrameActions() == 0);
    }

    STD_TEST(TwoActionsOneFrame) {
        cx::Frame frame;
        int firstCalls = 0;
        int secondCalls = 0;
        Ticker first{&firstCalls};
        Ticker second{&secondCalls};

        frame.post(cx::makeAction(first));
        frame.post(cx::makeAction(second));
        STD_INSIST(frame.pending() == 2);
        STD_INSIST(frame.frameNeeded());

        STD_INSIST(frame.run());
        STD_INSIST(firstCalls == 1);
        STD_INSIST(secondCalls == 1);
        STD_INSIST(frame.frames() == 1);
        STD_INSIST(frame.actionsRun() == 2);
        STD_INSIST(frame.lastFrameActions() == 2);
        STD_INSIST(frame.pending() == 0);
        STD_INSIST(!frame.frameNeeded());

        // A second pass with nothing queued is not a frame.
        STD_INSIST(!frame.run());
        STD_INSIST(frame.frames() == 1);
        STD_INSIST(frame.actionsRun() == 2);
    }

    STD_TEST(EarliestDeadlineWins) {
        cx::Frame frame;
        const u64 base = cx::nowUs();
        const u64 early = base + 1'000'000;
        const u64 late = base + 60'000'000;

        frame.schedule(late);
        STD_INSIST(frame.nextDeadline() == late);
        STD_INSIST(!frame.frameNeeded());

        frame.schedule(early);
        STD_INSIST(frame.nextDeadline() == early);

        frame.schedule(late);
        STD_INSIST(frame.nextDeadline() == early);

        // A future deadline is not due and run() must not invent a frame.
        STD_INSIST(!frame.frameNeeded());
        STD_INSIST(!frame.run());
        STD_INSIST(frame.frames() == 0);
    }

    STD_TEST(ExpiredDeadlineIsDueImmediately) {
        cx::Frame frame;
        frame.schedule(cx::nowUs());

        STD_INSIST(frame.frameNeeded());
        STD_INSIST(frame.nextDeadline() <= cx::nowUs());

        STD_INSIST(frame.run());
        STD_INSIST(frame.frames() == 1);
        STD_INSIST(frame.actionsRun() == 0);
        STD_INSIST(frame.nextDeadline() == cx::foreverUs);
        STD_INSIST(!frame.frameNeeded());
    }

    STD_TEST(RequestFrameIsImmediate) {
        cx::Frame frame;
        frame.request_frame();

        STD_INSIST(frame.frameNeeded());
        STD_INSIST(frame.nextDeadline() <= cx::nowUs());
        STD_INSIST(frame.pending() == 0);

        STD_INSIST(frame.run());
        STD_INSIST(frame.frames() == 1);
        STD_INSIST(frame.actionsRun() == 0);
        STD_INSIST(frame.lastFrameActions() == 0);
        STD_INSIST(!frame.frameNeeded());
    }

    STD_TEST(ActionQueuedDuringRunRunsOnceInSamePass) {
        cx::Frame frame;
        int innerCalls = 0;
        Ticker inner{&innerCalls};
        Reposter outer;
        outer.frame = &frame;
        outer.again = cx::makeAction(inner);

        frame.post(cx::makeAction(outer));
        STD_INSIST(frame.run());

        STD_INSIST(outer.calls == 1);
        STD_INSIST(innerCalls == 1);
        STD_INSIST(frame.frames() == 1);
        STD_INSIST(frame.actionsRun() == 2);
        STD_INSIST(frame.lastFrameActions() == 2);
        STD_INSIST(frame.pending() == 0);
        STD_INSIST(!frame.frameNeeded());

        // The queued-during-run action must not execute a second time.
        STD_INSIST(!frame.run());
        STD_INSIST(outer.calls == 1);
        STD_INSIST(innerCalls == 1);
        STD_INSIST(frame.actionsRun() == 2);
    }

    // A request_frame() issued from inside an action folds into the running
    // pass (documented in Frame::run): it never adds an empty frame, so the
    // request is consumed by the pass that ran the action.
    STD_TEST(RequestFrameInsideActionFoldsIntoCurrentPass) {
        cx::Frame frame;
        Requester outer;
        outer.frame = &frame;

        frame.post(cx::makeAction(outer));
        STD_INSIST(frame.run());

        STD_INSIST(outer.calls == 1);
        STD_INSIST(frame.frames() == 1);
        STD_INSIST(!frame.frameNeeded());

        // Nothing is left over: the folded request produces no second frame.
        STD_INSIST(!frame.run());
        STD_INSIST(outer.calls == 1);
        STD_INSIST(frame.frames() == 1);
    }

    STD_TEST(FrameForActionKeepsFutureDeadline) {
        cx::Frame frame;
        const u64 deadline = cx::nowUs() + 60'000'000;
        int calls = 0;
        Ticker ticker{&calls};

        frame.schedule(deadline);
        frame.post(cx::makeAction(ticker));

        STD_INSIST(frame.run());
        STD_INSIST(calls == 1);
        STD_INSIST(frame.frames() == 1);
        STD_INSIST(frame.nextDeadline() == deadline);
        STD_INSIST(!frame.frameNeeded());
    }

    STD_TEST(QueueHoldsFullCapacity) {
        cx::Frame frame;
        int calls = 0;
        Ticker ticker{&calls};

        for (u32 i = 0; i < cx::Frame::queueCapacity; ++i) {
            frame.post(cx::makeAction(ticker));
        }
        STD_INSIST(frame.pending() == cx::Frame::queueCapacity);

        STD_INSIST(frame.run());
        STD_INSIST(calls == static_cast<int>(cx::Frame::queueCapacity));
        STD_INSIST(frame.actionsRun() == cx::Frame::queueCapacity);
        STD_INSIST(frame.pending() == 0);
    }

    STD_TEST(CountersAccumulateAndReset) {
        cx::Frame frame;
        int calls = 0;
        Ticker ticker{&calls};

        frame.post(cx::makeAction(ticker));
        STD_INSIST(frame.run());
        frame.request_frame();
        STD_INSIST(frame.run());

        STD_INSIST(frame.frames() == 2);
        STD_INSIST(frame.actionsRun() == 1);
        STD_INSIST(frame.lastFrameActions() == 0);

        frame.resetCounters();
        STD_INSIST(frame.frames() == 0);
        STD_INSIST(frame.actionsRun() == 0);
        STD_INSIST(frame.lastFrameActions() == 0);
        STD_INSIST(frame.pending() == 0);
    }
}
