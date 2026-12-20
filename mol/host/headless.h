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

        // Damage-limited present: copies only the pixels covered by `damage`
        // into the stored image, leaving every other stored pixel untouched.
        // The stored image is (re)allocated and zeroed when the canvas size
        // changes; a same-size partial present never clears it, so previous
        // frames survive outside the damage. Empty damage and an empty canvas
        // copy nothing.
        void present(Canvas const& canvas, Damage const& damage) override;

        // Records the cursor the view tree asked for instead of touching a
        // pointer. cursorSetCount() counts applied *changes*, so the gate can
        // prove that a repeated identical request costs nothing.
        void setCursor(Cursor cursor) override;
        Cursor cursor() const noexcept;
        u64 cursorSetCount() const noexcept;

        bool customChrome() const noexcept override;
        void setChromeRegions(ChromeRegions const& regions) noexcept override;
        void minimizeWindow() noexcept override;
        void toggleMaximizeWindow() noexcept override;
        void closeWindow() noexcept override;
        bool windowMaximized() const noexcept override;
        ChromeRegions const& chromeRegions() const noexcept;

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

        // Cumulative copy counters over every present(): presentedRects() is
        // the number of pixel rectangles copied (a full present is one rect),
        // presentedPixels() their total pixel count. Only pixels actually
        // written count: rects outside the canvas and empty damage add nothing.
        // A 10x10 damage rect therefore adds exactly 1 rect and 100 pixels.
        u64 presentedRects() const noexcept;
        u64 presentedPixels() const noexcept;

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

        // Makes the stored image exactly width x height (tight stride) without
        // touching it when it already is. A new size is zeroed; a host without a
        // partial present path never shows uninitialized bytes.
        bool ensurePresented(i32 width, i32 height) noexcept;

        // Copies one already pixel-aligned, canvas-clamped rectangle from
        // `canvas` into the stored image and returns its pixel count.
        u64 copyRect(Canvas const& canvas, Rect rect) noexcept;

        Size size_;
        f32 dpiScale_ = 1.0f;
        Point mousePos_{};
        mutable bool lock_ = false;
        stl::Vector<Event> queue_;
        size_t head_ = 0;
        Cursor cursor_ = Cursor::Arrow;
        u64 cursorSets_ = 0;
        bool customChrome_ = false;
        bool maximized_ = false;
        ChromeRegions chromeRegions_{};
        u64 presents_ = 0;
        u64 presentedRects_ = 0;
        u64 presentedPixels_ = 0;
        stl::Buffer pixels_;
        Canvas presented_{0, 0, 0, nullptr};
    };
}
