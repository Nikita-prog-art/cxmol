#pragma once

#include <mol/host/host.h>
#include <std/lib/buffer.h>
#include <std/lib/vector.h>

namespace cx {
    // Window-less host for tests and for the headless counter scenario. It has
    // no window, no SDL dependency and no threads; events are injected
    // programmatically and presents are copied into an in-memory image so a
    // test can assert both the count and the pixels.
    //
    // Injection is safe from another thread while wait() blocks: the queue is
    // guarded by a small spin lock, so a test can prove that wait(cx::foreverUs)
    // wakes on an injected event. Everything else (present, size) is meant to
    // be driven from the host's owning thread. A headless wait that nobody ever
    // satisfies blocks like a real window nobody clicks; a real wait sleeps in
    // 1 ms slices (there is no OS event source), so it costs no CPU.
    class HeadlessHost final: public Host {
    public:
        explicit HeadlessHost(HostConfig const& config = {});
        ~HeadlessHost() override;

        Size size() const noexcept override;
        f32 dpiScale() const noexcept override;
        bool poll(Event& event) override;
        bool wait(u64 deadlineUs) override;
        void present(Canvas const& canvas) override;

        // Pushes one event verbatim. Mouse events also update mousePos().
        void inject(Event const& event);

        // Scripted helpers: one call per event, appended in call order.
        void injectMouseMove(Point pos, Mods mods = Mods::None);
        void injectMouseDown(MouseButton button, Point pos, Mods mods = Mods::None);
        void injectMouseDown(MouseButton button, Mods mods = Mods::None);
        void injectMouseUp(MouseButton button, Point pos, Mods mods = Mods::None);
        void injectMouseUp(MouseButton button, Mods mods = Mods::None);
        void injectWheel(Point pos, Point delta, Mods mods = Mods::None);
        void injectKeyDown(Key key, Mods mods = Mods::None);
        void injectKeyUp(Key key, Mods mods = Mods::None);
        void injectResize(Size size);
        void injectQuit();

        // Number of queued events not yet returned by poll.
        size_t pending() const noexcept;
        void clearEvents() noexcept;

        // Mouse position carried into button and wheel events that are injected
        // without an explicit position.
        Point mousePos() const noexcept;

        // Number of present() calls, including empty canvases. Sizes and pixels
        // reflect the last non-empty canvas.
        u64 presentCount() const noexcept;
        bool hasPresent() const noexcept;
        Size presentedSize() const noexcept;

        // Non-owning view of the last copied frame; valid until the next
        // present(). Never null after a non-empty present().
        Canvas presentedCanvas() const noexcept;

        // Copy of one presented pixel; fully transparent black when outside the
        // last frame.
        Color presentedPixel(i32 x, i32 y) const noexcept;

    private:
        void enter() const noexcept;
        void leave() const noexcept;
        void push(Event const& event) noexcept;

        Size size_;
        f32 dpiScale_ = 1.0f;
        Point mousePos_{};
        mutable bool lock_ = false;
        stl::Vector<Event> queue_;
        size_t head_ = 0;
        u64 presents_ = 0;
        stl::Buffer pixels_;
        Canvas presented_{0, 0, 0, nullptr};
    };
}
