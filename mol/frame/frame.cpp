#include <mol/frame/frame.h>

#include <std/dbg/insist.h>

namespace cx {
    void Frame::post(Action action) noexcept {
        STD_INSIST(!action.empty());
        STD_INSIST(count_ < queueCapacity);
        u32 tail = head_ + count_;
        if (tail >= queueCapacity) {
            tail -= queueCapacity;
        }
        queue_[tail] = action;
        ++count_;
        urgent_ = true;
    }

    void Frame::request_frame() noexcept {
        urgent_ = true;
    }

    void Frame::schedule(u64 deadlineUs) noexcept {
        if (deadlineUs < deadline_) {
            deadline_ = deadlineUs;
        }
    }

    u64 Frame::nextDeadline() const noexcept {
        const u64 now = nowUs();
        if (urgent_ || deadline_ <= now) {
            return now;
        }
        return deadline_;
    }

    bool Frame::frameNeeded() const noexcept {
        return urgent_ || count_ != 0 || deadline_ <= nowUs();
    }

    bool Frame::run() noexcept {
        if (!frameNeeded()) {
            return false;
        }

        const u64 now = nowUs();
        urgent_ = false;
        if (deadline_ <= now) {
            deadline_ = foreverUs;
        }

        u32 ran = 0;
        while (count_ != 0 && ran < maxActionsPerFrame) {
            const Action action = queue_[head_];
            if (++head_ == queueCapacity) {
                head_ = 0;
            }
            --count_;
            action.run();
            ++ran;
        }

        actionsRun_ += ran;
        lastFrameActions_ = ran;
        ++frames_;

        // Hitting the per-pass cap leaves work behind; keep the frame due so the
        // host loop drains it on the next pass. A request_frame() made from
        // inside an action folds into this pass instead of adding an empty one.
        urgent_ = count_ != 0;
        return true;
    }

    u32 Frame::pending() const noexcept {
        return count_;
    }

    u64 Frame::frames() const noexcept {
        return frames_;
    }

    u64 Frame::actionsRun() const noexcept {
        return actionsRun_;
    }

    u64 Frame::lastFrameActions() const noexcept {
        return lastFrameActions_;
    }

    void Frame::resetCounters() noexcept {
        frames_ = 0;
        actionsRun_ = 0;
        lastFrameActions_ = 0;
    }
}
