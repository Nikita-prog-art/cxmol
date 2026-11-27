#pragma once

#include <mol/host/host.h>
#include <mol/paint/canvas.h>
#include <mol/paint/damage.h>

#include <std/lib/buffer.h>
#include <std/sys/types.h>

#include <condition_variable>
#include <mutex>

namespace cx {
    // Copies at most `capacity` bytes of `utf8` into `out`, stopping before a
    // code point that would be cut: the returned view is always complete UTF-8.
    // Never allocates; `out` must outlive the returned view. Used by the
    // embedding adapters for text they hand to the event queue (the queue copies
    // it again) and by Qt for the IME surrounding-text snapshot it keeps.
    stl::StringView copyUtf8Prefix(stl::StringView utf8, u8* out, size_t capacity) noexcept;

    // Text-input state a toolkit's IME needs to place its candidate window and
    // to offer completion: where the caret is and what surrounds it. The app
    // thread publishes it (it owns the tree) and each adapter copies what it can
    // use, so `surrounding` may be a temporary view of the focused String's
    // value.
    struct ImeState {
        // Caret rectangle in logical widget coordinates, 1 px wide and as tall
        // as the text line; empty means "no caret, hide the candidate window".
        Rect caret{};
        // UTF-8 value of the focused field.
        stl::StringView surrounding{};
        // UTF-8 byte offset of the caret inside `surrounding` (the vocabulary of
        // String::caret and Event::text; an adapter converts to its toolkit's
        // unit — Qt wants UTF-16 code units).
        u32 cursor = 0;
    };

    // A Host for embedding cxmol into a foreign toolkit (Qt/GTK widgets, a
    // custom surface owner). The embedder owns the pixels: setCanvas() points
    // the host at a caller-provided canvas, pushEvent() feeds input from the
    // toolkit's event handler, and present() copies the app's frame into that
    // canvas (damage-limited when given). wait() blocks on a condition
    // variable, so an app thread can sleep until another thread pushes an
    // event; the queue is fixed-size and never allocates after construction.
    //
    // Single-writer/many-reader safe: pushEvent() and the composition helpers
    // may be called from any thread, poll()/wait() from the app thread. Nothing
    // here opens a window or touches the view tree.
    class EmbedHost final: public Host {
    public:
        static constexpr u32 maxQueuedEvents = 64;

        // Bytes of text copied per queued event. Typed keys need a few bytes; an
        // IME preview is bounded by String::valueCapacity (64), so 128 also takes
        // a multi-byte committed cluster; a longer string is truncated at a code
        // point boundary.
        static constexpr u32 maxEventText = 128;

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
        // dropped and droppedEvents() grows). Event::text is copied into the
        // queue, so the caller's bytes need not outlive this call and two queued
        // events never share one text buffer.
        bool pushEvent(Event const& event) noexcept;

        // ---- IME composition ---------------------------------------------
        //
        // The toolkit calls these from its IME callbacks, on the toolkit thread:
        // they only queue Composition* events; the app loop applies them to the
        // focused String (nothing touches the tree from here). The queue copies
        // the bytes, so `utf8` may die with the call.
        //
        // preedit(): the first non-empty preview of a composition becomes
        // CompositionStart, later ones CompositionUpdate. An empty preview while
        // composing is CompositionCancel — Qt reports a cancelled composition as
        // an empty preedit without a commit string, GTK as an empty preedit.
        // `caret` is the toolkit's IME cursor as a UTF-8 byte offset into `utf8`
        // (noTextCaret when it reports none): it is copied and clamped to the
        // bytes that fit, so the String can place the caret inside the preview.
        // commit(): the committed bytes become one CompositionCommit, which the
        // String folds into its value in exactly one frame. A commit carries no
        // cursor — the whole commit is inserted and the caret ends after it.
        void pushCompositionPreedit(stl::StringView utf8, u32 caret = noTextCaret) noexcept;
        void pushCompositionCommit(stl::StringView utf8) noexcept;
        void pushCompositionCancel() noexcept;

        // True between a preedit and the next commit/cancel, as seen by the
        // producing side of the queue. It only picks Start vs Update; the String
        // keeps the authoritative composition state.
        bool composing() const noexcept;

        // Toolkits call these from their resize/quit handlers.
        void setSize(Size size) noexcept;
        void setDpiScale(f32 scale) noexcept;

        u64 presentedFrames() const noexcept;
        u64 presentedPixels() const noexcept;
        u64 droppedEvents() const noexcept;
        Damage const& lastDamage() const noexcept;

    private:
        // Appends `event` to the ring and returns false when it is full. Called
        // with mutex_ held; the text bytes are copied into `text_` first so the
        // queued view never aliases caller memory.
        bool pushLocked(Event const& event) noexcept;

        // Queues one Composition* event with `type` and `utf8` with the lock
        // held; the caller owns composing_.
        bool pushCompositionLocked(EventType type, stl::StringView utf8, u32 caret = noTextCaret) noexcept;

        mutable std::mutex mutex_;
        std::condition_variable ready_;
        Event queue_[maxQueuedEvents] = {};
        u8 text_[maxQueuedEvents][maxEventText] = {};
        u32 head_ = 0;
        u32 count_ = 0;
        bool composing_ = false;
        Size size_{};
        f32 dpiScale_ = 1.0f;
        Canvas canvas_{};
        Damage lastDamage_{};
        u64 presentedFrames_ = 0;
        u64 presentedPixels_ = 0;
        u64 droppedEvents_ = 0;
    };
}
