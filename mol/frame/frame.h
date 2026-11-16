#pragma once

#include <mol/action/action.h>
#include <mol/time/clock.h>

#include <std/sys/types.h>

namespace cx {
    // Owns the per-frame action queue and the single wake-up deadline.
    //
    // A Frame is purely passive: it has no thread, no timer and no allocation.
    // It never runs anything on its own. The host loop drives it:
    //
    //     Frame frame;
    //     for (;;) {
    //         if (frame.frameNeeded()) {
    //             frame.run();
    //             // paint/present here when the frame requested a repaint
    //         } else {
    //             host.wait(frame.nextDeadline());   // foreverUs = sleep
    //         }
    //     }
    //
    // With no pending action and no deadline, frameNeeded() is false and
    // nextDeadline() is foreverUs, so the host sleeps until an event and no
    // frames are produced. Input handlers wake it with request_frame() or by
    // posting an action; a timer only arms the deadline.
    class Frame {
    public:
        // Fixed FIFO capacity in actions. Posting beyond it panics via
        // STD_INSIST instead of silently dropping work; M0 never posts more
        // than a handful per frame.
        static constexpr u32 queueCapacity = 128;

        // Upper bound on actions executed by one run() pass. An action that
        // re-posts itself cannot spin forever: leftover entries stay queued and
        // are reported as an immediate frame by frameNeeded().
        static constexpr u32 maxActionsPerFrame = 4096;

        Frame() noexcept = default;

        Frame(const Frame&) = delete;
        Frame& operator=(const Frame&) = delete;

        // Appends an action and marks a frame needed immediately. The action
        // executes exactly once, in the current pass if run() is already
        // draining (including actions posted from inside an action).
        void post(Action action) noexcept;

        // Marks a frame needed immediately without queueing an action.
        // request_frame() during run() folds into the running pass.
        void request_frame() noexcept;

        // Requests a wake no later than deadlineUs on the cx::nowUs() clock.
        // The earliest pending deadline wins; scheduling a later one is a
        // no-op, scheduling an earlier one replaces it. Expired deadlines are
        // due immediately.
        void schedule(u64 deadlineUs) noexcept;

        // Earliest pending wake-up: nowUs() when a frame is due, otherwise the
        // stored deadline, or foreverUs when idle.
        u64 nextDeadline() const noexcept;

        // True when run() has work to do or a deadline has expired.
        bool frameNeeded() const noexcept;

        // Executes every pending action exactly once and bumps the counters.
        // Actions posted during the pass run in that same pass. Returns false
        // and changes nothing when no frame is due, so an idle host calling
        // run() by mistake still produces zero frames.
        bool run() noexcept;

        // Actions currently queued.
        u32 pending() const noexcept;

        // Completed frame passes. A pass with no actions still counts when a
        // request or an expired deadline made it due.
        u64 frames() const noexcept;

        // Total actions executed across all frames.
        u64 actionsRun() const noexcept;

        // Actions executed by the most recently completed frame.
        u64 lastFrameActions() const noexcept;

        // Resets the three counters only; the queue and the deadline survive.
        void resetCounters() noexcept;

    private:
        Action queue_[queueCapacity];
        u32 head_ = 0;
        u32 count_ = 0;
        u64 deadline_ = foreverUs;
        bool urgent_ = false;
        u64 frames_ = 0;
        u64 actionsRun_ = 0;
        u64 lastFrameActions_ = 0;
    };
}
