#include <mol/host/headless.h>

#include <mol/time/clock.h>
#include <std/sys/atomic.h>
#include <std/sys/crt.h>
#include <std/sys/plat.h>

#if defined(_WIN32)
    #include <windows.h>
#else
    #include <unistd.h>
#endif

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

            // A real sleep, not stdPoll(nullptr, 0, ms): stdwin's poll returns 0
            // for an empty descriptor set without waiting, so polling it turned
            // every HeadlessHost::wait() into a spin that burned a full core.
#if defined(_WIN32)
            ::Sleep(static_cast<DWORD>((us + 999) / 1000));
#else
            ::usleep(static_cast<useconds_t>(us));
#endif
        }
    }

    HeadlessHost::HeadlessHost(HostConfig const& config)
        : size_(config.size)
        , dpiScale_(config.dpiScale > 0.0f ? config.dpiScale : 1.0f)
        , customChrome_(config.chrome == WindowChrome::Custom) {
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

            // A headless host honours the same wait contract as a window one: the
            // owner's work runs during the wait, and doing something wakes it.
            if (runWaitHook()) {
                return true;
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

            ++presentedRects_;
            presentedPixels_ += (u64)canvas.width * (u64)canvas.height;
        }

        leave();
    }

    bool HeadlessHost::ensurePresented(i32 width, i32 height) noexcept {
        if (width <= 0 || height <= 0) {
            return false;
        }

        if (presented_.pixels != nullptr && presented_.width == width && presented_.height == height) {
            return true;
        }

        const auto rowBytes = (size_t)width * 4u;
        const auto bytes = rowBytes * (size_t)height;

        // New size: the old image is meaningless, and the untouched pixels of
        // the new one must be deterministic, so zero the whole storage.
        pixels_.zero(bytes);

        u8* dst = (u8*)pixels_.mutData();

        if (dst == nullptr) {
            presented_ = Canvas{0, 0, 0, nullptr};
            return false;
        }

        presented_ = Canvas{width, height, (i32)rowBytes, dst};
        return true;
    }

    u64 HeadlessHost::copyRect(Canvas const& canvas, Rect rect) noexcept {
        // pixelDamage() already clamps to the canvas and snaps outward to whole
        // pixels, so the casts are exact and the ranges are inside both images.
        const i32 x0 = (i32)rect.x;
        const i32 y0 = (i32)rect.y;
        const i32 x1 = (i32)rect.right();
        const i32 y1 = (i32)rect.bottom();

        if (x0 >= x1 || y0 >= y1) {
            return 0;
        }

        const size_t bytes = (size_t)(x1 - x0) * 4u;

        for (i32 y = y0; y < y1; ++y) {
            stl::memCpy(presented_.row(y) + (size_t)x0 * 4u, canvas.row(y) + (size_t)x0 * 4u, bytes);
        }

        return (u64)(x1 - x0) * (u64)(y1 - y0);
    }

    void HeadlessHost::setCursor(Cursor cursor) {
        if (cursor_ == cursor) {
            return;
        }

        cursor_ = cursor;
        ++cursorSets_;
    }

    Cursor HeadlessHost::cursor() const noexcept {
        return cursor_;
    }

    u64 HeadlessHost::cursorSetCount() const noexcept {
        return cursorSets_;
    }

    bool HeadlessHost::customChrome() const noexcept {
        return customChrome_;
    }

    void HeadlessHost::setChromeRegions(ChromeRegions const& regions) noexcept {
        chromeRegions_ = regions;

        if (chromeRegions_.interactiveCount > 16u) {
            chromeRegions_.interactiveCount = 16u;
        }
    }

    void HeadlessHost::minimizeWindow() noexcept {
    }

    void HeadlessHost::toggleMaximizeWindow() noexcept {
        maximized_ = !maximized_;
    }

    void HeadlessHost::closeWindow() noexcept {
        Event event;

        event.type = EventType::Quit;
        inject(event);
    }

    bool HeadlessHost::windowMaximized() const noexcept {
        return maximized_;
    }

    ChromeRegions const& HeadlessHost::chromeRegions() const noexcept {
        return chromeRegions_;
    }

    void HeadlessHost::present(Canvas const& canvas, Damage const& damage) {
        enter();
        ++presents_;

        if (!canvas.empty() && !damage.empty() && ensurePresented(canvas.width, canvas.height)) {
            Rect rects[Damage::maxRects];
            const u32 count = pixelDamage(damage, canvas.width, canvas.height, rects);
            u64 copied = 0;

            for (u32 i = 0; i < count; ++i) {
                const u64 pixels = copyRect(canvas, rects[i]);

                if (pixels != 0) {
                    ++presentedRects_;
                    copied += pixels;
                }
            }

            presentedPixels_ += copied;
        }

        leave();
    }

    u64 HeadlessHost::presentedRects() const noexcept {
        enter();
        u64 res = presentedRects_;
        leave();

        return res;
    }

    u64 HeadlessHost::presentedPixels() const noexcept {
        enter();
        u64 res = presentedPixels_;
        leave();

        return res;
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
