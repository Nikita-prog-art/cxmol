#include <mol/host/headless.h>

#include <mol/time/clock.h>
#include <std/sys/atomic.h>
#include <std/sys/crt.h>
#include <std/sys/plat.h>

namespace cx {
    namespace {
        // Wait slice. A real wait sleeps in 1 ms slices so an event injected
        // from another thread is noticed promptly; the wait itself does no
        // work between slices, so it never spins on the CPU.
        constexpr u64 waitSliceUs = 1000;

        void sleepUs(u64 us) noexcept {
            if (us == 0) {
                return;
            }

            // stdPoll with no descriptors is the portable sleep(stdwin has no
            // public sleep; this is its millisecond-granularity wait).
            auto ms = (int)((us + 999) / 1000);

            if (ms < 1) {
                ms = 1;
            }

            while (stl::stdPoll(nullptr, 0, ms) < 0) {
                // EINTR: the remaining time is not tracked, so just give up.
                break;
            }
        }
    }

    HeadlessHost::HeadlessHost(HostConfig const& config)
        : size_(config.size)
        , dpiScale_(config.dpiScale > 0.0f ? config.dpiScale : 1.0f) {
        // The title is deliberately not stored: a headless host has no window
        // to put it on. It is accepted so a scenario can use one HostConfig for
        // both backends.
    }

    HeadlessHost::~HeadlessHost() = default;

    void HeadlessHost::enter() const noexcept {
        bool expected = false;

        while (!stdAtomicCAS(&lock_, &expected, true, stl::MemoryOrder::Acquire, stl::MemoryOrder::Relaxed)) {
            expected = false;
        }
    }

    void HeadlessHost::leave() const noexcept {
        stdAtomicStore(&lock_, false, stl::MemoryOrder::Release);
    }

    Size HeadlessHost::size() const noexcept {
        enter();
        Size res = size_;
        leave();

        return res;
    }

    f32 HeadlessHost::dpiScale() const noexcept {
        return dpiScale_;
    }

    void HeadlessHost::push(Event const& event) noexcept {
        queue_.pushBack(event);
    }

    void HeadlessHost::inject(Event const& event) {
        enter();

        if (event.isMouse()) {
            mousePos_ = event.pos;
        }

        if (event.type == EventType::Resize) {
            size_ = event.size;
        }

        push(event);
        leave();
    }

    void HeadlessHost::injectMouseMove(Point pos, Mods mods) {
        Event event;

        event.type = EventType::MouseMove;
        event.pos = pos;
        event.mods = mods;
        inject(event);
    }

    void HeadlessHost::injectMouseDown(MouseButton button, Point pos, Mods mods) {
        Event event;

        event.type = EventType::MouseDown;
        event.pos = pos;
        event.button = button;
        event.mods = mods;
        inject(event);
    }

    void HeadlessHost::injectMouseDown(MouseButton button, Mods mods) {
        injectMouseDown(button, mousePos(), mods);
    }

    void HeadlessHost::injectMouseUp(MouseButton button, Point pos, Mods mods) {
        Event event;

        event.type = EventType::MouseUp;
        event.pos = pos;
        event.button = button;
        event.mods = mods;
        inject(event);
    }

    void HeadlessHost::injectMouseUp(MouseButton button, Mods mods) {
        injectMouseUp(button, mousePos(), mods);
    }

    void HeadlessHost::injectWheel(Point pos, Point delta, Mods mods) {
        Event event;

        event.type = EventType::Wheel;
        event.pos = pos;
        event.wheel = delta;
        event.mods = mods;
        inject(event);
    }

    void HeadlessHost::injectKeyDown(Key key, Mods mods) {
        Event event;

        event.type = EventType::KeyDown;
        event.key = key;
        event.mods = mods;
        inject(event);
    }

    void HeadlessHost::injectKeyUp(Key key, Mods mods) {
        Event event;

        event.type = EventType::KeyUp;
        event.key = key;
        event.mods = mods;
        inject(event);
    }

    void HeadlessHost::injectResize(Size size) {
        Event event;

        event.type = EventType::Resize;
        event.size = size;
        inject(event);
    }

    void HeadlessHost::injectQuit() {
        Event event;

        event.type = EventType::Quit;
        inject(event);
    }

    size_t HeadlessHost::pending() const noexcept {
        enter();
        size_t res = queue_.length() - head_;
        leave();

        return res;
    }

    void HeadlessHost::clearEvents() noexcept {
        enter();
        queue_.clear();
        head_ = 0;
        leave();
    }

    Point HeadlessHost::mousePos() const noexcept {
        enter();
        Point res = mousePos_;
        leave();

        return res;
    }

    bool HeadlessHost::poll(Event& event) {
        bool res = false;

        enter();

        if (head_ < queue_.length()) {
            event = queue_[head_];
            ++head_;
            res = true;

            if (head_ == queue_.length()) {
                // Fully drained: drop the storage and restart at the front so
                // the queue never grows without bound.
                queue_.clear();
                head_ = 0;
            }
        }

        leave();

        return res;
    }

    bool HeadlessHost::wait(u64 deadlineUs) {
        for (;;) {
            enter();
            bool ready = head_ < queue_.length();
            leave();

            if (ready) {
                return true;
            }

            if (deadlineUs == cx::noWaitUs) {
                return false;
            }

            if (deadlineUs != cx::foreverUs) {
                u64 now = cx::nowUs();

                if (now >= deadlineUs) {
                    return false;
                }

                u64 left = deadlineUs - now;

                sleepUs(left < waitSliceUs ? left : waitSliceUs);
            } else {
                sleepUs(waitSliceUs);
            }
        }
    }

    void HeadlessHost::present(Canvas const& canvas) {
        enter();
        ++presents_;

        if (!canvas.empty()) {
            auto rowBytes = (size_t)canvas.width * 4u;
            auto bytes = rowBytes * (size_t)canvas.height;

            pixels_.grow(bytes);
            u8* dst = (u8*)pixels_.mutData();

            for (i32 y = 0; y < canvas.height; ++y) {
                stl::memCpy(dst + (size_t)y * rowBytes, canvas.row(y), rowBytes);
            }

            pixels_.seekAbsolute(bytes);
            presented_ = Canvas{canvas.width, canvas.height, (i32)rowBytes, dst};
        }

        leave();
    }

    u64 HeadlessHost::presentCount() const noexcept {
        enter();
        u64 res = presents_;
        leave();

        return res;
    }

    bool HeadlessHost::hasPresent() const noexcept {
        return presented_.pixels != nullptr;
    }

    Size HeadlessHost::presentedSize() const noexcept {
        return Size{(f32)presented_.width, (f32)presented_.height};
    }

    Canvas HeadlessHost::presentedCanvas() const noexcept {
        return presented_;
    }

    Color HeadlessHost::presentedPixel(i32 x, i32 y) const noexcept {
        enter();
        Color res{static_cast<u8>(0), static_cast<u8>(0), static_cast<u8>(0), static_cast<u8>(0)};

        if (x >= 0 && y >= 0 && x < presented_.width && y < presented_.height) {
            const u8* pixel = presented_.row(y) + (size_t)x * 4u;

            res = Color{pixel[0], pixel[1], pixel[2], pixel[3]};
        }

        leave();

        return res;
    }
}
