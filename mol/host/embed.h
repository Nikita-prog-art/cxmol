#pragma once

#include <mol/host/host.h>
#include <mol/paint/canvas.h>
#include <mol/paint/damage.h>

#include <std/lib/buffer.h>
#include <std/sys/types.h>

#include <condition_variable>
#include <mutex>

namespace cx {
    // A Host for embedding cxmol into a foreign toolkit (Qt/GTK widgets, a
    // custom surface owner). The embedder owns the pixels: setCanvas() points
    // the host at a caller-provided canvas, pushEvent() feeds input from the
    // toolkit's event handler, and present() copies the app's frame into that
    // canvas (damage-limited when given). wait() blocks on a condition
    // variable, so an app thread can sleep until another thread pushes an
    // event; the queue is fixed-size and never allocates after construction.
    //
    // Single-writer/many-reader safe: pushEvent() may be called from any
    // thread, poll()/wait() from the app thread. Nothing here opens a window.
    class EmbedHost final: public Host {
    public:
        static constexpr u32 maxQueuedEvents = 64;

        explicit EmbedHost(HostConfig const& config = {});
        ~EmbedHost() override;

        Size size() const noexcept override;
        f32 dpiScale() const noexcept override;
        bool poll(Event& event) override;
        bool wait(u64 deadlineUs) override;
        void present(Canvas const& canvas) override;
        void present(Canvas const& canvas, Damage const& damage) override;

        // Points the host at the embedder's surface (view, not an owner).
        void setCanvas(Canvas canvas) noexcept;
        Canvas canvas() const noexcept;

        // Queues one event; returns false when the ring is full (the event is
        // dropped and droppedEvents() grows).
        bool pushEvent(Event const& event) noexcept;

        // Toolkits call these from their resize/quit handlers.
        void setSize(Size size) noexcept;
        void setDpiScale(f32 scale) noexcept;

        u64 presentedFrames() const noexcept;
        u64 presentedPixels() const noexcept;
        u64 droppedEvents() const noexcept;
        Damage const& lastDamage() const noexcept;

    private:
        mutable std::mutex mutex_;
        std::condition_variable ready_;
        Event queue_[maxQueuedEvents] = {};
        u32 head_ = 0;
        u32 count_ = 0;
        Size size_{};
        f32 dpiScale_ = 1.0f;
        Canvas canvas_{};
        Damage lastDamage_{};
        u64 presentedFrames_ = 0;
        u64 presentedPixels_ = 0;
        u64 droppedEvents_ = 0;
    };
}
